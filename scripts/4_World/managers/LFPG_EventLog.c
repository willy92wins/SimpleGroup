// ============================================================================
// LFPG_EventLog.c - 4_World/managers
// Event log for the admin panel: incident tray and group history (SPEC-V2 §3).
//
//   $profile:SimpleGroup/events/events-<YYYYMMDD>.jsonl   one JSON object per line
//
// Only built when m_EventsEnabled is true (fail-closed). Events are kept in
// memory and appended on the channel poll period by the GroupManager timer:
// no events, no file I/O. The panel tails the files and deletes old ones.
//
// Types written:
//   build_blocked  uid, group, count, kind, reason   one line per player, group,
//                                                   kind and reason per poll
//   save_failed    detail                           once per distinct failure,
//                                                   again after a good save
//   read_only      -                                once per boot
//
// Group history. by: who did it (steam64, "admin" or "system"); uid: who it
// happened to, when that is somebody. Player ids only, the panel has the names.
//   group_created    group, by, how, tier           how: placed, claimed
//   group_renamed    group, by, name
//   group_dissolved  group, by, reason, name, tier
//   member_added     uid, group, by
//   member_removed   uid, group, by, reason         left, kicked, admin,
//                                                   last_member
//   leader_changed   uid, group, by, from, reason   transferred, leader_left
//   flag_upgraded    group, by, from, to            tiers; the new flag starts
//                                                   fully raised
//   flag_raised      group, by, from, to,           percent raised; the steps of
//   flag_lowered       expires_at                   one player are one line
// ============================================================================

const int LFPG_EVENTS_VERSION = 1;

// Authors of a group event that are not a player.
const string LFPG_EVENT_BY_ADMIN = "admin";
const string LFPG_EVENT_BY_SYSTEM = "system";

// The raise and lower actions repeat every second. This long without another
// step of the same player ends the move and writes its line.
const int LFPG_FLAG_MOVE_QUIET_MS = 15000;

class LFPG_BuildBlockedCount
{
    string m_Uid;
    string m_Group;
    string m_Kind;
    string m_Reason;
    int m_Count;
};

// A raise or a lower in progress: one player, one flag, one direction.
class LFPG_FlagMove
{
    string m_Group;
    string m_By;
    bool m_Raising;
    int m_From;
    int m_To;
    int m_ExpiresAt;
    string m_Stamp;
    int m_LastMs;
};

class LFPG_EventLog
{
    protected LFPG_GroupManager m_Manager;
    // Finished lines waiting for the next flush, oldest first.
    protected ref array<string> m_Lines;
    // build_blocked counters of the current poll, keyed by uid|group|kind|reason.
    protected ref map<string, ref LFPG_BuildBlockedCount> m_Blocked;
    protected ref array<string> m_BlockedOrder;
    // Raises and lowers still going, oldest first.
    protected ref array<ref LFPG_FlagMove> m_FlagMoves;
    protected string m_LastSaveError;
    protected bool m_ReadOnlyReported;
    protected bool m_WriteErrorLogged;

    void LFPG_EventLog(LFPG_GroupManager manager)
    {
        m_Manager = manager;
        m_Lines = new array<string>;
        m_Blocked = new map<string, ref LFPG_BuildBlockedCount>;
        m_BlockedOrder = new array<string>;
        m_FlagMoves = new array<ref LFPG_FlagMove>;
        m_LastSaveError = "";
        m_ReadOnlyReported = false;
        m_WriteErrorLogged = false;
    }

    // ------------------------------------------------------------------
    // UTC clock
    // ------------------------------------------------------------------

    // Days since 1970-01-01 for a proleptic Gregorian date (H. Hinnant's
    // days_from_civil). Years before 1 are not needed here.
    static int DaysFromCivil(int year, int month, int day)
    {
        int y = year;
        if (month <= 2)
            y = y - 1;
        int era = y / 400;
        int yoe = y - era * 400;
        int mp = month - 3;
        if (month <= 2)
            mp = month + 9;
        int doy = (153 * mp + 2) / 5 + day - 1;
        int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + doe - 719468;
    }

