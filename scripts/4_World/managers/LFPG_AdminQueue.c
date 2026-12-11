// ============================================================================
// LFPG_AdminQueue.c - 4_World/managers
// File command channel for the admin panel (ADMIN-QUEUE.md v1, SPEC-V2 §1 v2).
//
//   $profile:SimpleGroup/admin/inbox/<id>.json    panel writes, mod executes and deletes
//   $profile:SimpleGroup/admin/outbox/<id>.json   mod writes the result
//   $profile:SimpleGroup/admin/status.json        mod rewrites it every poll (heartbeat)
//   $profile:SimpleGroup/admin/pending/<steam64>/<id>.json
//                                                 V2b edits waiting for a disconnected player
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
// SPEC-V2 §1.5: a pending edit older than 30 days ends as expired.
const int LFPG_ADMIN_PENDING_MAX_AGE_SEC = 2592000;
// How often pending queues of players that never come back are swept.
const int LFPG_ADMIN_PENDING_SWEEP_SEC = 3600;

// One step of an item path (SPEC-V2 §1.5): exactly one of the three is set.
class LFPG_PathStep
{
    bool hands;
    string slot;
    ref array<int> cargo;
};

// v2 m_Args. Field names are the JSON keys of the contract; the ones an
// action does not use stay empty. JSON nulls are rewritten before parsing
// (ScrubNulls), so an absent value reads as an empty array, "" or 0.
class LFPG_AdminArgs
{
    ref array<int> net;
    string type;
    ref array<ref LFPG_PathStep> path;
    ref array<int> parent_net;
    ref array<ref LFPG_PathStep> parent_path;
    int quantity;
    string id;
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
    // Only in pending/ files: UTC seconds when the mod queued the order.
    int m_QueuedAt;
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
    ref array<string> m_DataParts;
    bool m_IsEdit;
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
    // steam64 -> network id of the character seen on the previous poll.
    // Pending edits wait until the same character was there one poll ago.
    protected ref map<string, string> m_SeenPlayers;
    protected int m_LastSweep;

    void LFPG_AdminQueue(LFPG_GroupManager manager)
    {
        m_Manager = manager;
        m_Names = new array<string>;
        m_DirErrorLogged = false;
        m_StatusErrorLogged = false;
        m_SeenPlayers = new map<string, string>;
        m_LastSweep = 0;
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
            dirsOk = EnsureDir(LFPG_TerritoryConfig.GetAdminPendingDir());
        if (dirsOk)
        {
            m_DirErrorLogged = false;
            return true;
        }
        if (!m_DirErrorLogged)
        {
            LFPG_Log.Error("Admin queue: cannot create " + LFPG_TerritoryConfig.GetAdminDir() + " and its inbox/outbox/pending");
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
        status.m_Actions.Insert("inventory_remove");
        status.m_Actions.Insert("inventory_add");
        status.m_Actions.Insert("inventory_cancel");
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

        // V2b (§1.5): queued edits of players who are back, then the sweep
        // of queues that have been waiting more than 30 days.
        if (m_Manager.IsShuttingDown())
            return;
        ProcessPending();
        int now = LFPG_InventorySnapshot.UtcEpoch();
        if (m_LastSweep == 0 || now - m_LastSweep >= LFPG_ADMIN_PENDING_SWEEP_SEC)
        {
            m_LastSweep = now;
            SweepExpired(now);
        }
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
        array<string> dataParts = null;
        bool isEdit = false;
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

            if (action == "inventory_remove" || action == "inventory_add")
            {
                if (order.m_Version < 2)
                {
                    result = "bad_request";
                    detail = action + " needs m_Version 2";
                }
                else if (!LFPG_InventorySnapshot.IsSteam64(playerUid))
                {
                    result = "bad_request";
                    detail = "m_PlayerUid is not a Steam64";
                }
                else
                {
                    dataParts = new array<string>;
                    result = RunInventoryEdit(order, raw, dataParts, detail);
                    isEdit = true;
                }
            }
            else if (action == "inventory_cancel")
            {
                if (order.m_Version < 2)
                {
                    result = "bad_request";
                    detail = "inventory_cancel needs m_Version 2";
                }
                else if (!LFPG_InventorySnapshot.IsSteam64(playerUid))
                {
                    result = "bad_request";
                    detail = "m_PlayerUid is not a Steam64";
                }
                else
                {
                    result = RunCancel(order, detail);
                }
            }
            else if (action == "inventory_snapshot")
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
                    savesGroups = true;
                }
            }
            else if (action == "dissolve_group")
            {
                // 4. Group gone, flag stays abandoned.
                result = m_Manager.AdminDissolveGroup(groupId, detail);
                savesGroups = true;
            }
            else
            {
                result = "bad_request";
                detail = "unknown m_Action " + action;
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
        held.m_DataParts = dataParts;
        held.m_IsEdit = isEdit;
        held.m_NeedsSave = savesGroups && result == "ok";
        held.m_Action = action;
        held.m_GroupId = groupId;
        held.m_PlayerUid = playerUid;
        held.m_Actor = actor;
        return held;
    }

