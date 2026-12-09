// ============================================================================
// LFPG_AdminQueue.c - 4_World/managers
// File command channel for the admin panel (ADMIN-QUEUE.md, contract v1).
//
//   $profile:SimpleGroup/admin/inbox/<id>.json    panel writes, mod executes and deletes
//   $profile:SimpleGroup/admin/outbox/<id>.json   mod writes the result
//   $profile:SimpleGroup/admin/status.json        mod rewrites it every poll (heartbeat)
//
// Only built when m_AdminQueueEnabled is true (fail-closed). The GroupManager
// calls Poll() from its own Timer, never while shutting down or before the
// boot audit, so in those moments nothing here is touched.
// ============================================================================

const int LFPG_ADMIN_QUEUE_VERSION = 1;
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

class LFPG_AdminResult
{
    int m_Version;
    string m_Id;
    string m_Result;
    string m_Detail;
};

class LFPG_AdminStatus
{
    int m_Version;
    int m_PollSeconds;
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

    // Valid order file names in the inbox, sorted.
    protected void ListInbox()
    {
        m_Names.Clear();
        string pattern = LFPG_TerritoryConfig.GetAdminInboxDir() + "/*.json";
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

        ListInbox();
        int count = m_Names.Count();
        if (count > LFPG_ADMIN_QUEUE_MAX_PER_POLL)
            count = LFPG_ADMIN_QUEUE_MAX_PER_POLL;
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            // Stop at once if the server started shutting down mid-batch.
            if (m_Manager.IsShuttingDown())
                return;
            ProcessOrder(m_Names[i]);
        }
    }

    protected void ProcessOrder(string fileName)
    {
        string id = fileName.Substring(0, 32);
        string inPath = LFPG_TerritoryConfig.GetAdminInboxDir() + "/" + fileName;
        string outPath = LFPG_TerritoryConfig.GetAdminOutboxDir() + "/" + id + ".json";

        // 1. Already executed: a delete that did not happen last time.
        if (FileExist(outPath))
        {
            DeleteFile(inPath);
            LFPG_Log.Info("Admin order " + id + ": result already in outbox, inbox entry removed");
            return;
        }

        string detail = "";
        string result = "";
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
        else if (!JsonFileLoader<LFPG_AdminOrder>.LoadData(raw, order, loadError))
        {
            result = "bad_request";
            detail = "invalid JSON: " + loadError;
        }
        else if (!HasAllKeys(raw))
        {
            result = "bad_request";
            detail = "missing fields";
        }
        else if (order.m_Version != LFPG_ADMIN_QUEUE_VERSION)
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
            action = order.m_Action;
            groupId = order.m_GroupId;
            playerUid = order.m_PlayerUid;
            actor = order.m_Actor;
            if (actor.Length() > LFPG_ADMIN_ACTOR_MAX)
                actor = actor.Substring(0, LFPG_ADMIN_ACTOR_MAX);

            if (groupId == "")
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
                }
            }
            else if (action == "dissolve_group")
            {
                // 4. Group gone, flag stays abandoned.
                result = m_Manager.AdminDissolveGroup(groupId, detail);
            }
            else
            {
                result = "bad_request";
                detail = "unknown m_Action " + action;
            }
        }

        // 5. Result first, then remove the order.
        LFPG_AdminResult res = new LFPG_AdminResult();
        res.m_Version = LFPG_ADMIN_QUEUE_VERSION;
        res.m_Id = id;
        res.m_Result = result;
        res.m_Detail = detail;
        string saveError = "";
        if (!JsonFileLoader<LFPG_AdminResult>.SaveFile(outPath, res, saveError))
        {
            // The order is deleted anyway: running it again would answer with a
            // misleading result. The panel times out to unknown and the admin checks.
            LFPG_Log.Error("Admin order " + id + ": cannot write the outbox result (" + result + "): " + saveError);
        }
        if (!DeleteFile(inPath))
            LFPG_Log.Error("Admin order " + id + ": cannot delete the inbox entry");

        string logMsg = "Admin order " + id + " " + action + " group=" + groupId;
        if (playerUid != "")
            logMsg = logMsg + " uid=" + playerUid;
        logMsg = logMsg + " by " + actor + ": " + result;
        if (detail != "")
            logMsg = logMsg + " (" + detail + ")";
        LFPG_Log.Info(logMsg);
    }
};