    // Unix seconds, UTC. The date is read again after the time so a call that
    // straddles midnight does not pair the old date with the new time.
    static int UnixNow()
    {
        int year;
        int month;
        int day;
        int hour;
        int minute;
        int second;
        int year2;
        int month2;
        int day2;
        GetYearMonthDayUTC(year, month, day);
        GetHourMinuteSecondUTC(hour, minute, second);
        GetYearMonthDayUTC(year2, month2, day2);
        if (year2 != year || month2 != month || day2 != day)
        {
            year = year2;
            month = month2;
            day = day2;
            GetHourMinuteSecondUTC(hour, minute, second);
        }
        int days = DaysFromCivil(year, month, day);
        return days * 86400 + hour * 3600 + minute * 60 + second;
    }

    static string FileStamp()
    {
        int year;
        int month;
        int day;
        GetYearMonthDayUTC(year, month, day);
        return year.ToStringLen(4) + month.ToStringLen(2) + day.ToStringLen(2);
    }

    static string ReasonName(int reason)
    {
        if (reason == LFPG_BLOCK_NO_GROUP)
            return "no_group";
        if (reason == LFPG_BLOCK_OUTSIDE_ZONE)
            return "outside_zone";
        if (reason == LFPG_BLOCK_OTHER_TERRITORY)
            return "other_territory";
        if (reason == LFPG_BLOCK_DEPLOY_LIMIT)
            return "deploy_limit";
        if (reason == LFPG_BLOCK_GARDEN_LIMIT)
            return "garden_limit";
        return "other";
    }

    static string DissolveReasonName(int reason)
    {
        if (reason == LFPG_DISSOLVE_FLAG_DELETED)
            return "flag_deleted";
        if (reason == LFPG_DISSOLVE_ORPHAN)
            return "orphan";
        if (reason == LFPG_DISSOLVE_STALE)
            return "stale";
        if (reason == LFPG_DISSOLVE_ADMIN)
            return "admin";
        if (reason == LFPG_DISSOLVE_LAST_MEMBER)
            return "last_member";
        if (reason == LFPG_DISSOLVE_LEADER_DESTROY)
            return "leader_destroy";
        return "other";
    }

    // Whole percent. 0 only for a flag that is really down. A flag just raised
    // to the top is already a hair under it: rounding makes that 100.
    static int RaisePercent(float progress)
    {
        if (progress <= 0.0)
            return 0;
        int percent = Math.Round(progress * 100.0);
        if (percent < 1)
            return 1;
        if (percent > 100)
            return 100;
        return percent;
    }

    // ------------------------------------------------------------------
    // Recording (memory only)
    // ------------------------------------------------------------------

    // stamp: when it happened, if that is not now.
    protected static string EventHead(string type, string stamp = "")
    {
        if (stamp == "")
            stamp = LFPG_JsonText.UtcStamp();
        string line = "{\"v\":" + LFPG_EVENTS_VERSION.ToString();
        line = line + ",\"t\":" + LFPG_JsonText.JsonString(stamp);
        line = line + ",\"type\":" + LFPG_JsonText.JsonString(type);
        return line;
    }

    protected static string TextField(string name, string value)
    {
        return ",\"" + name + "\":" + LFPG_JsonText.JsonString(value);
    }

    protected static string NumberField(string name, int value)
    {
        return ",\"" + name + "\":" + value.ToString();
    }

    // A placement the server refused. kind: what was being placed (build,
    // deploy, garden, flag, drop); reason: LFPG_BLOCK_* of the refusal.
    void RecordBuildBlocked(string uid, string groupID, string kind, int reason)
    {
        string reasonName = ReasonName(reason);
        string key = uid + "|" + groupID + "|" + kind + "|" + reasonName;
        LFPG_BuildBlockedCount entry = m_Blocked.Get(key);
        if (!entry)
        {
            entry = new LFPG_BuildBlockedCount();
            entry.m_Uid = uid;
            entry.m_Group = groupID;
            entry.m_Kind = kind;
            entry.m_Reason = reasonName;
            entry.m_Count = 0;
            m_Blocked.Set(key, entry);
            m_BlockedOrder.Insert(key);
        }
        entry.m_Count = entry.m_Count + 1;
    }

    // SaveGroups failed. The same failure repeated on every retry is written
    // once; a different one, or the same one after a good save, again.
    void RecordSaveFailed(string detail)
    {
        if (detail == m_LastSaveError)
            return;
        m_LastSaveError = detail;
        string line = EventHead("save_failed");
        line = line + ",\"detail\":" + LFPG_JsonText.JsonString(detail) + "}";
        m_Lines.Insert(line);
    }

    void RecordSaveOk()
    {
        m_LastSaveError = "";
    }

    // ------------------------------------------------------------------
    // Group history (memory only)
    // ------------------------------------------------------------------

