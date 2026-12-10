// ============================================================================
// LFPG_EventLog.c - 4_World/managers
// Event log for the admin panel's incident tray (SPEC-V2 §3).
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
// ============================================================================

const int LFPG_EVENTS_VERSION = 1;

class LFPG_BuildBlockedCount
{
    string m_Uid;
    string m_Group;
    string m_Kind;
    string m_Reason;
    int m_Count;
};

class LFPG_EventLog
{
    protected LFPG_GroupManager m_Manager;
    // Finished lines waiting for the next flush, oldest first.
    protected ref array<string> m_Lines;
    // build_blocked counters of the current poll, keyed by uid|group|kind|reason.
    protected ref map<string, ref LFPG_BuildBlockedCount> m_Blocked;
    protected ref array<string> m_BlockedOrder;
    protected string m_LastSaveError;
    protected bool m_ReadOnlyReported;
    protected bool m_WriteErrorLogged;

    void LFPG_EventLog(LFPG_GroupManager manager)
    {
        m_Manager = manager;
        m_Lines = new array<string>;
        m_Blocked = new map<string, ref LFPG_BuildBlockedCount>;
        m_BlockedOrder = new array<string>;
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

    // ------------------------------------------------------------------
    // Recording (memory only)
    // ------------------------------------------------------------------

    protected static string EventHead(string type)
    {
        string line = "{\"v\":" + LFPG_EVENTS_VERSION.ToString();
        line = line + ",\"t\":" + LFPG_InventorySnapshot.JsonString(LFPG_InventorySnapshot.UtcStamp());
        line = line + ",\"type\":" + LFPG_InventorySnapshot.JsonString(type);
        return line;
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
        line = line + ",\"detail\":" + LFPG_InventorySnapshot.JsonString(detail) + "}";
        m_Lines.Insert(line);
    }

    void RecordSaveOk()
    {
        m_LastSaveError = "";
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

        int count = m_BlockedOrder.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_BuildBlockedCount entry = m_Blocked.Get(m_BlockedOrder[i]);
            if (!entry || entry.m_Count <= 0)
                continue;
            string line = EventHead("build_blocked");
            line = line + ",\"uid\":" + LFPG_InventorySnapshot.JsonString(entry.m_Uid);
            line = line + ",\"group\":" + LFPG_InventorySnapshot.JsonString(entry.m_Group);
            line = line + ",\"count\":" + entry.m_Count.ToString();
            line = line + ",\"kind\":" + LFPG_InventorySnapshot.JsonString(entry.m_Kind);
            line = line + ",\"reason\":" + LFPG_InventorySnapshot.JsonString(entry.m_Reason) + "}";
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