    // One groups save for the whole poll, then every result. Result first,
    // then remove the order. A queued order keeps waiting in pending/ and gets
    // its final result later in the same outbox file. The order is deleted
    // even if the write fails: running it again would answer with a misleading
    // result. The panel times out to unknown.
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
            WriteResult(one.m_OutPath, one.m_Version, one.m_Id, result, detail, one.m_DataParts, one.m_IsEdit);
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

    // ------------------------------------------------------------------
    // V2b: inventory_remove / inventory_add / inventory_cancel
    // ------------------------------------------------------------------

    // Writes outbox/<id>.json, enforcing the 256 KB cap. A snapshot that does
    // not fit turns a read into failed; an edit is already applied, so it
    // stays ok without m_Data. Enforce has no rename (ensystem.c:528-531
    // offer only DeleteFile/CopyFile), so the file is written in place; the
    // panel reads a half-written outbox as "no result yet".
    protected void WriteResult(string outPath, int version, string id, inout string result, inout string detail, array<string> dataParts, bool isEdit)
    {
        array<string> outParts = BuildResultParts(version, id, result, detail, dataParts);
        if (LFPG_InventorySnapshot.PartsBytes(outParts) > LFPG_ADMIN_OUTBOX_MAX_BYTES)
        {
            int tooBig = LFPG_InventorySnapshot.PartsBytes(outParts);
            if (isEdit && result == "ok")
            {
                detail = detail + "; snapshot too large";
            }
            else
            {
                result = "failed";
                detail = "snapshot too large";
            }
            outParts = BuildResultParts(version, id, result, detail, null);
            LFPG_Log.Info("Admin order " + id + ": result of " + tooBig.ToString() + " bytes is over the outbox cap");
        }
        if (!LFPG_InventorySnapshot.WriteParts(outPath, outParts))
            LFPG_Log.Error("Admin order " + id + ": cannot write the outbox result (" + result + ")");
    }