    // Group and author of a line. Whatever else happens to a group first ends
    // its raises and lowers, so the file keeps the order of the facts.
    // Call it first and keep the result in a variable: with it inside the sum,
    // TextField(...) + GroupFields(...), the engine loses the first text (seen
    // in game: "group" came out twice and "uid" not at all).
    protected string GroupFields(string groupID, string by)
    {
        CloseFlagMoves(groupID);
        if (by == "")
            by = LFPG_EVENT_BY_SYSTEM;
        return TextField("group", groupID) + TextField("by", by);
    }

    // how: "placed" (a flag kit) or "claimed" (an abandoned flag).
    void RecordGroupCreated(string groupID, string by, string how, int tier)
    {
        string fields = GroupFields(groupID, by);
        fields = fields + TextField("how", how) + NumberField("tier", tier);
        m_Lines.Insert(EventHead("group_created") + fields + "}");
    }

    void RecordGroupRenamed(string groupID, string by, string name)
    {
        string fields = GroupFields(groupID, by);
        fields = fields + TextField("name", name);
        m_Lines.Insert(EventHead("group_renamed") + fields + "}");
    }

    // reason: LFPG_DISSOLVE_*.
    void RecordGroupDissolved(string groupID, string by, int reason, string name, int tier)
    {
        string fields = GroupFields(groupID, by);
        fields = fields + TextField("reason", DissolveReasonName(reason));
        fields = fields + TextField("name", name) + NumberField("tier", tier);
        m_Lines.Insert(EventHead("group_dissolved") + fields + "}");
    }

    // Players join on their own, at a flag open to invites.
    void RecordMemberAdded(string groupID, string uid)
    {
        string who = GroupFields(groupID, uid);
        string fields = TextField("uid", uid) + who;
        m_Lines.Insert(EventHead("member_added") + fields + "}");
    }

    // by is the member who left, or whoever took them out.
    void RecordMemberRemoved(string groupID, string uid, string by, bool wasLast)
    {
        string reason = "kicked";
        if (wasLast)
            reason = "last_member";
        else if (by == uid)
            reason = "left";
        else if (by == LFPG_EVENT_BY_ADMIN)
            reason = "admin";
        string who = GroupFields(groupID, by);
        string fields = TextField("uid", uid) + who;
        fields = fields + TextField("reason", reason);
        m_Lines.Insert(EventHead("member_removed") + fields + "}");
    }

    // uid: the new leader; from: the previous one. reason: "transferred" or
    // "leader_left" (the leader is out of the group and the lead passes on).
    void RecordLeaderChanged(string groupID, string uid, string from, string by, string reason)
    {
        string who = GroupFields(groupID, by);
        string fields = TextField("uid", uid) + who;
        fields = fields + TextField("from", from) + TextField("reason", reason);
        m_Lines.Insert(EventHead("leader_changed") + fields + "}");
    }

    void RecordFlagUpgraded(string groupID, string by, int fromTier, int toTier)
    {
        string fields = GroupFields(groupID, by);
        fields = fields + NumberField("from", fromTier) + NumberField("to", toTier);
        m_Lines.Insert(EventHead("flag_upgraded") + fields + "}");
    }

    // One step of a raise or a lower; before and now are the raise progress
    // around it. Steps of the same player in the same direction add up to one
    // line, written when the flag gets to the end, the player turns around,
    // something else happens to the group, or LFPG_FLAG_MOVE_QUIET_MS go by.
    void RecordFlagMove(string groupID, string by, float before, float now, int expiresAt)
    {
        bool raising = now > before;
        LFPG_FlagMove move = null;
        int index = FindFlagMove(groupID, by);
        if (index >= 0 && m_FlagMoves[index].m_Raising != raising)
        {
            CloseFlagMove(index);
            index = -1;
        }
        if (index >= 0)
        {
            move = m_FlagMoves[index];
        }
        else
        {
            move = new LFPG_FlagMove();
            move.m_Group = groupID;
            move.m_By = by;
            move.m_Raising = raising;
            move.m_From = RaisePercent(before);
            m_FlagMoves.Insert(move);
            index = m_FlagMoves.Count() - 1;
        }
        move.m_To = RaisePercent(now);
        move.m_ExpiresAt = expiresAt;
        move.m_Stamp = LFPG_JsonText.UtcStamp();
        move.m_LastMs = GetGame().GetTime();
        if (move.m_To == 100 || move.m_To == 0)
            CloseFlagMove(index);
    }

