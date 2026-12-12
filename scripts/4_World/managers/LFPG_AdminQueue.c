// ============================================================================
// LFPG_AdminQueue.c - 4_World/managers
// File command channel for the admin panel (ADMIN-QUEUE.md v1, SPEC-V2 §1 v2).
// Group orders only: the inventory actions moved to StorageLogger, which
// runs its own channel and announces them in its own status.json.
//
//   $profile:SimpleGroup/admin/inbox/<id>.json    panel writes, mod executes and deletes
//   $profile:SimpleGroup/admin/outbox/<id>.json   mod writes the result
//   $profile:SimpleGroup/admin/status.json        mod rewrites it every poll (heartbeat)
//
// Only built when m_AdminQueueEnabled is true (fail-closed). The GroupManager
// calls Poll() from its own Timer, never while shutting down or before the
// boot audit, so in those moments nothing here is touched.
// ============================================================================

// Channel version in status.json. Orders of version 1 and 2 are accepted;
// the outbox result echoes the version of the order.
const int LFPG_ADMIN_QUEUE_VERSION = 2;
const int LFPG_ADMIN_QUEUE_MAX_PER_POLL = 10;
const int LFPG_ADMIN_ACTOR_MAX = 64;

class LFPG_AdminOrder
{
    int m_Version;
    string m_Id;
    string m_Action;
    string m_GroupId;
    string m_PlayerUid;
    string m_Actor;
};

// Result of one order of a poll, held until the poll's single groups save.
class LFPG_AdminHeldResult
{
    string m_InPath;
    string m_OutPath;
    string m_Id;
    int m_Version;
    string m_Result;
    string m_Detail;
    // ok of remove_member / dissolve_group: only final once groups.json is saved.
    bool m_NeedsSave;
    string m_Action;
    string m_GroupId;
    string m_PlayerUid;
    string m_Actor;
};

class LFPG_AdminStatus
{
    int m_Version;
    int m_PollSeconds;
    ref array<string> m_Actions;
};

class LFPG_AdminQueue
{
    protected LFPG_GroupManager m_Manager;
    protected ref array<string> m_Names;
    protected bool m_DirErrorLogged;
    protected bool m_StatusErrorLogged;

    void LFPG_AdminQueue(LFPG_GroupManager manager)
    {
        m_Manager = manager;
        m_Names = new array<string>;
        m_DirErrorLogged = false;
        m_StatusErrorLogged = false;
    }

    // <32 lowercase hex>.json, nothing else.
    static bool IsValidName(string name)
    {
        if (name.Length() != 37)
            return false;
        if (name.Substring(32, 5) != ".json")
            return false;
        string hex = "0123456789abcdef";
        int i;
        for (i = 0; i < 32; i = i + 1)
        {
            if (hex.IndexOf(name.Get(i)) < 0)
                return false;
        }
        return true;
    }

    // The six order fields are all required (contract step 2).
    static bool HasAllKeys(string raw)
    {
        array<string> keys;
        if (!LFPG_TerritoryConfig.FindTopLevelKeys(raw, keys))
            return false;
        if (keys.Find("m_Version") < 0)
            return false;
        if (keys.Find("m_Id") < 0)
            return false;
        if (keys.Find("m_Action") < 0)
            return false;
        if (keys.Find("m_GroupId") < 0)
            return false;
        if (keys.Find("m_PlayerUid") < 0)
            return false;
        if (keys.Find("m_Actor") < 0)
            return false;
        return true;
    }

    protected bool EnsureDir(string path)
    {
        if (FileExist(path))
            return true;
        MakeDirectory(path);
        return FileExist(path);
    }

    protected bool EnsureDirs()
    {
        bool dirsOk = EnsureDir(LFPG_TerritoryConfig.GetConfigDir());
        if (dirsOk)
            dirsOk = EnsureDir(LFPG_TerritoryConfig.GetAdminDir());
        if (dirsOk)
            dirsOk = EnsureDir(LFPG_TerritoryConfig.GetAdminInboxDir());
        if (dirsOk)
            dirsOk = EnsureDir(LFPG_TerritoryConfig.GetAdminOutboxDir());
        if (dirsOk)
        {
            m_DirErrorLogged = false;
            return true;
        }
        if (!m_DirErrorLogged)
        {
            LFPG_Log.Error("Admin queue: cannot create " + LFPG_TerritoryConfig.GetAdminDir() + " and its inbox/outbox");
            m_DirErrorLogged = true;
        }
        return false;
    }

    protected void WriteStatus()
    {
        LFPG_AdminStatus status = new LFPG_AdminStatus();
        status.m_Version = LFPG_ADMIN_QUEUE_VERSION;
        status.m_PollSeconds = 5;
        // Only what this build executes; the panel enables buttons from it.
        status.m_Actions = new array<string>;
        status.m_Actions.Insert("remove_member");
        status.m_Actions.Insert("dissolve_group");
        LFPG_TerritoryConfig cfg = m_Manager.GetConfig();
        if (cfg)
            status.m_PollSeconds = cfg.m_AdminQueuePollSeconds;
        string err = "";
        if (!JsonFileLoader<LFPG_AdminStatus>.SaveFile(LFPG_TerritoryConfig.GetAdminStatusPath(), status, err))
        {
            if (!m_StatusErrorLogged)
            {
                LFPG_Log.Error("Admin queue: cannot write status.json: " + err);
                m_StatusErrorLogged = true;
            }
            return;
        }
        m_StatusErrorLogged = false;
    }