    // JSON null outside strings becomes a value of the field's type, so the
    // native parser never sees null: 0 for numbers, false for hands, "" for
    // strings, {} for m_Args and [] for everything else (net, path, ...).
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
        if (key == "quantity" || key == "m_Version" || key == "m_QueuedAt")
            return "0";
        if (key == "hands")
            return "false";
        if (key == "m_Args")
            return "{}";
        if (key == "type" || key == "slot" || key == "id")
            return "\"\"";
        if (key == "m_Id" || key == "m_Action" || key == "m_GroupId" || key == "m_PlayerUid" || key == "m_Actor")
            return "\"\"";
        return "[]";
    }

    // Argument checks of §1.2 / §1.3 that need no game state.
    protected static bool CheckEditArgs(LFPG_AdminOrder order, out string detail)
    {
        LFPG_AdminArgs args = order.m_Args;
        if (!args)
        {
            detail = "missing m_Args";
            return false;
        }
        if (args.type == "")
        {
            detail = "missing type";
            return false;
        }
        if (order.m_Action == "inventory_remove")
        {
            bool hasNet = LFPG_InventoryEdit.HasNet(args.net);
            bool hasPath = LFPG_InventoryEdit.HasPath(args.path);
            if (!hasNet && !hasPath)
            {
                detail = "missing net or path";
                return false;
            }
            if (hasNet && !LFPG_InventoryEdit.IsValidNet(args.net))
            {
                detail = "net must be [low, high]";
                return false;
            }
            if (hasPath && !LFPG_InventoryEdit.IsValidPath(args.path, true))
            {
                detail = "invalid path";
                return false;
            }
            return true;
        }
        bool hasParentNet = LFPG_InventoryEdit.HasNet(args.parent_net);
        bool hasParentPath = LFPG_InventoryEdit.HasPath(args.parent_path);
        if (hasParentNet && hasParentPath)
        {
            detail = "parent_net and parent_path together";
            return false;
        }
        if (hasParentNet && !LFPG_InventoryEdit.IsValidNet(args.parent_net))
        {
            detail = "parent_net must be [low, high]";
            return false;
        }
        if (hasParentPath && !LFPG_InventoryEdit.IsValidPath(args.parent_path, true))
        {
            detail = "invalid parent_path";
            return false;
        }
        if (args.quantity < 0)
        {
            detail = "quantity must be positive";
            return false;
        }
        return true;
    }

    // §1.2 / §1.3 / §1.5: apply to the connected player, or queue the order
    // for a disconnected one (path addressing only: net does not survive).
    protected string RunInventoryEdit(LFPG_AdminOrder order, string raw, array<string> dataParts, out string detail)
    {
        if (!CheckEditArgs(order, detail))
            return "bad_request";
        string steam64 = order.m_PlayerUid;
        PlayerBase player = LFPG_InventorySnapshot.FindOnlinePlayer(steam64);
        if (!player)
        {
            LFPG_AdminArgs args = order.m_Args;
            if (order.m_Action == "inventory_remove" && !LFPG_InventoryEdit.HasPath(args.path))
            {
                detail = "player is not connected: a queued remove needs path";
                return "bad_request";
            }
            if (order.m_Action == "inventory_add" && LFPG_InventoryEdit.HasNet(args.parent_net))
            {
                detail = "player is not connected: a queued add needs parent_path";
                return "bad_request";
            }
            return QueueOrder(raw, steam64, order.m_Id, detail);
        }
        if (!player.IsAlive())
        {
            detail = "player is dead";
            return "not_alive";
        }
        return ApplyEdit(player, steam64, order, dataParts, detail);
    }

    // Runs the edit on a living player; on ok, dataParts gets a new snapshot.
    protected string ApplyEdit(PlayerBase player, string steam64, LFPG_AdminOrder order, array<string> dataParts, out string detail)
    {
        string result = "";
        EntityAI removed = null;
        if (order.m_Action == "inventory_remove")
        {
            // A queued remove carries the path only; a live one may carry both.
            if (!LFPG_InventoryEdit.HasNet(order.m_Args.net) || order.m_QueuedAt > 0)
                order.m_Args.net = null;
            result = LFPG_InventoryEdit.ApplyRemove(player, order.m_Args, detail, removed);
        }
        else
        {
            if (order.m_QueuedAt > 0)
                order.m_Args.parent_net = null;
            result = LFPG_InventoryEdit.ApplyAdd(player, order.m_Args, detail);
        }
        if (result != "ok")
            return result;

        string playerName = "";
        PlayerIdentity identity = player.GetIdentity();
        if (identity)
            playerName = identity.GetName();
        LFPG_InventorySnapshot snap = new LFPG_InventorySnapshot();
        snap.SetSkip(removed);
        snap.Build(player, steam64, playerName, "live");
        dataParts.InsertAll(snap.GetParts());
        detail = detail + ", items=" + snap.GetItemCount().ToString();
        if (snap.IsTruncated())
            detail = detail + ", truncated";
        return "ok";
    }

    // §1.5: pending/<steam64>/<id>.json holds the order as received plus
    // m_QueuedAt (UTC seconds) for the 30-day expiry.
    protected string QueueOrder(string raw, string steam64, string id, out string detail)
    {
        string body = raw.Trim();
        if (body.Length() < 2 || body.Substring(0, 1) != "{")
        {
            detail = "cannot queue: order is not a JSON object";
            return "failed";
        }
        string dir = LFPG_TerritoryConfig.GetAdminPendingDir() + "/" + steam64;
        if (!EnsureDir(dir))
        {
            detail = "cannot create " + dir;
            return "failed";
        }
        string stamped = "{\"m_QueuedAt\":" + LFPG_InventorySnapshot.UtcEpoch().ToString() + ",";
        stamped = stamped + body.Substring(1, body.Length() - 1);
        array<string> parts = new array<string>;
        parts.Insert(stamped);
        if (!LFPG_InventorySnapshot.WriteParts(dir + "/" + id + ".json", parts))
        {
            detail = "cannot write the pending order";
            return "failed";
        }
        detail = "player is not connected: queued until they are back";
        return "queued";
    }

    // §1.5: inventory_cancel {"id": "<pending id>"}. The pending order gets
    // cancelled in its own outbox; this order is ok, or not_found when the
    // pending order no longer exists (already applied, expired or cancelled).
    protected string RunCancel(LFPG_AdminOrder order, out string detail)
    {
        LFPG_AdminArgs args = order.m_Args;
        if (!args || !IsValidName(args.id + ".json"))
        {
            detail = "m_Args.id must be a pending order id";
            return "bad_request";
        }
        string pendingPath = LFPG_TerritoryConfig.GetAdminPendingDir() + "/" + order.m_PlayerUid + "/" + args.id + ".json";
        if (!FileExist(pendingPath))
        {
            detail = "no pending order " + args.id + " for this player";
            return "not_found";
        }
        if (!DeleteFile(pendingPath))
        {
            detail = "cannot delete the pending order";
            return "failed";
        }
        string targetResult = "cancelled";
        string targetDetail = "cancelled from the panel by " + order.m_Actor;
        string targetOut = LFPG_TerritoryConfig.GetAdminOutboxDir() + "/" + args.id + ".json";
        WriteResult(targetOut, 2, args.id, targetResult, targetDetail, null, false);
        LFPG_Log.Info("Admin order " + args.id + " uid=" + order.m_PlayerUid + ": cancelled (pending)");
        detail = "pending order " + args.id + " cancelled";
        return "ok";
    }

    // §1.5: edits queued for players who are back. A player's queue runs
    // once the same living character was already there on the previous poll,
    // so the character is fully loaded. At most 10 orders per poll.
    protected void ProcessPending()
    {
        map<string, string> seenNow = new map<string, string>;
        array<Man> players = new array<Man>;
        GetGame().GetPlayers(players);
        int budget = LFPG_ADMIN_QUEUE_MAX_PER_POLL;
        int count = players.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            PlayerBase player = PlayerBase.Cast(players[i]);
            if (!player || !player.IsAlive())
                continue;
            PlayerIdentity identity = player.GetIdentity();
            if (!identity)
                continue;
            string steam64 = identity.GetPlainId();
            if (!LFPG_InventorySnapshot.IsSteam64(steam64))
                continue;
            int netLow;
            int netHigh;
            player.GetNetworkID(netLow, netHigh);
            string netKey = netLow.ToString() + ":" + netHigh.ToString();
            seenNow.Set(steam64, netKey);
            string seenBefore = "";
            if (!m_SeenPlayers.Find(steam64, seenBefore) || seenBefore != netKey)
                continue;
            if (budget <= 0)
                continue;

            string dir = LFPG_TerritoryConfig.GetAdminPendingDir() + "/" + steam64;
            if (!FileExist(dir))
                continue;
            ListOrders(dir);
            int pendingCount = m_Names.Count();
            int p;
            for (p = 0; p < pendingCount && budget > 0; p = p + 1)
            {
                if (m_Manager.IsShuttingDown())
                    return;
                FinishPending(player, steam64, m_Names[p], 0);
                budget = budget - 1;
            }
        }
        m_SeenPlayers = seenNow;
    }

    // Gives one pending order its final result and removes it. player is
    // null in the expiry sweep (only expired orders are finished there).
    protected void FinishPending(PlayerBase player, string steam64, string fileName, int sweepNow)
    {
        string id = fileName.Substring(0, 32);
        string pendingPath = LFPG_TerritoryConfig.GetAdminPendingDir() + "/" + steam64 + "/" + fileName;
        string outPath = LFPG_TerritoryConfig.GetAdminOutboxDir() + "/" + id + ".json";
        string result = "";
        string detail = "";
        array<string> dataParts = null;
        LFPG_AdminOrder order = new LFPG_AdminOrder();
        string raw = "";
        string loadError = "";
        int now = sweepNow;
        if (now == 0)
            now = LFPG_InventorySnapshot.UtcEpoch();

        if (!LFPG_GroupsStorage.ReadText(pendingPath, raw))
        {
            result = "failed";
            detail = "cannot read the pending order";
        }
        else if (!JsonFileLoader<LFPG_AdminOrder>.LoadData(ScrubNulls(raw), order, loadError))
        {
            result = "bad_request";
            detail = "pending order does not parse: " + loadError;
        }
        else if (order.m_QueuedAt > 0 && now - order.m_QueuedAt > LFPG_ADMIN_PENDING_MAX_AGE_SEC)
        {
            result = "expired";
            detail = "pending for more than 30 days";
        }
        else if (!player)
        {
            // Sweep: not expired yet, keep waiting.
            return;
        }
        else if (order.m_Id != id || order.m_PlayerUid != steam64)
        {
            result = "bad_request";
            detail = "pending order does not match its file";
        }
        else if (!player.m_LFPG_SavedCharacter)
        {
            result = "not_found";
            detail = "character changed";
        }
        else if (!order.m_Args || (order.m_Action != "inventory_remove" && order.m_Action != "inventory_add"))
        {
            result = "bad_request";
            detail = "pending order is not an inventory edit";
        }
        else
        {
            dataParts = new array<string>;
            result = ApplyEdit(player, steam64, order, dataParts, detail);
        }

        // The sweep only closes expired orders; a read or parse problem
        // there waits for the player's own pass.
        if (!player && result != "expired")
            return;

        // Final result over the queued one, then the pending file goes.
        WriteResult(outPath, 2, id, result, detail, dataParts, true);
        if (!DeleteFile(pendingPath))
            LFPG_Log.Error("Admin order " + id + ": cannot delete the pending entry");
        string logMsg = "Admin order " + id + " " + order.m_Action + " uid=" + steam64 + " (pending): " + result;
        if (detail != "")
            logMsg = logMsg + " (" + detail + ")";
        LFPG_Log.Info(logMsg);
    }

    // Queues of players that do not come back: expire what is over 30 days.
    protected void SweepExpired(int now)
    {
        array<string> owners = new array<string>;
        string pattern = LFPG_TerritoryConfig.GetAdminPendingDir() + "/*";
        string entryName = "";
        FileAttr entryAttr;
        FindFileHandle handle = FindFile(pattern, entryName, entryAttr, FindFileFlags.DIRECTORIES);
        bool found = entryName != "";
        while (found)
        {
            if (LFPG_InventorySnapshot.IsSteam64(entryName))
                owners.Insert(entryName);
            found = FindNextFile(handle, entryName, entryAttr);
        }
        CloseFindFile(handle);

        int ownerCount = owners.Count();
        int o;
        for (o = 0; o < ownerCount; o = o + 1)
        {
            if (m_Manager.IsShuttingDown())
                return;
            ListOrders(LFPG_TerritoryConfig.GetAdminPendingDir() + "/" + owners[o]);
            array<string> names = new array<string>;
            names.InsertAll(m_Names);
            int nameCount = names.Count();
            int n;
            for (n = 0; n < nameCount; n = n + 1)
            {
                FinishPending(null, owners[o], names[n], now);
            }
        }
    }
};