    protected int FindFlagMove(string groupID, string by)
    {
        int count = m_FlagMoves.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            if (m_FlagMoves[i].m_Group == groupID && m_FlagMoves[i].m_By == by)
                return i;
        }
        return -1;
    }

    protected void CloseFlagMove(int index)
    {
        LFPG_FlagMove move = m_FlagMoves[index];
        // Less than one percent: a line would say it went from 100 to 100.
        if (move.m_From == move.m_To)
        {
            m_FlagMoves.RemoveOrdered(index);
            return;
        }
        string type = "flag_lowered";
        if (move.m_Raising)
            type = "flag_raised";
        string line = EventHead(type, move.m_Stamp);
        line = line + TextField("group", move.m_Group) + TextField("by", move.m_By);
        line = line + NumberField("from", move.m_From) + NumberField("to", move.m_To);
        line = line + NumberField("expires_at", move.m_ExpiresAt) + "}";
        m_Lines.Insert(line);
        m_FlagMoves.RemoveOrdered(index);
    }

    // Ends every move of a group; with no group, all of them.
    void CloseFlagMoves(string groupID)
    {
        int i = 0;
        while (i < m_FlagMoves.Count())
        {
            if (groupID == "" || m_FlagMoves[i].m_Group == groupID)
                CloseFlagMove(i);
            else
                i = i + 1;
        }
    }

    protected void CloseQuietFlagMoves()
    {
        int nowMs = GetGame().GetTime();
        int i = 0;
        while (i < m_FlagMoves.Count())
        {
            if (nowMs - m_FlagMoves[i].m_LastMs >= LFPG_FLAG_MOVE_QUIET_MS)
                CloseFlagMove(i);
            else
                i = i + 1;
        }
    }

    // ------------------------------------------------------------------
    // Flush (file I/O, poll period only)
    // ------------------------------------------------------------------

    protected void CollectPending()
    {
        if (!m_ReadOnlyReported && m_Manager && m_Manager.IsGroupsLoadFailed())
        {
            m_ReadOnlyReported = true;
            m_Lines.Insert(EventHead("read_only") + "}");
        }

        CloseQuietFlagMoves();

        int count = m_BlockedOrder.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_BuildBlockedCount entry = m_Blocked.Get(m_BlockedOrder[i]);
            if (!entry || entry.m_Count <= 0)
                continue;
            string line = EventHead("build_blocked");
            line = line + ",\"uid\":" + LFPG_JsonText.JsonString(entry.m_Uid);
            line = line + ",\"group\":" + LFPG_JsonText.JsonString(entry.m_Group);
            line = line + ",\"count\":" + entry.m_Count.ToString();
            line = line + ",\"kind\":" + LFPG_JsonText.JsonString(entry.m_Kind);
            line = line + ",\"reason\":" + LFPG_JsonText.JsonString(entry.m_Reason) + "}";
            m_Lines.Insert(line);
        }
        m_Blocked.Clear();
        m_BlockedOrder.Clear();
    }

    // Appends every pending line to today's file. On a failed open the lines
    // stay in memory for the next poll; the error is logged once until a
    // write succeeds again.
    void Flush()
    {
        CollectPending();
        int count = m_Lines.Count();
        if (count == 0)
            return;

        string dir = LFPG_TerritoryConfig.GetEventsDir();
        if (!FileExist(LFPG_TerritoryConfig.GetConfigDir()))
            MakeDirectory(LFPG_TerritoryConfig.GetConfigDir());
        if (!FileExist(dir))
            MakeDirectory(dir);

        string path = dir + "/events-" + FileStamp() + ".jsonl";
        FileHandle handle = OpenFile(path, FileMode.APPEND);
        if (!handle)
        {
            if (!m_WriteErrorLogged)
            {
                m_WriteErrorLogged = true;
                LFPG_Log.Error("Event log: cannot open " + path + "; events kept in memory.");
            }
            return;
        }

        int i;
        for (i = 0; i < count; i = i + 1)
        {
            string line = m_Lines[i] + "\n";
            int size = line.Length();
            int offset = 0;
            while (offset < size)
            {
                int length = size - offset;
                if (length > LFPG_WRITE_CHUNK_BYTES)
                    length = LFPG_WRITE_CHUNK_BYTES;
                FPrint(handle, line.Substring(offset, length));
                offset = offset + length;
            }
        }
        CloseFile(handle);
        m_Lines.Clear();
        m_WriteErrorLogged = false;
    }
};
