// ============================================================================
// LFPG_AdminQueue.c - 4_World/managers
// File command channel for the admin panel (ADMIN-QUEUE.md v1, SPEC-V2 §1 v2).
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
// Outbox size cap of the v2 contract (256 KB).
const int LFPG_ADMIN_OUTBOX_MAX_BYTES = 262144;

// v2: optional object. inventory_snapshot takes no arguments; the class
// only gives the parser a place for the object.
class LFPG_AdminArgs
{
};

class LFPG_AdminOrder
{
    int m_Version;
    string m_Id;
    string m_Action;
    string m_GroupId;
    string m_PlayerUid;
    string m_Actor;
    ref LFPG_AdminArgs m_Args;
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
        status.m_Actions.Insert("inventory_snapshot");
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
        int resultVersion = LFPG_ADMIN_QUEUE_VERSION;
        array<string> dataParts = null;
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

            if (action == "inventory_snapshot")
            {
                if (order.m_Version < 2)
                {
                    result = "bad_request";
                    detail = "inventory_snapshot needs m_Version 2";
                }
                else if (!LFPG_InventorySnapshot.IsSteam64(playerUid))
                {
                    result = "bad_request";
                    detail = "m_PlayerUid is not a Steam64";
                }
                else
                {
                    dataParts = new array<string>;
                    result = RunInventorySnapshot(playerUid, dataParts, detail);
                }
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
        array<string> outParts = BuildResultParts(resultVersion, id, result, detail, dataParts);
        if (LFPG_InventorySnapshot.PartsBytes(outParts) > LFPG_ADMIN_OUTBOX_MAX_BYTES)
        {
            int tooBig = LFPG_InventorySnapshot.PartsBytes(outParts);
            result = "failed";
            detail = "snapshot too large";
            outParts = BuildResultParts(resultVersion, id, result, detail, null);
            LFPG_Log.Info("Admin order " + id + ": result of " + tooBig.ToString() + " bytes is over the outbox cap");
        }
        if (!LFPG_InventorySnapshot.WriteParts(outPath, outParts))
        {
            // The order is deleted anyway: running it again would answer with a
            // misleading result. The panel times out to unknown and the admin checks.
            LFPG_Log.Error("Admin order " + id + ": cannot write the outbox result (" + result + ")");
        }
        if (!DeleteFile(inPath))
            LFPG_Log.Error("Admin order " + id + ": cannot delete the inbox entry");

        string logMsg = "Admin order " + id + " " + action;
        if (groupId != "")
            logMsg = logMsg + " group=" + groupId;
        if (playerUid != "")
            logMsg = logMsg + " uid=" + playerUid;
        logMsg = logMsg + " by " + actor + ": " + result;
        if (detail != "")
            logMsg = logMsg + " (" + detail + ")";
        LFPG_Log.Info(logMsg);
    }
    // {"m_Version":..,"m_Id":..,"m_Result":..,"m_Detail":..[,"m_Data":..]}
    protected array<string> BuildResultParts(int version, string id, string result, string detail, array<string> dataParts)
    {
        array<string> parts = new array<string>;
        string head = "{\"m_Version\":" + version.ToString();
        head = head + ",\"m_Id\":" + LFPG_InventorySnapshot.JsonString(id);
        head = head + ",\"m_Result\":" + LFPG_InventorySnapshot.JsonString(result);
        head = head + ",\"m_Detail\":" + LFPG_InventorySnapshot.JsonString(detail);
        if (dataParts && dataParts.Count() > 0)
        {
            parts.Insert(head + ",\"m_Data\":");
            int count = dataParts.Count();
            int i;
            for (i = 0; i < count; i = i + 1)
            {
                parts.Insert(dataParts[i]);
            }
            parts.Insert("}");
        }
        else
        {
            parts.Insert(head + "}");
        }
        return parts;
    }

    // SPEC-V2 §1.1 and §1.5: live snapshot when connected, else the snapshot
    // saved at disconnect, else not_online. Fills dataParts only on ok.
    protected string RunInventorySnapshot(string steam64, array<string> dataParts, out string detail)
    {
        PlayerBase player = LFPG_InventorySnapshot.FindOnlinePlayer(steam64);
        if (player)
        {
            if (!player.IsAlive())
            {
                detail = "player is dead";
                return "not_alive";
            }
            string playerName = "";
            PlayerIdentity identity = player.GetIdentity();
            if (identity)
                playerName = identity.GetName();
            LFPG_InventorySnapshot snap = new LFPG_InventorySnapshot();
            snap.Build(player, steam64, playerName, "live");
            dataParts.InsertAll(snap.GetParts());
            detail = "items=" + snap.GetItemCount().ToString();
            if (snap.IsTruncated())
                detail = detail + ", truncated";
            return "ok";
        }

        string snapPath = LFPG_InventorySnapshot.SnapshotPath(steam64);
        if (!FileExist(snapPath))
        {
            detail = "player is not connected and has no disconnect snapshot";
            return "not_online";
        }
        string raw = "";
        if (!LFPG_GroupsStorage.ReadText(snapPath, raw) || raw.Length() < 2 || raw.Substring(0, 1) != "{")
        {
            detail = "cannot read the disconnect snapshot";
            return "failed";
        }
        dataParts.Insert(raw);
        detail = "disconnect snapshot";
        return "ok";
    }
};