    // Valid order file names (<32 hex>.json) in a folder, sorted.
    protected void ListOrders(string dir)
    {
        m_Names.Clear();
        string pattern = dir + "/*.json";
        string fileName = "";
        FileAttr fileAttr;
        FindFileHandle handle = FindFile(pattern, fileName, fileAttr, FindFileFlags.DIRECTORIES);
        bool found = fileName != "";
        while (found)
        {
            if (IsValidName(fileName))
                m_Names.Insert(fileName);
            found = FindNextFile(handle, fileName, fileAttr);
        }
        CloseFindFile(handle);
        m_Names.Sort();
    }

    void Poll()
    {
        if (!m_Manager)
            return;
        if (!EnsureDirs())
            return;
        WriteStatus();

        ListOrders(LFPG_TerritoryConfig.GetAdminInboxDir());
        int count = m_Names.Count();
        if (count > LFPG_ADMIN_QUEUE_MAX_PER_POLL)
            count = LFPG_ADMIN_QUEUE_MAX_PER_POLL;
        // SG-25: every order of the poll is applied first, then groups.json is
        // saved once, then each result is written. An ok result still means
        // "applied and saved" (ADMIN-QUEUE.md): no outbox is written before the
        // save, and if the save fails every ok that needed it becomes failed.
        array<ref LFPG_AdminHeldResult> held = new array<ref LFPG_AdminHeldResult>;
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            // Stop taking orders if the server started shutting down mid-batch;
            // the ones already applied are still saved and answered below.
            if (m_Manager.IsShuttingDown())
                break;
            LFPG_AdminHeldResult one = ProcessOrder(m_Names[i]);
            if (one)
                held.Insert(one);
        }
        FinishOrders(held);
    }

    // Runs one order and returns its result to be written after the poll's
    // save, or null when there is nothing to answer.
    protected LFPG_AdminHeldResult ProcessOrder(string fileName)
    {
        string id = fileName.Substring(0, 32);
        string inPath = LFPG_TerritoryConfig.GetAdminInboxDir() + "/" + fileName;
        string outPath = LFPG_TerritoryConfig.GetAdminOutboxDir() + "/" + id + ".json";

        // 1. Already executed: a delete that did not happen last time.
        if (FileExist(outPath))
        {
            DeleteFile(inPath);
            LFPG_Log.Info("Admin order " + id + ": result already in outbox, inbox entry removed");
            return null;
        }

        string detail = "";
        string result = "";
        int resultVersion = LFPG_ADMIN_QUEUE_VERSION;
        bool savesGroups = false;
        string action = "";
        string groupId = "";
        string playerUid = "";
        string actor = "";
        LFPG_AdminOrder order = new LFPG_AdminOrder();
        string raw = "";
        string loadError = "";

        // 2. Parse and validate.
        if (!LFPG_GroupsStorage.ReadText(inPath, raw))
        {
            result = "bad_request";
            detail = "cannot read the order file";
        }
        else if (!JsonFileLoader<LFPG_AdminOrder>.LoadData(ScrubNulls(raw), order, loadError))
        {
            result = "bad_request";
            detail = "invalid JSON: " + loadError;
        }
        else if (!HasAllKeys(raw))
        {
            result = "bad_request";
            detail = "missing fields";
        }
        else if (order.m_Version != 1 && order.m_Version != 2)
        {
            result = "bad_request";
            detail = "unsupported m_Version " + order.m_Version.ToString();
        }
        else if (order.m_Id != id)
        {
            result = "bad_request";
            detail = "m_Id does not match the file name";
        }
        else
        {
            resultVersion = order.m_Version;
            action = order.m_Action;
            groupId = order.m_GroupId;
            playerUid = order.m_PlayerUid;
            actor = order.m_Actor;
            if (actor.Length() > LFPG_ADMIN_ACTOR_MAX)
                actor = actor.Substring(0, LFPG_ADMIN_ACTOR_MAX);

            // inventory_* orders belong to StorageLogger's channel now: an
            // unknown action, not a missing group.
            if (action != "remove_member" && action != "dissolve_group")
            {
                result = "bad_request";
                detail = "unknown m_Action " + action;
            }
            else if (groupId == "")
            {
                result = "bad_request";
                detail = "empty m_GroupId";
            }
            else if (action == "remove_member")
            {
                if (playerUid == "")
                {
                    result = "bad_request";
                    detail = "empty m_PlayerUid";
                }
                else
                {
                    // 3. Same path as the player leaving on their own.
                    result = m_Manager.AdminRemoveMember(groupId, playerUid, detail);
                    savesGroups = true;
                }
            }
            else
            {
                // 4. dissolve_group: group gone, flag stays abandoned.
                result = m_Manager.AdminDissolveGroup(groupId, detail);
                savesGroups = true;
            }
        }

        // 5. The result waits for the poll's save (FinishOrders).
        LFPG_AdminHeldResult held = new LFPG_AdminHeldResult();
        held.m_InPath = inPath;
        held.m_OutPath = outPath;
        held.m_Id = id;
        held.m_Version = resultVersion;
        held.m_Result = result;
        held.m_Detail = detail;
        held.m_NeedsSave = savesGroups && result == "ok";
        held.m_Action = action;
        held.m_GroupId = groupId;
        held.m_PlayerUid = playerUid;
        held.m_Actor = actor;
        return held;
    }

    // One groups save for the whole poll, then every result. Result first,
    // then remove the order. The order is deleted even if the write fails:
    // running it again would answer with a misleading result. The panel
    // times out to unknown.
    protected void FinishOrders(array<ref LFPG_AdminHeldResult> held)
    {
        int n = held.Count();
        int i;
        bool needsSave = false;
        for (i = 0; i < n; i = i + 1)
        {
            if (held[i].m_NeedsSave)
                needsSave = true;
        }
        bool saved = true;
        if (needsSave)
            saved = m_Manager.AdminSaveBatch();

        for (i = 0; i < n; i = i + 1)
        {
            LFPG_AdminHeldResult one = held[i];
            string result = one.m_Result;
            string detail = one.m_Detail;
            if (one.m_NeedsSave && !saved)
            {
                result = "failed";
                detail = detail + "; applied in memory, save failed, will retry";
            }
            WriteResult(one.m_OutPath, one.m_Version, one.m_Id, result, detail);
            if (!DeleteFile(one.m_InPath))
                LFPG_Log.Error("Admin order " + one.m_Id + ": cannot delete the inbox entry");

            string logMsg = "Admin order " + one.m_Id + " " + one.m_Action;
            if (one.m_GroupId != "")
                logMsg = logMsg + " group=" + one.m_GroupId;
            if (one.m_PlayerUid != "")
                logMsg = logMsg + " uid=" + one.m_PlayerUid;
            logMsg = logMsg + " by " + one.m_Actor + ": " + result;
            if (detail != "")
                logMsg = logMsg + " (" + detail + ")";
            LFPG_Log.Info(logMsg);
        }
    }

    // Writes outbox/<id>.json: {"m_Version":..,"m_Id":..,"m_Result":..,"m_Detail":..}.
    // Enforce has no rename (ensystem.c:528-531 offer only DeleteFile/CopyFile),
    // so the file is written in place; the panel reads a half-written outbox
    // as "no result yet".
    protected void WriteResult(string outPath, int version, string id, string result, string detail)
    {
        array<string> parts = new array<string>;
        string line = "{\"m_Version\":" + version.ToString();
        line = line + ",\"m_Id\":" + LFPG_JsonText.JsonString(id);
        line = line + ",\"m_Result\":" + LFPG_JsonText.JsonString(result);
        line = line + ",\"m_Detail\":" + LFPG_JsonText.JsonString(detail) + "}";
        parts.Insert(line);
        if (!LFPG_JsonText.WriteParts(outPath, parts))
            LFPG_Log.Error("Admin order " + id + ": cannot write the outbox result (" + result + ")");
    }

    // JSON null outside strings becomes a value of the field's type, so the
    // native parser never sees null: 0 for m_Version, "" for the string
    // fields, {} for m_Args (an inventory order may still arrive here) and
    // [] for everything else.
    static string ScrubNulls(string raw)
    {
        int len = raw.Length();
        if (raw.IndexOf("null") < 0)
            return raw;
        string scrubbed = "";
        string lastString = "";
        string current = "";
        bool inString = false;
        bool escaped = false;
        int i = 0;
        while (i < len)
        {
            string ch = raw.Get(i);
            if (inString)
            {
                scrubbed = scrubbed + ch;
                if (escaped)
                {
                    escaped = false;
                    current = current + ch;
                }
                else if (ch == "\\")
                {
                    escaped = true;
                }
                else if (ch == "\"")
                {
                    inString = false;
                    lastString = current;
                }
                else
                {
                    current = current + ch;
                }
                i = i + 1;
                continue;
            }
            if (ch == "\"")
            {
                inString = true;
                current = "";
                scrubbed = scrubbed + ch;
                i = i + 1;
                continue;
            }
            if (ch == "n" && i + 4 <= len && raw.Substring(i, 4) == "null")
            {
                scrubbed = scrubbed + NullReplacement(lastString);
                i = i + 4;
                continue;
            }
            scrubbed = scrubbed + ch;
            i = i + 1;
        }
        return scrubbed;
    }

    protected static string NullReplacement(string key)
    {
        if (key == "m_Version")
            return "0";
        if (key == "m_Args")
            return "{}";
        if (key == "m_Id" || key == "m_Action" || key == "m_GroupId" || key == "m_PlayerUid" || key == "m_Actor")
            return "\"\"";
        return "[]";
    }
};
