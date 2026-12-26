// ============================================================================
// LFPG_GroupManager.c - 4_World/managers
// Singleton SERVER-SIDE - el corazon del sistema de grupos
//
// OPTIMIZACIONES:
//  - m_PlayerToGroup: O(1) lookup para IsInBuildZone (hot path)
//  - m_GroupNames: O(1) validacion de nombres unicos
//  - m_FlagPositions: array para territory overlap (no GetObjectsAtPosition)
//  - Sin m_FlagToGroup (redundante: flag.m_GroupID es suficiente)
//  - Timer class para tick periodico (inmune al bug CallLater 4.5h)
//  - Recoverable JSON save (tmp -> bak -> final), not atomic
//  - RPC rate limiting por jugador
//  - Deploy/Garden counters O(1) (no proximity scan en runtime)
// ============================================================================

// Logical payload version. Disk envelope versions belong to LFPG_GroupsStorage.
const int LFPG_GROUPS_FILE_VERSION = 1;
// Metres from the flag origin where a battery dropped by a T3 class swap lands
// (clear of the rock pile at the base).
const float LFPG_FLAG_BATTERY_DROP_DIST = 1.0;

class LFPG_GroupManager
{
    // Radius scans per validation tick. The interval still gates each flag.
    static const int LFPG_BASE_REFRESH_BATCH = 4;
    // ========================================================================
    // SINGLETON
    // ========================================================================
    private static ref LFPG_GroupManager s_Instance;

    static LFPG_GroupManager Get()
    {
        return s_Instance;
    }

    static void Create()
    {
        if (!s_Instance)
        {
            s_Instance = new LFPG_GroupManager();
        }
    }

    static void Destroy()
    {
        s_Instance = null;
    }

    // ========================================================================
    // DATA STRUCTURES
    // ========================================================================
    protected ref LFPG_TerritoryConfig m_Config;

    // PERF (issue #24, PR1): tier durations resolved once in Init so
    // ComputeCurrentRaiseProgress (called per territory/build check) skips the
    // config lookup + array-bounds walk. Falls back to config when empty.
    protected ref array<int> m_TierDurCache;

    // Primary storage: groupID -> GroupData
    protected ref map<string, ref LFPG_GroupData> m_Groups;

    // Fast lookups
    protected ref map<string, string> m_PlayerToGroup;
    protected ref map<string, bool> m_GroupNames;

    // Flag position cache - for territory overlap checks
    protected ref array<ref LFPG_FlagPositionCache> m_FlagPositions;

    // Flag entity references (groupID -> flag) - runtime only
    protected ref map<string, LFPG_FlagBase> m_GroupFlags;

    // RPC rate limiting: playerUID -> last RPC time (ms)
    protected ref map<string, int> m_RPCThrottle;

    // Periodic validation timer (Timer class, NOT CallLater)
    protected ref Timer m_ValidationTimer;

    // Spread timer (0.1 s): one vehicle flag or one recount group per step.
    protected ref Timer m_SpreadTimer;

    // Lifetime upkeep of protected vehicles between validation ticks (1 s).
    // Created only with the vehicle option on.
    protected ref Timer m_VehicleLifetimeTimer;

    // PERF (issue #24, PR2): unico timer de drenaje de baterias T3.
    // Antes cada T3 tenia el suyo (m_BatteryDrainTimer): N timers, N lookups
    // de config por tick. El drain por bandera y periodo no cambian.
    // El timer global solo despacha (cada 1 s); cada bateria conserva su propio
    // vencimiento a 10 s desde que se registro, como hacia Timer.Run al insertar.
    static const float LFPG_BATTERY_SCHED_SEC = 1.0;
    static const int LFPG_BATTERY_DRAIN_PERIOD_MS = 10000;
    // See FlagExpiryDrifted.
    static const int LFPG_FLAG_EXPIRY_DRIFT_SECONDS = 3600;
    // SG-25: membership changes ask for a save instead of writing at once; the
    // requests that arrive within this window share one full save. 1 s keeps
    // a crash from losing more than a second of changes.
    static const int LFPG_SAVE_COALESCE_MS = 1000;
    // SPEC-F2 storage_counts.json format version and minimum gap between writes
    // triggered by single-group recalibrations.
    static const int LFPG_STORAGE_COUNTS_VERSION = 1;
    static const int LFPG_STORAGE_COUNTS_MIN_GAP_MS = 60000;
    protected ref Timer m_BatteryTickTimer;

    // Admin command channel (ADMIN-QUEUE.md v1). Both stay null unless
    // m_AdminQueueEnabled: no folder, no file read, no timer.
    protected ref LFPG_AdminQueue m_AdminQueue;
    protected ref Timer m_AdminQueueTimer;
    // Event log (SPEC-V2 §3). Null unless m_EventsEnabled; flushed by the same
    // timer as the channel, which also runs when only the event log is on.
    protected ref LFPG_EventLog m_EventLog;
    // Event log only: who asked for the change being applied, a steam64 or
    // LFPG_EVENT_BY_ADMIN. Set around it; empty when nobody did.
    protected string m_EventActor;
    // Why the last SaveGroups attempt failed; empty when it did not fail.
    protected string m_LastSaveError;
    // SPEC-F2 storage_counts.json: a single-group recalibration marks it dirty;
    // the poll tick writes it at most once per LFPG_STORAGE_COUNTS_MIN_GAP_MS.
    protected bool m_StorageCountsDirty;
    protected int m_StorageCountsWrittenAt;
    protected bool m_StorageCountsErrorLogged;
    // Perf log (#10): TickCount units are calibrated against GetTime once at boot.
    protected bool m_PerfLog;
    protected float m_PerfTicksPerMs;
    protected int m_PerfCalTick;
    protected int m_PerfCalTime;

    // T3 con bateria drenando, independiente de grupos: incluye banderas
    // abandonadas, pendientes y las de grupos disueltos. Refs debiles: una
    // entidad borrada queda null y el tick la poda. Arrays paralelos.
    protected ref array<LFPG_Flag_T3_Electric> m_BatteryFlags;
    protected ref array<int> m_BatteryDueMs;

    // FIX H4+H5: Buffers reutilizables (no allocar en ticks)
    protected ref array<string> m_OrphanBuffer;
    protected ref array<Man> m_PlayerSearchBuffer;
    protected ref array<Man> m_SyncRecipientBuffer;
    protected ref array<Object> m_RecalObjectBuffer;
    protected ref array<CargoBase> m_RecalCargoBuffer;

    // A flag can arrive before storage is ready. Keep its saved owner until
    // the one-shot audit has loaded this world's groups and resolved the flags.
    protected ref array<LFPG_FlagBase> m_PendingFlags;

    // AUDIT #10 L1-F05: banderas que calcularon estado con m_Config == null (las
    // entidades se restauran dentro de super.OnInit, antes de Init()). Se
    // re-inicializan en cuanto la config esta cargada.
    protected ref array<LFPG_FlagBase> m_ConfigPendingFlags;

    // Ticks consecutivos que un grupo lleva sin bandera viva: groupID -> strikes.
    protected ref map<string, int> m_OrphanStrikes;

    // true mientras el server se apaga: no se disuelve nada durante el apagado.
    protected bool m_IsShuttingDown;

    // Red de seguridad: si al arrancar demasiados grupos aparecen sin bandera, el
    // estado se cargo mal. Se desactiva la disolucion automatica en esa sesion.
    protected bool m_DissolveDisabled;
    protected bool m_DissolveDisabledLogged;
    protected bool m_AutoDissolveBlockedLogged;

    // FIX M2: Dirty flag para saves diferidos (counters)
    protected bool m_IsDirty;
    protected bool m_SaveScheduled;
    // Only this live session may finish its own verified pending promotion.
    protected bool m_HasVerifiedGroupsTmp;
    // F1 (#20): last written or recovered slot (1 = .bak, 2 = .bak2, 0 = unknown).
    protected int m_LastBackupSlot;
    // Exact text of the files this session has already verified in full. A file
    // that still holds the same text needs no new parse or checksum.
    protected string m_VerifiedFinalText;
    protected string m_VerifiedBak1Text;
    protected string m_VerifiedBak2Text;
    // Where the last save spent its time, for the perf line.
    protected string m_SavePerfParts;

    // One-shot boot audit after initial restoration. Pending registration also
    // handles entities restored before Init; do not assume one engine order.
    protected bool m_BootAuditDone;

    // groups.json or its backup exists but could not be used. Saves must not
    // replace those files. A fresh install (neither file present) leaves this false.
    protected bool m_GroupsLoadFailed;
    protected bool m_GroupsSourceMissing;
    // Retired C2S routes are ignored. Logged once so a modified client cannot flood the RPT.
    protected bool m_LoggedRetiredRpc;

    // FIX F: Recalibracion periodica de counters
    // Primer tick: siempre recalibrar (post-startup)
    // Ticks siguientes: cada m_RecalibrationIntervalSeconds (configurable, default 30s)
    protected bool m_NeedsCounterRecalibration;
    protected int m_RecalibrationTickCounter;
    // Spread full recount: group ids of the pass and the next one to process.
    protected ref array<string> m_RecountPendingIDs;
    protected int m_RecountPendingCursor;
    // Perf of the current recount pass (sum of its steps).
    protected int m_RecalPerfTicks;
    protected int m_RecalPerfSteps;
    protected int m_RecalPerfMaxTicks;

    // Last base-lifetime refresh time (ms) per group. Allocated once, not per tick.
    protected ref map<string, int> m_BaseRefreshAt;
    protected int m_BaseRefreshCursor;

    // Vehicle protection under raised flags (config v6), its scan cursor and the
    // flag group ids of the current tick (map.GetKey is O(n) per call).
    protected ref LFPG_VehicleProtection m_VehicleProtection;
    protected int m_VehicleScanCursor;
    protected ref array<string> m_VehicleScanIDs;
    // Spread vehicle pass: flag group ids picked by the last tick, one per step.
    protected ref array<string> m_VehiclePendingIDs;
    protected int m_VehiclePendingCursor;
    // Perf of the current vehicle pass (sum of its steps).
    protected int m_VehPerfTicks;
    protected int m_VehPerfSteps;
    protected int m_VehPerfMaxTicks;
    // groupID -> the flag had its first vehicle scan this session. A flag gets it on
    // the first update after it registers, outside the batch (after boot: all).
    protected ref map<string, bool> m_VehicleFirstScanDone;
    // Group ids first-scanned in the current update; the batch skips them.
    protected ref array<string> m_VehicleFirstScanned;

    // ========================================================================
    // CONSTRUCTOR
    // ========================================================================
    void LFPG_GroupManager()
    {
        m_Groups = new map<string, ref LFPG_GroupData>;
        m_PlayerToGroup = new map<string, string>;
        m_GroupNames = new map<string, bool>;
        m_FlagPositions = new array<ref LFPG_FlagPositionCache>;
        m_GroupFlags = new map<string, LFPG_FlagBase>;
        m_RPCThrottle = new map<string, int>;
        m_OrphanBuffer = new array<string>;
        m_PlayerSearchBuffer = new array<Man>;
        m_SyncRecipientBuffer = new array<Man>;
        m_RecalObjectBuffer = new array<Object>;
        m_RecalCargoBuffer = new array<CargoBase>;
        m_PendingFlags = new array<LFPG_FlagBase>;
        m_ConfigPendingFlags = new array<LFPG_FlagBase>;
        m_OrphanStrikes = new map<string, int>;
        m_BatteryFlags = new array<LFPG_Flag_T3_Electric>;
        m_BatteryDueMs = new array<int>;
        m_IsShuttingDown = false;
        m_DissolveDisabled = false;
        m_DissolveDisabledLogged = false;
        m_AutoDissolveBlockedLogged = false;
        m_IsDirty = false;
        m_SaveScheduled = false;
        m_BootAuditDone = false;
        m_GroupsLoadFailed = false;
        m_LoggedRetiredRpc = false;
        m_NeedsCounterRecalibration = true;
        m_RecalibrationTickCounter = 0;
        m_BaseRefreshAt = new map<string, int>;
        m_BaseRefreshCursor = 0;
        m_VehicleProtection = new LFPG_VehicleProtection();
        m_VehicleScanCursor = 0;
        m_VehicleScanIDs = new array<string>;
        m_VehiclePendingIDs = new array<string>;
        m_VehiclePendingCursor = 0;
        m_VehPerfTicks = 0;
        m_VehPerfSteps = 0;
        m_VehPerfMaxTicks = 0;
        m_RecountPendingIDs = new array<string>;
        m_RecountPendingCursor = 0;
        m_RecalPerfTicks = 0;
        m_RecalPerfSteps = 0;
        m_RecalPerfMaxTicks = 0;
        m_VehicleFirstScanDone = new map<string, bool>;
        m_VehicleFirstScanned = new array<string>;
    }

    void ~LFPG_GroupManager()
    {
        if (m_ValidationTimer)
        {
            m_ValidationTimer.Stop();
            m_ValidationTimer = null;
        }
        if (m_SpreadTimer)
        {
            m_SpreadTimer.Stop();
            m_SpreadTimer = null;
        }
        if (m_VehicleLifetimeTimer)
        {
            m_VehicleLifetimeTimer.Stop();
            m_VehicleLifetimeTimer = null;
        }
        if (m_BatteryTickTimer)
        {
            m_BatteryTickTimer.Stop();
            m_BatteryTickTimer = null;
        }
        if (m_AdminQueueTimer)
        {
            m_AdminQueueTimer.Stop();
            m_AdminQueueTimer = null;
        }
        if (GetGame())
        {
            GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).Remove(this.RunQueuedBootAudit);
            GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).Remove(this.FlushRequestedSave);
        }
    }

    // ========================================================================
    // INIT - Llamado desde modded MissionServer.OnInit()
    // ========================================================================
    void Init()
    {
        // Cargar config
        m_Config = LFPG_TerritoryConfig.Load();
        LFPG_Log.Info(m_Config.DescribeVehicleProtection());

        // PERF (issue #24, PR1): snapshots used by hot paths. Config lists are
        // immutable after this point, so the classname memo stays valid.
        LFPG_KindMemo.Clear();
        m_TierDurCache = new array<int>;
        int cacheTier;
        for (cacheTier = 1; cacheTier <= 3; cacheTier = cacheTier + 1)
        {
            m_TierDurCache.Insert(m_Config.GetTierDuration(cacheTier));
        }

        // Rehacer con la config real lo calculado antes de cargarla (acciones
        // por tier y SetFullyRaised de T3).
        int cfgPendCount = m_ConfigPendingFlags.Count();
        int cpi;
        for (cpi = 0; cpi < cfgPendCount; cpi = cpi + 1)
        {
            LFPG_FlagBase cfgFlag = m_ConfigPendingFlags[cpi];
            if (cfgFlag)
                cfgFlag.OnServerConfigLoaded();
        }
        m_ConfigPendingFlags.Clear();
        string cfgPendMsg = "Init: flags re-initialized after config load: ";
        cfgPendMsg = cfgPendMsg + cfgPendCount.ToString();
        LFPG_Log.Info(cfgPendMsg);

        // The CE selects storage_N after OnInit, even on a restart. Read
        // groups and vehicle queues in RunBootAudit once the world is restored.
        if (m_Config.m_OverrideVehicleLifetime)
        {
            m_VehicleLifetimeTimer = new Timer(CALL_CATEGORY_GAMEPLAY);
            m_VehicleLifetimeTimer.Run(1.0, this, "OnVehicleLifetimeTick", null, true);
        }

        // One second, once. The validation tick repeats the audit only if this
        // call has not run yet. Not a repeating CallLater (the 4.5 h timer bug).
        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(this.RunQueuedBootAudit, 1000, false);

        // Timer periodico de validacion (FIX M-2: interval configurable)
        // Usa Timer class (NO CallLater) - inmune al bug de 4.5h
        float tickSec = 60.0;
        if (m_Config && m_Config.m_ValidationTickSeconds > 0)
            tickSec = m_Config.m_ValidationTickSeconds;
        m_ValidationTimer = new Timer(CALL_CATEGORY_GAMEPLAY);
        m_ValidationTimer.Run(tickSec, this, "OnValidationTick", null, true);

        // Spread steps: one vehicle flag or one recount group every 0.1 s.
        m_SpreadTimer = new Timer(CALL_CATEGORY_GAMEPLAY);
        m_SpreadTimer.Run(0.1, this, "OnSpreadStep", null, true);

        // PERF (issue #24, PR2): drenaje de baterias T3, 1 timer global en vez
        // de 1 por bandera. Usa Timer class, igual que validacion.
        m_BatteryTickTimer = new Timer(CALL_CATEGORY_GAMEPLAY);
        m_BatteryTickTimer.Run(LFPG_BATTERY_SCHED_SEC, this, "OnBatteryTick", null, true);

        // Event log: memory only until the poll timer below writes it.
        if (m_Config.m_EventsEnabled)
        {
            m_EventLog = new LFPG_EventLog(this);
            LFPG_Log.Info("Event log: enabled in " + LFPG_TerritoryConfig.GetEventsDir());
        }
        else
        {
            LFPG_Log.Info("Event log: disabled");
        }

        m_PerfLog = m_Config.m_PerfLogEnabled;
        m_PerfTicksPerMs = 0;
        if (m_PerfLog)
        {
            LFPG_Log.Info("Perf log: enabled (save, recalibration, vehicles, bases and tick timings)");
            m_PerfCalTick = TickCount(0);
            m_PerfCalTime = GetGame().GetTime();
            GetGame().GetCallQueue(CALL_CATEGORY_SYSTEM).CallLater(PerfCalibrate, 250, false);
        }

        if (m_Config.m_StorageCountsEnabled)
        {
            LFPG_Log.Info("Storage counts: enabled, " + LFPG_TerritoryConfig.GetStorageCountsPath());
        }
        else
        {
            LFPG_Log.Info("Storage counts: disabled");
        }

        // Admin command channel, event log and storage counts share one Timer, not the validation tick.
        if (m_Config.m_AdminQueueEnabled || m_Config.m_EventsEnabled || m_Config.m_StorageCountsEnabled)
        {
            m_AdminQueueTimer = new Timer(CALL_CATEGORY_GAMEPLAY);
            float adminPollSec = m_Config.m_AdminQueuePollSeconds;
            m_AdminQueueTimer.Run(adminPollSec, this, "OnAdminQueueTick", null, true);
        }
        if (m_Config.m_AdminQueueEnabled)
        {
            m_AdminQueue = new LFPG_AdminQueue(this);
            string adminMsg = "Admin queue: enabled, poll every ";
            adminMsg = adminMsg + m_Config.m_AdminQueuePollSeconds.ToString();
            adminMsg = adminMsg + " s in ";
            adminMsg = adminMsg + LFPG_TerritoryConfig.GetAdminDir();
            LFPG_Log.Info(adminMsg);
        }
        else
        {
            LFPG_Log.Info("Admin queue: disabled");
        }

        LFPG_Log.Info("GroupManager initialized. Waiting for the active save and restored flags.");
    }

    LFPG_TerritoryConfig GetConfig()
    {
        return m_Config;
    }

    // PERF (issue #24, PR1): cached tier duration for raise-progress math.
    int GetCachedTierDuration(int tier)
    {
        int idx = tier - 1;
        if (idx < 0)
            idx = 0;
        if (m_TierDurCache && idx < m_TierDurCache.Count())
            return m_TierDurCache[idx];
        if (m_Config)
            return m_Config.GetTierDuration(tier);
        return 172800;
    }

    // ========================================================================
    // PENDING FLAGS - banderas que cargaron antes que los grupos
    // ========================================================================
    // Llamado por LFPG_FlagBase cuando calcula estado sin config (boot).
    void QueueFlagConfigReinit(LFPG_FlagBase flag)
    {
        if (!flag)
            return;
        if (m_ConfigPendingFlags.Find(flag) >= 0)
            return;
        m_ConfigPendingFlags.Insert(flag);
    }

    void RegisterPendingFlag(LFPG_FlagBase flag)
    {
        if (!flag)
            return;

        // A restored owner ID proves this is not a fresh world. Never clear it
        // just because the storage directory was moved or lost.
        if (m_GroupsSourceMissing && flag.GetGroupID() != "")
        {
            if (!m_GroupsLoadFailed)
                LFPG_Log.Error("Groups missing in the active SimpleGroup save but owned flags exist. READ ONLY. Restore this save and restart.");
            m_GroupsLoadFailed = true;
            m_DissolveDisabled = true;
        }

        int count = m_PendingFlags.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            if (m_PendingFlags[i] == flag)
            {
                if (m_GroupsLoadFailed || m_DissolveDisabled)
                    flag.ApplyFailedLoadLifetime();
                return;
            }
        }

        m_PendingFlags.Insert(flag);
        string pendMsg = "Flag pending, group not loaded yet: ";
        pendMsg = pendMsg + flag.GetGroupID();
        LFPG_Log.Info(pendMsg);

        // Load failed: block the zone now. The audit is still a second away.
        // The long lifetime is preservation only. The flag stays pending.
        if (m_GroupsLoadFailed || m_DissolveDisabled)
        {
            flag.ApplyFailedLoadLifetime();
            float pendProgress = flag.ComputeCurrentRaiseProgress();
            UpdateFlagPositionCache(flag.GetGroupID(), flag.GetPosition(), pendProgress, flag.GetTier(), true);
        }
    }

    // Idempotente: se puede llamar tantas veces como haga falta.
    // Recorre hacia atras porque borra elementos del array.
    void ResolvePendingFlags()
    {
        int count = m_PendingFlags.Count();
        int i;
        for (i = count - 1; i >= 0; i = i - 1)
        {
            LFPG_FlagBase flag = m_PendingFlags[i];
            if (!flag)
            {
                m_PendingFlags.Remove(i);
                continue;
            }

            if (GroupExists(flag.GetGroupID()))
            {
                flag.RetryRegisterWithManager();
                m_PendingFlags.Remove(i);
            }
            // Si el grupo sigue sin existir se queda en la lista: puede llegar
            // mas tarde. No se declara abandonada aqui y no se toca su groupID.
        }
    }

    // Boot audit. Runs once, on the first validation tick, after ResolvePendingFlags.
    // Pending flags cover restoration both before and after Init.
    //
    // Two jobs:
    //  1. Re-bind flags that lost their group id on an earlier boot.
    //     m_FlagPosition is the anchor that survives that, and the flag is in the
    //     world (not in m_PendingFlags: it took the abandoned branch).
    //  2. If too many groups still have no flag, the loaded state is wrong:
    //     automatic dissolve is disabled before it deletes anything.
    //     An unreadable groups file arms the same net even when zero groups loaded.
    void AuditOrphansAtBoot()
    {
        int total = m_Groups.Count();
        if (total == 0)
        {
            if (m_GroupsLoadFailed)
            {
                m_DissolveDisabled = true;
                string emptyNet = "BOOT SAFETY NET: groups file could not be loaded (0 groups). Automatic dissolve DISABLED this session.";
                LFPG_Log.Error(emptyNet);
            }
            return;
        }

        int i;
        int j;

        for (i = 0; i < total; i = i + 1)
        {
            string bindID = m_Groups.GetKey(i);
            LFPG_FlagBase alreadyBound;
            if (m_GroupFlags.Find(bindID, alreadyBound))
                continue;

            LFPG_GroupData group = m_Groups.Get(bindID);
            if (!group)
                continue;

            vector anchorPos = group.m_FlagPosition;
            bool anchorUnset = anchorPos[0] == 0.0 && anchorPos[2] == 0.0;
            if (anchorUnset)
                continue;

            m_RecalObjectBuffer.Clear();
            m_RecalCargoBuffer.Clear();
            GetGame().GetObjectsAtPosition(anchorPos, 5.0, m_RecalObjectBuffer, m_RecalCargoBuffer);

            int objCount = m_RecalObjectBuffer.Count();
            for (j = 0; j < objCount; j = j + 1)
            {
                LFPG_FlagBase candidate = LFPG_FlagBase.Cast(m_RecalObjectBuffer[j]);
                if (!candidate)
                    continue;
                if (candidate.GetGroupID() != "" && GroupExists(candidate.GetGroupID()))
                    continue;

                candidate.SetGroupID(bindID);
                if (RegisterFlag(candidate, bindID))
                {
                    RemoveAbandonedFlagPosition(candidate.GetPosition());
                    string rebindMsg = "Boot audit: re-bound orphan flag to group ";
                    rebindMsg = rebindMsg + bindID;
                    LFPG_Log.Info(rebindMsg);
                }
                break;
            }
        }

        int orphans = 0;
        for (i = 0; i < total; i = i + 1)
        {
            string checkID = m_Groups.GetKey(i);
            LFPG_FlagBase chkFlag;
            if (!m_GroupFlags.Find(checkID, chkFlag))
                orphans = orphans + 1;
        }

        // Arm on proportional loss, or whenever EVERY group lost its flag.
        // The >= 2 floor alone leaves a single-group server with no net,
        // which is the exact shape of a full wipe on a small server.
        bool massiveLoss = orphans >= 2 && orphans * 10 >= total * 3;
        if (orphans > 0 && orphans == total)
            massiveLoss = true;
        if (massiveLoss)
        {
            m_DissolveDisabled = true;
            string netMsg = "BOOT SAFETY NET: ";
            netMsg = netMsg + orphans.ToString();
            netMsg = netMsg + " of ";
            netMsg = netMsg + total.ToString();
            netMsg = netMsg + " groups have no flag. Automatic dissolve DISABLED this session.";
            LFPG_Log.Error(netMsg);
        }
    }

    bool IsShuttingDown()
    {
        return m_IsShuttingDown;
    }

    // False until the one-shot boot audit has finished. Claim stays closed until then.
    bool IsBootAuditDone()
    {
        return m_BootAuditDone;
    }

    bool CanMutateGroups()
    {
        return m_BootAuditDone && !m_GroupsLoadFailed && !m_IsShuttingDown;
    }

    void SendGroupsUnavailable(PlayerBase player)
    {
        if (player && player.GetIdentity())
            SendErrorToPlayer(player.GetIdentity(), player, "#STR_LFPG_ERR_GROUPS_UNAVAILABLE");
    }

    // Resolve, re-bind, then abandon whatever is still pending. A failed load
    // keeps those flags pending for the session so lifetime and live progress
    // still see them. Runs from the gameplay queue about a second after Init,
    // or from the validation tick if that tick arrives first. Exactly once.
    void RunBootAudit()
    {
        if (m_BootAuditDone)
            return;
        if (m_IsShuttingDown)
            return;

        LoadWorldStorage();
        ResolvePendingFlags();
        AuditOrphansAtBoot();
        ResolvePendingFlags();

        int pendLeftCount = m_PendingFlags.Count();
        int abandonedDeclared = 0;
        int pi;
        for (pi = 0; pi < pendLeftCount; pi = pi + 1)
        {
            LFPG_FlagBase pFlag = m_PendingFlags[pi];
            if (!pFlag)
                continue;

            if (m_GroupsLoadFailed || m_DissolveDisabled)
            {
                string keptID = pFlag.GetGroupID();
                if (IsOwnedRegisteredFlag(pFlag))
                    continue;
                float keptProgress = pFlag.ComputeCurrentRaiseProgress();
                UpdateFlagPositionCache(keptID, pFlag.GetPosition(), keptProgress, pFlag.GetTier(), true);
                string keepMsg = "Boot audit: load failed, flag kept group id ";
                keepMsg = keepMsg + keptID;
                keepMsg = keepMsg + " at ";
                keepMsg = keepMsg + pFlag.GetPosition().ToString();
                LFPG_Log.Error(keepMsg);
                pFlag.ApplyFailedLoadLifetime();
            }
            else
            {
                pFlag.SetGroupID("");
                // R9-22 (#20): same as runtime abandonment. Without this a flag
                // restored at full raise looks raised while Raise is refused.
                pFlag.ResetRaiseProgress();
                RegisterAbandonedFlag(pFlag);
                abandonedDeclared = abandonedDeclared + 1;
            }
        }
        // Normal sessions drop the list after abandon. A failed load leaves the
        // flags here: clearing them would freeze progress and stop the top-up.
        if (!m_GroupsLoadFailed && !m_DissolveDisabled)
            m_PendingFlags.Clear();

        string pendLeft = "Boot audit: flags declared abandoned: ";
        pendLeft = pendLeft + abandonedDeclared.ToString();
        LFPG_Log.Info(pendLeft);
        m_BootAuditDone = true;

        // After the audit, so every restored flag is registered and groups can change.
        ConvertT3FlagsToConfig();
    }

    // The queued boot audit, about a second after Init. The vehicles restored
    // with the world are bound and protected right after it, not a validation
    // tick later: until their first update, nothing gives back a lifetime that
    // the engine resets. A tick that ran the audit first updates them itself.
    void RunQueuedBootAudit()
    {
        bool auditWasDone = m_BootAuditDone;
        RunBootAudit();
        if (!auditWasDone && m_BootAuditDone)
            UpdateVehicleProtection();
    }

    void SetShuttingDown()
    {
        m_IsShuttingDown = true;
    }

    // ========================================================================
    // ADMIN COMMAND CHANNEL (ADMIN-QUEUE.md v1)
    // Silent while shutting down and until the boot audit is done: no inbox,
    // outbox or status.json is touched, so the panel sees the channel as down.
    // ========================================================================
    void OnAdminQueueTick()
    {
        if (m_IsShuttingDown || !m_BootAuditDone)
            return;
        if (m_AdminQueue)
            m_AdminQueue.Poll();
        if (m_EventLog)
            m_EventLog.Flush();
        if (m_StorageCountsDirty && !IsRecountInProgress() && m_Config && m_Config.m_StorageCountsEnabled)
        {
            int sinceWrite = GetGame().GetTime() - m_StorageCountsWrittenAt;
            if (m_StorageCountsWrittenAt == 0 || sinceWrite >= LFPG_STORAGE_COUNTS_MIN_GAP_MS)
                WriteStorageCounts();
        }
    }

    // A placement the server refused (SPEC-V2 §3 build_blocked). Memory only;
    // nothing at all without the event log.
    void RecordBuildBlocked(string playerUID, string groupID, string kind, int reason)
    {
        if (!m_EventLog)
            return;
        m_EventLog.RecordBuildBlocked(playerUID, groupID, kind, reason);
    }

    // Group history events recorded by the actions (SPEC-V2 §3). Memory only.
    void RecordGroupCreated(string groupID, string playerUID, string how)
    {
        LFPG_GroupData group = m_Groups.Get(groupID);
        if (m_EventLog && group)
            m_EventLog.RecordGroupCreated(groupID, playerUID, how, group.m_Tier);
    }

    void RecordFlagUpgraded(string groupID, string playerUID, int fromTier, int toTier)
    {
        if (m_EventLog)
            m_EventLog.RecordFlagUpgraded(groupID, playerUID, fromTier, toTier);
    }

    // One step of the raise or lower action. Without a player, a T3 that raised
    // itself when the power came back; less than one percent is not worth a line.
    // A flag that is not a group's own (abandoned, pending) has no history.
    void RecordFlagMove(PlayerBase player, LFPG_FlagBase flag, float progressBefore)
    {
        if (!m_EventLog || !IsOwnedRegisteredFlag(flag))
            return;
        float progressNow = flag.ComputeCurrentRaiseProgress();
        if (progressNow == progressBefore)
            return;
        string actor = LFPG_EVENT_BY_SYSTEM;
        if (player)
        {
            PlayerIdentity identity = player.GetIdentity();
            if (!identity)
                return;
            actor = identity.GetPlainId();
        }
        else if (progressNow - progressBefore < 0.01)
        {
            return;
        }
        string groupID = flag.GetGroupID();
        int expiresAt = ComputeFlagExpiresAt(groupID, LFPG_EventLog.UnixNow());
        m_EventLog.RecordFlagMove(groupID, actor, progressBefore, progressNow, expiresAt);
    }

    // Last write of the event log, raises still going included, after the final
    // save of the shutdown, so a save_failed of that save still reaches the panel.
    void FlushEventsOnShutdown()
    {
        if (!m_EventLog)
            return;
        m_EventLog.CloseFlagMoves("");
        m_EventLog.Flush();
    }

    bool IsGroupsLoadFailed()
    {
        return m_GroupsLoadFailed;
    }

    // Shared tail of an admin order: the change is applied in memory. The admin
    // queue holds this ok and saves once for its whole poll (AdminSaveBatch);
    // only then is the ok written, or turned into failed if that save fails.
    protected string AdminSaveResult(string okDetail, out string detail)
    {
        MarkDirty();
        detail = okDetail;
        return "ok";
    }

    // The single groups save of an admin poll. True when groups.json is on disk.
    bool AdminSaveBatch()
    {
        return SaveGroupsIfDirty();
    }

    // Same path as a player leaving: leadership passes to the oldest member and
    // the last member out dissolves the group and abandons the flag.
    string AdminRemoveMember(string groupID, string playerUID, out string detail)
    {
        detail = "";
        if (m_GroupsLoadFailed)
        {
            detail = "groups did not load this session";
            return "read_only";
        }
        if (!CanMutateGroups())
        {
            detail = "groups cannot change right now";
            return "failed";
        }
        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
        {
            detail = "no group " + groupID;
            return "unknown_group";
        }
        if (!group.IsMember(playerUID))
        {
            detail = playerUID + " is not a member of " + groupID;
            return "not_member";
        }

        bool wasLeader = group.IsLeader(playerUID);
        bool wasLast = group.GetMemberCount() <= 1;
        bool hadFlag = GetGroupFlag(groupID) != null;
        m_EventActor = LFPG_EVENT_BY_ADMIN;
        bool removed = RemoveMember(groupID, playerUID);
        m_EventActor = "";
        if (!removed)
        {
            detail = "RemoveMember refused the change";
            return "failed";
        }

        string okDetail = "removed " + playerUID + " from " + groupID;
        if (wasLast && hadFlag)
            okDetail = okDetail + "; last member, group dissolved and flag abandoned";
        else if (wasLast)
            okDetail = okDetail + "; last member, group dissolved; no flag was registered";
        else if (wasLeader && m_Groups.Contains(groupID))
            okDetail = okDetail + "; new leader " + m_Groups.Get(groupID).m_LeaderUID;
        return AdminSaveResult(okDetail, detail);
    }

    // The group goes away and the flag stays in the world, abandoned, exactly as
    // when the last member leaves. m_DestroyDeployedOnDissolve applies.
    string AdminDissolveGroup(string groupID, out string detail)
    {
        detail = "";
        if (m_GroupsLoadFailed)
        {
            detail = "groups did not load this session";
            return "read_only";
        }
        if (!CanMutateGroups())
        {
            detail = "groups cannot change right now";
            return "failed";
        }
        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
        {
            detail = "no group " + groupID;
            return "unknown_group";
        }

        int members = group.GetMemberCount();
        bool hadFlag = GetGroupFlag(groupID) != null;
        DissolveGroupAbandonFlag(groupID, LFPG_DISSOLVE_ADMIN);
        if (m_Groups.Contains(groupID))
        {
            detail = "DissolveGroup left the group in place";
            return "failed";
        }

        string okDetail = "dissolved " + groupID + " (" + members.ToString() + " members)";
        if (hadFlag)
            okDetail = okDetail + "; flag abandoned";
        else
            okDetail = okDetail + "; no flag was registered";
        return AdminSaveResult(okDetail, detail);
    }

    // ========================================================================
    // PERIODIC VALIDATION (cada 60s)
    // NO recalcula raiseProgress (eso es lazy).
    // Solo valida integridad: grupos sin bandera -> disolver.
    // ========================================================================
    void OnValidationTick()
    {
        // Durante el apagado no se disuelve ni se persiste nada: un wipe de
        // entidades al cerrar disparia N EEDelete y vaciaria groups.json.
        if (m_IsShuttingDown)
            return;

        int perfTickStart = 0;
        int perfBasesStart = 0;
        if (m_PerfLog)
            perfTickStart = TickCount(0);

        // The queued audit normally runs first. This covers a tick that arrives sooner.
        RunBootAudit();

        // Por si alguna bandera se restauro tarde.
        ResolvePendingFlags();

        // FIX F: Recalibracion periodica de counters
        // Primer tick: siempre recalibrar (post-startup, todas las entidades ya cargaron)
        // Ticks siguientes: cada m_Config.m_RecalibrationIntervalSeconds
        // Usa GetTime (ms) para no depender del intervalo del tick caller
        if (m_NeedsCounterRecalibration)
        {
            // Every stored item has loaded by now; unclaimed entries are gone.
            LFPG_UnprotectedDrops.PruneUnclaimed();
            if (!IsRecountInProgress())
                BeginRecount();
            m_NeedsCounterRecalibration = false;
            m_RecalibrationTickCounter = GetGame().GetTime();
        }
        else
        {
            int now = GetGame().GetTime();
            int elapsed = now - m_RecalibrationTickCounter;
            int intervalMs = m_Config.m_RecalibrationIntervalSeconds * 1000;
            if (elapsed >= intervalMs)
            {
                if (!IsRecountInProgress())
                    BeginRecount();
                m_RecalibrationTickCounter = now;
            }
        }

        // FIX H4: Reutilizar buffer en vez de new array
        m_OrphanBuffer.Clear();
        int i;
        int groupCount = m_Groups.Count();

        // Iterar grupos buscando huerfanos (grupo sin bandera valida)
        for (i = 0; i < groupCount; i = i + 1)
        {
            string groupID = m_Groups.GetKey(i);
            bool isOrphan = false;

            if (!m_GroupFlags.Contains(groupID))
            {
                isOrphan = true;
            }
            else
            {
                LFPG_FlagBase flag = m_GroupFlags.Get(groupID);
                if (!flag)
                {
                    isOrphan = true;
                    // Limpiar la entrada nula del map
                    m_GroupFlags.Remove(groupID);
                }
            }

            if (isOrphan)
            {
                // map.Get() no garantiza 0 para una clave ausente (enscript.c:847
                // documenta NULL). Find (enscript.c:858) devuelve bool y es la via segura.
                int strikes = 0;
                if (m_OrphanStrikes.Find(groupID, strikes))
                {
                    strikes = strikes + 1;
                }
                else
                {
                    strikes = 1;
                }
                m_OrphanStrikes.Set(groupID, strikes);

                if (strikes >= 3)
                {
                    m_OrphanBuffer.Insert(groupID);
                }
            }
            else
            {
                // Aparecio su bandera: el contador se reinicia.
                if (m_OrphanStrikes.Contains(groupID))
                {
                    m_OrphanStrikes.Remove(groupID);
                }
            }
        }

        // Si queda alguna bandera pendiente, el mundo no ha terminado de cargar y
        // cualquier "huerfano" es un falso positivo: no se disuelve nada este tick.
        if (m_DissolveDisabled)
        {
            if (!m_DissolveDisabledLogged)
            {
                m_DissolveDisabledLogged = true;
                LFPG_Log.Error("Orphan dissolve skipped: boot safety net is active this session.");
            }
        }
        else
        {
            int orphanCount = m_OrphanBuffer.Count();
            for (i = 0; i < orphanCount; i = i + 1)
            {
                string orphanID = m_OrphanBuffer[i];
                string warnMsg = "Orphan group dissolved after 3 strikes: ";
                warnMsg = warnMsg + orphanID;
                LFPG_Log.Error(warnMsg);
                DissolveGroup(orphanID, LFPG_DISSOLVE_ORPHAN);
                m_OrphanStrikes.Remove(orphanID);
            }
        }

        // Limpiar entradas huerfanas en m_FlagPositions
        // (posiciones de territorios cuyo grupo ya no existe)
        // FIX BUG2: Preservar entradas ABANDONED (banderas abandonadas que siguen en el mundo)
        int posCount = m_FlagPositions.Count();
        int j = 0;
        while (j < posCount)
        {
            LFPG_FlagPositionCache posCache = m_FlagPositions[j];
            // An unreadable groups file leaves flags under their own group id so the
            // zone still blocks. Those ids are absent from m_Groups; do not drop them.
            bool removeEntry = false;
            if (!posCache)
            {
                removeEntry = true;
            }
            else if (!m_GroupsLoadFailed && !m_DissolveDisabled)
            {
                if (!m_Groups.Contains(posCache.m_GroupID) && posCache.m_GroupID != LFPG_ABANDONED_GROUP)
                    removeEntry = true;
            }
            if (removeEntry)
            {
                string posWarn = "Stale position cache entry removed for group: ";
                if (posCache)
                {
                    posWarn = posWarn + posCache.m_GroupID;
                }
                else
                {
                    posWarn = posWarn + "(null)";
                }
                LFPG_Log.Debug(posWarn);
                m_FlagPositions.Remove(j);
                posCount = posCount - 1;
            }
            else
            {
                j = j + 1;
            }
        }

        // m_FlagExpiresAt is stamped on every save; with the event log on, a
        // drift of an hour or more forces one so the panel sees fresh values.
        if (!m_IsDirty && m_EventLog && FlagExpiryDrifted())
            MarkDirty();

        // FIX M2: Flush saves diferidos de counters
        if (m_IsDirty)
        {
            SaveGroups();
        }

        // VISUAL SYNC: Actualizar SyncVar de progress en todas las banderas
        // para que los clientes vean el decay gradual (cada 60s)
        int flagCount = m_GroupFlags.Count();
        int fi = 0;
        for (fi = 0; fi < flagCount; fi = fi + 1)
        {
            LFPG_FlagBase syncFlag = m_GroupFlags.GetElement(fi);
            if (syncFlag)
            {
                syncFlag.RefreshVisualProgress();
            }
        }

        MaintainRegisteredFlagLifetimes();
        if (m_PerfLog)
            perfBasesStart = TickCount(0);
        RefreshRaisedBases();
        if (m_PerfLog)
            PerfLine("bases", TickCount(perfBasesStart), "flags=" + m_GroupFlags.Count().ToString());
        UpdateVehicleProtection();
        if (m_PerfLog)
        {
            string perfTickExtra = "groups=" + m_Groups.Count().ToString();
            perfTickExtra = perfTickExtra + " flags=" + m_GroupFlags.Count().ToString();
            PerfLine("tick", TickCount(perfTickStart), perfTickExtra);
        }
    }

    // Vehicle protection (config v7). Each registered flag gets its first scan of
    // the session on the first update after it registers, outside the batch, so
    // its queued vehicles are bound and topped up at once (after boot: every flag),
    // and that first scan runs the group's single boot cleanup. Then up to
    // LFPG_VehicleProtection.SCAN_BATCH flags are picked into a pending list and
    // scanned one per spread step (0.1 s), raised or not; FinishVehiclePass then
    // protects the vehicles that fit in the slot budget of every raised flag.
    // Off when the groups could not be loaded (R12). While the boot safety net is
    // armed the world may be the wrong one: protection, icons and real exits go on,
    // but missing vehicles are not counted, queues of missing groups are kept and
    // vehicles.json is not written.
    protected void UpdateVehicleProtection()
    {
        if (!m_Config || !m_Config.m_OverrideVehicleLifetime)
            return;
        if (!m_VehicleProtection || !m_VehicleProtection.IsLoaded())
            return;
        if (m_GroupsLoadFailed)
        {
            m_VehicleProtection.UnprotectAll();
            return;
        }
        if (!m_BootAuditDone)
            return;

        int perfStart = 0;
        if (m_PerfLog)
            perfStart = TickCount(0);

        bool passInProgress = (m_VehiclePendingCursor < m_VehiclePendingIDs.Count());
        if (!passInProgress)
        {
            m_VehPerfTicks = 0;
            m_VehPerfSteps = 0;
            m_VehPerfMaxTicks = 0;
        }

        // Misses need a world that can be trusted, and are never counted in a
        // flag's first scan (its vehicles may not be bound yet).
        bool worldTrusted = !m_DissolveDisabled;

        m_VehicleScanIDs.Clear();
        foreach (string flagGroupID, LFPG_FlagBase flagEntry : m_GroupFlags)
        {
            m_VehicleScanIDs.Insert(flagGroupID);
        }
        int scanFlagCount = m_VehicleScanIDs.Count();

        m_VehicleFirstScanned.Clear();
        int fsi;
        for (fsi = 0; fsi < scanFlagCount; fsi = fsi + 1)
        {
            string firstID = m_VehicleScanIDs[fsi];
            if (m_VehicleFirstScanDone.Contains(firstID))
                continue;
            LFPG_FlagBase firstFlag = m_GroupFlags.Get(firstID);
            if (!firstFlag || !IsOwnedRegisteredFlag(firstFlag))
                continue;
            m_VehicleProtection.ScanFlag(firstFlag, firstID, this, m_Config, false);
            // Same first scan: the one boot cleanup of this group (C1). It is a
            // no-op unless the config allows it, the flag is raised and the queue
            // came from a clean vehicles.json read.
            m_VehicleProtection.DeleteExcessOnBoot(firstID, firstFlag, m_Config, worldTrusted);
            m_VehicleFirstScanDone.Set(firstID, true);
            m_VehicleFirstScanned.Insert(firstID);
        }
        // The boot cleanup only belongs to the flags registered at boot: from here on a
        // new first scan (flag upgrade, late resolve) deletes nothing (C4).
        m_VehicleProtection.CloseBootCleanup();
        if (m_VehicleFirstScanned.Count() > 0)
        {
            string firstMsg = "Vehicle protection first scans: flags=";
            firstMsg = firstMsg + m_VehicleFirstScanned.Count().ToString();
            LFPG_Log.Info(firstMsg);
        }

        // A pass already under way is never restarted: new flags got their first
        // scan above, the spread steps finish the pending list.
        if (passInProgress)
        {
            AccountVehiclePerf(perfStart);
            return;
        }

        m_VehiclePendingIDs.Clear();
        m_VehiclePendingCursor = 0;
        if (scanFlagCount > 0)
        {
            if (m_VehicleScanCursor >= scanFlagCount)
                m_VehicleScanCursor = 0;
            int flagsSeen = 0;
            while (flagsSeen < scanFlagCount && m_VehiclePendingIDs.Count() < LFPG_VehicleProtection.SCAN_BATCH)
            {
                string scanID = m_VehicleScanIDs[m_VehicleScanCursor];
                m_VehicleScanCursor = m_VehicleScanCursor + 1;
                if (m_VehicleScanCursor >= scanFlagCount)
                    m_VehicleScanCursor = 0;
                flagsSeen = flagsSeen + 1;

                if (m_VehicleFirstScanned.Find(scanID) >= 0)
                    continue;
                LFPG_FlagBase scanFlag = m_GroupFlags.Get(scanID);
                if (!scanFlag)
                    continue;
                if (!IsOwnedRegisteredFlag(scanFlag))
                    continue;
                m_VehiclePendingIDs.Insert(scanID);
            }
        }

        if (m_VehiclePendingIDs.Count() == 0)
        {
            FinishVehiclePass();
            EndVehiclePerf(perfStart);
            return;
        }
        AccountVehiclePerf(perfStart);
    }

    // One spread step of the vehicle pass: scan one pending flag. Flags that no
    // longer exist or are not owned are skipped without using the step. The gates
    // are repeated here; if one stops holding, the pass is dropped and the next
    // validation tick decides.
    protected void StepVehicleScan()
    {
        if (!m_Config || !m_Config.m_OverrideVehicleLifetime)
        {
            ClearVehiclePass();
            return;
        }
        if (!m_VehicleProtection || !m_VehicleProtection.IsLoaded())
        {
            ClearVehiclePass();
            return;
        }
        if (m_GroupsLoadFailed)
        {
            ClearVehiclePass();
            return;
        }
        if (!m_BootAuditDone)
        {
            ClearVehiclePass();
            return;
        }

        int perfStart = 0;
        if (m_PerfLog)
            perfStart = TickCount(0);

        while (m_VehiclePendingCursor < m_VehiclePendingIDs.Count())
        {
            string scanID = m_VehiclePendingIDs[m_VehiclePendingCursor];
            m_VehiclePendingCursor = m_VehiclePendingCursor + 1;
            LFPG_FlagBase scanFlag = m_GroupFlags.Get(scanID);
            if (!scanFlag)
                continue;
            if (!IsOwnedRegisteredFlag(scanFlag))
                continue;
            bool worldTrusted = !m_DissolveDisabled;
            m_VehicleProtection.ScanFlag(scanFlag, scanID, this, m_Config, worldTrusted);
            break;
        }

        if (m_VehiclePendingCursor >= m_VehiclePendingIDs.Count())
        {
            m_VehiclePendingIDs.Clear();
            m_VehiclePendingCursor = 0;
            FinishVehiclePass();
            EndVehiclePerf(perfStart);
            return;
        }
        AccountVehiclePerf(perfStart);
    }

    // Tail of a vehicle pass: prune and protect with the current world trust.
    protected void FinishVehiclePass()
    {
        bool worldTrusted = !m_DissolveDisabled;
        if (worldTrusted)
            m_VehicleProtection.PruneMissingGroups(this);
        m_VehicleProtection.ApplyProtection(this, m_Config);
        if (worldTrusted)
            m_VehicleProtection.SaveIfDirty();
    }

    protected void ClearVehiclePass()
    {
        m_VehiclePendingIDs.Clear();
        m_VehiclePendingCursor = 0;
    }

    protected void AccountVehiclePerf(int perfStart)
    {
        if (!m_PerfLog)
            return;
        int ticks = TickCount(perfStart);
        m_VehPerfTicks = m_VehPerfTicks + ticks;
        m_VehPerfSteps = m_VehPerfSteps + 1;
        if (ticks > m_VehPerfMaxTicks)
            m_VehPerfMaxTicks = ticks;
    }

    protected void EndVehiclePerf(int perfStart)
    {
        if (!m_PerfLog)
            return;
        AccountVehiclePerf(perfStart);
        string perfVeh = "flags=" + m_GroupFlags.Count().ToString();
        perfVeh = perfVeh + " steps=" + m_VehPerfSteps.ToString();
        perfVeh = perfVeh + " max_ticks=" + m_VehPerfMaxTicks.ToString();
        PerfLine("vehicles", m_VehPerfTicks, perfVeh);
        m_VehPerfTicks = 0;
        m_VehPerfSteps = 0;
        m_VehPerfMaxTicks = 0;
    }

    // 0.1 s spread timer: one vehicle flag or one recount group per step,
    // vehicles first.
    void OnSpreadStep()
    {
        if (m_IsShuttingDown)
            return;
        if (m_VehiclePendingCursor < m_VehiclePendingIDs.Count())
        {
            StepVehicleScan();
            return;
        }
        if (m_RecountPendingCursor < m_RecountPendingIDs.Count())
            StepRecount();
    }

    // Every second: gives protected vehicles back the lifetime that the engine
    // reset when an item entered them. Same gates as UpdateVehicleProtection; it
    // also runs while the boot safety net is armed, like the protection itself.
    void OnVehicleLifetimeTick()
    {
        if (!m_Config || !m_Config.m_OverrideVehicleLifetime)
            return;
        if (!m_VehicleProtection || !m_VehicleProtection.IsLoaded())
            return;
        if (m_GroupsLoadFailed || !m_BootAuditDone)
            return;
        m_VehicleProtection.KeepProtectedLifetimes(m_Config);
    }

    // Shutdown save of the vehicle queues, behind the same gates as the tick.
    bool SaveVehicleQueuesIfDirty()
    {
        if (!m_VehicleProtection)
            return true;
        if (!m_Config || !m_Config.m_OverrideVehicleLifetime)
            return true;
        if (m_GroupsLoadFailed || m_DissolveDisabled || !m_BootAuditDone)
            return false;
        return m_VehicleProtection.SaveIfDirty();
    }

    // ========================================================================
    // T3 BATTERY DRAIN REGISTRY
    // ========================================================================
    // Llamado por LFPG_Flag_T3_Electric donde antes arrancaba su Timer (insercion con
    // carga, AfterStoreLoad). Re-registrar reinicia el periodo, igual que Timer.Run.
    void RegisterBatteryDrain(LFPG_Flag_T3_Electric flag)
    {
        if (!flag)
            return;

        int dueMs = GetGame().GetTime() + LFPG_BATTERY_DRAIN_PERIOD_MS;
        int idx = m_BatteryFlags.Find(flag);
        if (idx >= 0)
        {
            m_BatteryDueMs[idx] = dueMs;
            return;
        }
        m_BatteryFlags.Insert(flag);
        m_BatteryDueMs.Insert(dueMs);
    }

    // Llamado por LFPG_Flag_T3_Electric donde antes paraba su Timer (desconexion, borrado).
    void UnregisterBatteryDrain(LFPG_Flag_T3_Electric flag)
    {
        if (!flag)
            return;
        int idx = m_BatteryFlags.Find(flag);
        if (idx < 0)
            return;
        m_BatteryFlags.Remove(idx);
        m_BatteryDueMs.Remove(idx);
    }

    // PERF (issue #24, PR2): tick global de drenaje T3, cada 1 s.
    // Solo drena las baterias cuyo vencimiento llego (cada 10 s por bateria),
    // con el m_BatteryDrainPerSecond leido UNA vez por tick (antes era una
    // lectura de config por bandera y por tick, mas un Timer por entidad).
    // Recorre hacia atras: Remove mueve el ultimo elemento al hueco y ese ya
    // se proceso.
    void OnBatteryTick()
    {
        if (m_IsShuttingDown)
            return;
        if (!m_Config)
            return;

        float drainPerSec = m_Config.m_BatteryDrainPerSecond;
        int nowMs = GetGame().GetTime();

        int bi;
        for (bi = m_BatteryFlags.Count() - 1; bi >= 0; bi = bi - 1)
        {
            LFPG_Flag_T3_Electric t3 = m_BatteryFlags[bi];
            if (!t3)
            {
                m_BatteryFlags.Remove(bi);
                m_BatteryDueMs.Remove(bi);
                continue;
            }

            int dueMs = m_BatteryDueMs[bi];
            if (nowMs - dueMs < 0)
                continue;

            // Periodo fijo como el Timer repetitivo; tras un hitch largo no se
            // encadenan drenajes atrasados.
            dueMs = dueMs + LFPG_BATTERY_DRAIN_PERIOD_MS;
            if (dueMs - nowMs <= 0)
                dueMs = nowMs + LFPG_BATTERY_DRAIN_PERIOD_MS;
            m_BatteryDueMs[bi] = dueMs;

            if (!t3.BatteryTick(drainPerSec))
            {
                m_BatteryFlags.Remove(bi);
                m_BatteryDueMs.Remove(bi);
            }
        }
    }

    // Top up every flag that still belongs to a group. Abandoned flags are not in the map.
    protected void MaintainRegisteredFlagLifetimes()
    {
        int lifeCount = m_GroupFlags.Count();
        int lifeIdx;
        for (lifeIdx = 0; lifeIdx < lifeCount; lifeIdx = lifeIdx + 1)
        {
            LFPG_FlagBase lifeFlag = m_GroupFlags.GetElement(lifeIdx);
            if (!lifeFlag)
                continue;
            if (lifeFlag.GetGroupID() == "")
                continue;
            lifeFlag.ApplyGroupLifetime();
        }

        // Failed load only. Pending flags are not registered and do not refresh a base.
        if (!m_GroupsLoadFailed && !m_DissolveDisabled)
            return;

        int preserveCount = m_PendingFlags.Count();
        int preserveIdx;
        for (preserveIdx = 0; preserveIdx < preserveCount; preserveIdx = preserveIdx + 1)
        {
            LFPG_FlagBase preserveFlag = m_PendingFlags[preserveIdx];
            if (!preserveFlag)
                continue;
            if (preserveFlag.GetGroupID() == "")
                continue;
            preserveFlag.RefreshVisualProgress();
            preserveFlag.ApplyFailedLoadLifetime();
        }
    }

    // At most LFPG_BASE_REFRESH_BATCH radius scans per tick, and each group at most
    // once per m_RecalibrationIntervalSeconds. Lowered flags (progress <= 0) are skipped.
    protected void RefreshRaisedBases()
    {
        if (!m_Config)
            return;
        if (m_Config.m_MinRefreshLifetime < 0)
            return;

        int refreshCount = m_GroupFlags.Count();
        if (refreshCount == 0)
            return;

        int nowMs = GetGame().GetTime();
        int intervalMs = m_Config.m_RecalibrationIntervalSeconds * 1000;
        int scanned = 0;
        int seen = 0;

        if (m_BaseRefreshCursor >= refreshCount)
            m_BaseRefreshCursor = 0;

        while (seen < refreshCount && scanned < LFPG_BASE_REFRESH_BATCH)
        {
            string refreshID = m_GroupFlags.GetKey(m_BaseRefreshCursor);
            m_BaseRefreshCursor = m_BaseRefreshCursor + 1;
            if (m_BaseRefreshCursor >= refreshCount)
                m_BaseRefreshCursor = 0;
            seen = seen + 1;

            LFPG_FlagBase refreshFlag = m_GroupFlags.Get(refreshID);
            if (!refreshFlag)
                continue;
            if (!IsOwnedRegisteredFlag(refreshFlag))
                continue;

            float refreshProgress = refreshFlag.ComputeCurrentRaiseProgress();
            if (refreshProgress <= 0.0)
                continue;

            int lastRefresh = 0;
            bool hasStamp = m_BaseRefreshAt.Find(refreshID, lastRefresh);
            if (hasStamp)
            {
                int sinceRefresh = nowMs - lastRefresh;
                if (sinceRefresh >= 0 && sinceRefresh < intervalMs)
                    continue;
            }

            RefreshBaseAroundFlag(refreshFlag);
            m_BaseRefreshAt.Set(refreshID, nowMs);
            scanned = scanned + 1;
        }
    }

    // Same radius query the furniture recount uses. Resets remaining lifetime to max
    // for objects at or above m_MinRefreshLifetime. Players, creatures, the flag and
    // types in m_FurnitureExcludedTypes (vehicles aside) are skipped.
    // With vehicle protection on, vehicles and everything they carry are skipped too:
    // only the protected slots keep a vehicle alive.
    void RefreshBaseAroundFlag(LFPG_FlagBase flag)
    {
        if (!flag || !m_Config)
            return;
        if (m_Config.m_MinRefreshLifetime < 0)
            return;
        if (!IsOwnedRegisteredFlag(flag))
            return;

        bool skipVehicles = m_Config.m_OverrideVehicleLifetime;
        vector refreshPos = flag.GetPosition();
        float refreshRadius = m_Config.m_BuildRadiusMeters;

        m_RecalObjectBuffer.Clear();
        m_RecalCargoBuffer.Clear();
        GetGame().GetObjectsAtPosition(refreshPos, refreshRadius, m_RecalObjectBuffer, m_RecalCargoBuffer);

        float lifeThreshold = m_Config.m_MinRefreshLifetime;
        int refreshObjCount = m_RecalObjectBuffer.Count();
        int refreshObj;
        for (refreshObj = 0; refreshObj < refreshObjCount; refreshObj = refreshObj + 1)
        {
            Object refreshObjRef = m_RecalObjectBuffer[refreshObj];
            if (!refreshObjRef)
                continue;
            if (refreshObjRef == flag)
                continue;

            EntityAI refreshEnt = EntityAI.Cast(refreshObjRef);
            if (!refreshEnt)
                continue;
            if (refreshEnt.IsMan())
                continue;
            if (refreshEnt.IsPlayer())
                continue;
            if (refreshEnt.IsAnimal())
                continue;
            if (refreshEnt.IsZombie())
                continue;
            if (refreshEnt.IsDayZCreature())
                continue;
            if (skipVehicles)
            {
                Transport refreshVehicle = Transport.Cast(refreshEnt.GetHierarchyRoot());
                if (refreshVehicle)
                    continue;
            }
            // #20 design note: types excluded from the furniture limit (explosives,
            // traps, traders, other mods' flags) are not part of the base and keep
            // their own lifetime. Vehicles stay under the rule above.
            if (!Transport.Cast(refreshEnt) && m_Config.IsTypeExcludedFromFurniture(refreshEnt))
                continue;

            float lifeMax = refreshEnt.GetLifetimeMax();
            if (lifeMax < lifeThreshold)
                continue;

            refreshEnt.SetLifetime(lifeMax);
        }
    }

    // Called from LFPG_FlagBase.SetFullyRaised when a raise finishes.
    // Abandoned flags (T3 power latch included) are not registered and do not refresh.
    void NotifyFlagRaised(LFPG_FlagBase flag)
    {
        if (!flag || !m_Config)
            return;
        if (m_Config.m_MinRefreshLifetime < 0)
            return;
        if (!IsOwnedRegisteredFlag(flag))
            return;

        RefreshBaseAroundFlag(flag);

        string raisedID = flag.GetGroupID();
        if (raisedID != "")
        {
            m_BaseRefreshAt.Set(raisedID, GetGame().GetTime());
        }
    }

    // Duplicate or leftover flag: drop pending registration and an abandoned
    // position row at this spot. Does not touch the group's registered cache.
    void ReleaseUnregisteredFlag(LFPG_FlagBase flag)
    {
        if (!flag)
            return;

        int pendIdx;
        int pendCount = m_PendingFlags.Count();
        for (pendIdx = 0; pendIdx < pendCount; pendIdx = pendIdx + 1)
        {
            if (m_PendingFlags[pendIdx] == flag)
            {
                m_PendingFlags.Remove(pendIdx);
                break;
            }
        }

        RemoveAbandonedFlagPosition(flag.GetPosition());

        // Pending flags are cached under their persisted ID, not ABANDONED.
        // Never remove a registered flag's row when deleting a duplicate.
        string pendingID = flag.GetGroupID();
        if (pendingID != "" && !GetGroupFlag(pendingID))
        {
            RemoveFlagPositionCache(pendingID);
            // Another pending flag can share this ID. Keep its protection.
            for (pendIdx = 0; pendIdx < m_PendingFlags.Count(); pendIdx = pendIdx + 1)
            {
                LFPG_FlagBase remainingPending = m_PendingFlags[pendIdx];
                if (remainingPending && remainingPending.GetGroupID() == pendingID)
                    UpdateFlagPositionCache(pendingID, remainingPending.GetPosition(), remainingPending.ComputeCurrentRaiseProgress(), remainingPending.GetTier(), true);
            }
        }
    }

    // True only when this entity is the flag registered for a group that still exists.
    bool IsOwnedRegisteredFlag(LFPG_FlagBase flag)
    {
        if (!flag)
            return false;

        string ownedID = flag.GetGroupID();
        if (ownedID == "")
            return false;
        if (!m_Groups.Contains(ownedID))
            return false;

        LFPG_FlagBase ownedFlag = GetGroupFlag(ownedID);
        if (!ownedFlag)
            return false;
        if (ownedFlag != flag)
            return false;

        return true;
    }

    // ========================================================================
    // FLAG REGISTRATION - Llamado desde flag.AfterStoreLoad() y al crear grupo
    // ========================================================================
    bool RegisterFlag(LFPG_FlagBase flag, string groupID)
    {
        if (!flag || groupID == "")
            return false;

        // FIX I-21: Si ya hay una flag registrada para este grupo y sigue viva,
        // rechazar el segundo register para evitar escenario con dos flags del mismo grupo
        // (admin-spawn bug). La flag "canonica" es la primera registrada.
        if (m_GroupFlags.Contains(groupID))
        {
            LFPG_FlagBase existing = m_GroupFlags.Get(groupID);
            if (existing && existing != flag)
            {
                string dupMsg = "Duplicate flag register for group ";
                dupMsg = dupMsg + groupID;
                dupMsg = dupMsg + ", rejecting second flag at ";
                dupMsg = dupMsg + flag.GetPosition().ToString();
                LFPG_Log.Error(dupMsg);
                return false;
            }
        }

        m_GroupFlags.Set(groupID, flag);
        UpdateFlagPositionCache(groupID, flag.GetPosition(), flag.ComputeCurrentRaiseProgress(), flag.GetTier());
        flag.ApplyGroupLifetime();

        // FIX C4: Restaurar MemberCount desde datos del grupo (tras restart)
        // + Sincronizar posicion persistida para fallback en LIGHTWEIGHT_SYNC
        if (m_Groups.Contains(groupID))
        {
            LFPG_GroupData group = m_Groups.Get(groupID);
            if (group)
            {
                flag.SetMemberCount(group.GetMemberCount());
                group.m_FlagPosition = flag.GetPosition();
                // World tier wins. An upgrade saved to JSON and then lost in a crash
                // before the CE write would otherwise keep the new tier with the old flag.
                if (group.m_Tier != flag.GetTier())
                {
                    int previousTier = group.m_Tier;
                    group.m_Tier = flag.GetTier();
                    MarkDirty();
                    string tierMsg = "RegisterFlag: group ";
                    tierMsg = tierMsg + groupID;
                    tierMsg = tierMsg + " tier ";
                    tierMsg = tierMsg + previousTier.ToString();
                    tierMsg = tierMsg + " corrected to flag tier ";
                    tierMsg = tierMsg + group.m_Tier.ToString();
                    LFPG_Log.Info(tierMsg);
                }
            }
        }

        return true;
    }

    void UnregisterFlag(string groupID)
    {
        if (m_GroupFlags.Contains(groupID))
        {
            m_GroupFlags.Remove(groupID);
        }
        RemoveFlagPositionCache(groupID);
        if (m_BaseRefreshAt.Contains(groupID))
        {
            m_BaseRefreshAt.Remove(groupID);
        }
        // The next flag registered for this group (an upgrade) gets its own first
        // vehicle scan. The vehicle queue itself stays with the group.
        m_VehicleFirstScanDone.Remove(groupID);
    }

    // ========================================================================
    // FLAG POSITION CACHE - Para territory overlap checks
    // Array lineal: con 50 flags, 50 comparaciones es despreciable
    // Mucho mas barato que GetObjectsAtPosition(500m)
    // ========================================================================
    // R9-11 (#20): rows are per flag. Flags do not move, so a flag is its group id
    // plus its exact position. Abandoned flags and pending flags (several can share
    // a persisted id) get one row each; a registered flag updates its group's row.
    static const float LFPG_SAME_FLAG_DIST_SQ = 0.01;

    protected bool IsSameFlagPosition(vector a, vector b)
    {
        float dx = a[0] - b[0];
        float dz = a[2] - b[2];
        return (dx * dx) + (dz * dz) < LFPG_SAME_FLAG_DIST_SQ;
    }

    protected void UpdateFlagPositionCache(string groupID, vector pos, float progress, int tier, bool perFlag = false)
    {
        int i;
        int count = m_FlagPositions.Count();

        // Abandoned flags share no group id: match only the same flag, so two
        // abandoned flags under 2 m apart keep a row each.
        if (groupID == LFPG_ABANDONED_GROUP)
        {
            for (i = 0; i < count; i = i + 1)
            {
                LFPG_FlagPositionCache abandonedCache = m_FlagPositions[i];
                if (!abandonedCache)
                    continue;
                if (abandonedCache.m_GroupID != LFPG_ABANDONED_GROUP)
                    continue;

                if (IsSameFlagPosition(pos, abandonedCache.m_Position))
                {
                    abandonedCache.Set(pos, groupID, progress, tier);
                    return;
                }
            }

            LFPG_FlagPositionCache abandonedNew = new LFPG_FlagPositionCache();
            abandonedNew.Set(pos, groupID, progress, tier);
            m_FlagPositions.Insert(abandonedNew);
            return;
        }

        // Same flag first: its own group row, or its abandoned row when a player
        // claims it (FIX BUG2).
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_FlagPositionCache cache = m_FlagPositions[i];
            if (!cache)
                continue;
            if (cache.m_GroupID != groupID && cache.m_GroupID != LFPG_ABANDONED_GROUP)
                continue;
            if (IsSameFlagPosition(pos, cache.m_Position))
            {
                cache.Set(pos, groupID, progress, tier);
                return;
            }
        }

        // A registered flag owns its group's single row, wherever the old flag was.
        // A pending flag keeps its own row next to others with the same id.
        if (!perFlag)
        {
            for (i = 0; i < count; i = i + 1)
            {
                LFPG_FlagPositionCache groupCache = m_FlagPositions[i];
                if (groupCache && groupCache.m_GroupID == groupID)
                {
                    groupCache.Set(pos, groupID, progress, tier);
                    return;
                }
            }
        }

        // No existe - anadir nuevo
        LFPG_FlagPositionCache newCache = new LFPG_FlagPositionCache();
        newCache.Set(pos, groupID, progress, tier);
        m_FlagPositions.Insert(newCache);
    }

    // Removes every row of the group: with per-flag rows, pending flags that share
    // a persisted id can own several.
    protected void RemoveFlagPositionCache(string groupID)
    {
        int i;
        for (i = m_FlagPositions.Count() - 1; i >= 0; i = i - 1)
        {
            LFPG_FlagPositionCache cache = m_FlagPositions[i];
            if (cache && cache.m_GroupID == groupID)
                m_FlagPositions.Remove(i);
        }
    }

    // ========================================================================
    // FIX BUG2: Limpiar posicion de bandera abandonada cuando despawna
    // Llamado desde LFPG_FlagBase.EEDelete cuando m_GroupID == ""
    // ========================================================================
    void RemoveAbandonedFlagPosition(vector pos)
    {
        int i;
        int count = m_FlagPositions.Count();
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_FlagPositionCache cache = m_FlagPositions[i];
            if (cache && cache.m_GroupID == LFPG_ABANDONED_GROUP)
            {
                // R9-11: only this flag's row, not a neighbour's under 2 m.
                if (IsSameFlagPosition(pos, cache.m_Position))
                {
                    m_FlagPositions.Remove(i);
                    string logMsg = "Abandoned flag position cleaned at ";
                    logMsg = logMsg + pos.ToString();
                    LFPG_Log.Debug(logMsg);
                    return;
                }
            }
        }
    }

    // ========================================================================
    // FIX BUG2: Registrar bandera abandonada en cache (tras restart)
    // Llamado desde LFPG_FlagBase.AfterStoreLoad cuando m_GroupID == ""
    // ========================================================================
    void RegisterAbandonedFlag(LFPG_FlagBase flag)
    {
        if (!flag)
            return;

        UpdateFlagPositionCache(LFPG_ABANDONED_GROUP, flag.GetPosition(), 0.0, flag.GetTier());

        string logMsg = "Abandoned flag re-registered after restart at ";
        logMsg = logMsg + flag.GetPosition().ToString();
        LFPG_Log.Debug(logMsg);
    }

    // ========================================================================
    // HOT PATH: IsInBuildZone - O(1) - Llamado cada frame por hologram
    // ========================================================================
    bool IsInBuildZone(string playerUID, vector buildPos)
    {
        if (!m_Config)
            return false;
        float radiusSq = m_Config.m_BuildRadiusSq;

        // 1. Lookup grupo del jugador - O(1)
        if (!m_PlayerToGroup.Contains(playerUID))
            return false;

        string groupID = m_PlayerToGroup.Get(playerUID);
        if (groupID == "")
            return false;

        // 2. Obtener datos del grupo - O(1)
        if (!m_Groups.Contains(groupID))
            return false;

        // 3. Obtener posicion de la bandera desde cache - O(f) peor caso
        //    pero tipicamente el jugador tiene UNA bandera, asi que es O(1) amortizado
        LFPG_FlagBase flag = null;
        if (m_GroupFlags.Contains(groupID))
        {
            flag = m_GroupFlags.Get(groupID);
        }

        if (!flag)
            return false;

        // 4. Check distancia 2D sin sqrt - O(1)
        // Usa solo XZ (ignora Y) para consistencia con cliente
        vector flagPos = flag.GetPosition();
        float dx = buildPos[0] - flagPos[0];
        float dz = buildPos[2] - flagPos[2];
        float distSq = (dx * dx) + (dz * dz);
        if (distSq > radiusSq)
            return false;

        // 5. Check bandera levantada (lazy compute)
        float progress = flag.ComputeCurrentRaiseProgress();
        if (progress <= 0.0)
            return false;

        return true;
    }

    // ========================================================================
    // TERRITORY CHECK - ?Cae esta posicion en la zona de alguna bandera?
    // Cuenta tambien las bajadas y las abandonadas. Usa cache, NO GetObjectsAtPosition
    // ========================================================================
    bool IsPositionInTerritory(vector pos)
    {
        return IsFlagWithin(pos, m_Config.m_BuildRadiusMeters);
    }

    // A new flag keeps two radii from every other one, so that zones never overlap.
    bool IsTooCloseForNewFlag(vector pos)
    {
        return IsFlagWithin(pos, 2.0 * m_Config.m_BuildRadiusMeters);
    }

    protected bool IsFlagWithin(vector pos, float radius)
    {
        int i;
        int count = m_FlagPositions.Count();
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_FlagPositionCache cache = m_FlagPositions[i];
            if (cache)
            {
                float tdx = pos[0] - cache.m_Position[0];
                float tdz = pos[2] - cache.m_Position[2];
                float distSq = (tdx * tdx) + (tdz * tdz);
                if (distSq < radius * radius)
                    return true;
            }
        }
        return false;
    }

    // ========================================================================
    // EXPULSION - nobody logs out or connects inside another group's base.
    //   logout: saved outside m_LogoutExpelRadiusMeters when the logout is final
    //   login:  moved outside m_BuildRadiusMeters + 5 before the player takes control
    // ========================================================================

    // Group whose raised flag is within radius (XZ) of pos, "" if
    // none. ownGroupID never matches. Only flags of loaded groups count.
    protected string FindExpelGroup(vector pos, string ownGroupID, float radius, out vector flagPos)
    {
        float bestDistSq = radius * radius;
        string bestGroupID = "";
        int i;
        int count = m_GroupFlags.Count();
        for (i = 0; i < count; i = i + 1)
        {
            string groupID = m_GroupFlags.GetKey(i);
            if (groupID == ownGroupID || !m_Groups.Contains(groupID))
                continue;
            LFPG_FlagBase flag = m_GroupFlags.GetElement(i);
            if (!flag)
                continue;
            vector candidate = flag.GetPosition();
            float dx = pos[0] - candidate[0];
            float dz = pos[2] - candidate[2];
            float distSq = (dx * dx) + (dz * dz);
            if (distSq >= bestDistSq)
                continue;
            if (flag.ComputeCurrentRaiseProgress() <= 0.0)
                continue;
            bestDistSq = distSq;
            bestGroupID = groupID;
            flagPos = candidate;
        }
        return bestGroupID;
    }

    // Dry, fairly level, unobstructed ground outside every foreign flag's radius.
    protected bool IsExpelSpot(vector pos, string ownGroupID, float radius, PlayerBase player)
    {
        float worldSize = GetGame().GetWorld().GetWorldSize();
        if (pos[0] < 1.0 || pos[2] < 1.0 || pos[0] > worldSize - 1.0 || pos[2] > worldSize - 1.0)
            return false;
        if (GetGame().SurfaceIsSea(pos[0], pos[2]) || GetGame().SurfaceIsPond(pos[0], pos[2]))
            return false;
        vector normal = GetGame().SurfaceGetNormal(pos[0], pos[2]);
        if (normal[1] < 0.8)
            return false;
        // A floor or roof over the terrain here: the spot is inside a building.
        if (Math.AbsFloat(GetGame().SurfaceRoadY(pos[0], pos[2]) - pos[1]) > 0.5)
            return false;
        vector otherFlag;
        if (FindExpelGroup(pos, ownGroupID, radius, otherFlag) != "")
            return false;

        array<Object> excluded = new array<Object>;
        excluded.Insert(player);
        // 1 m wide and 1.6 m tall, from 0.3 m above the ground.
        return !GetGame().IsBoxColliding(pos + "0 1.1 0", vector.Zero, "1 1.6 1", excluded);
    }

    // Nearest valid spot from radius + margin outwards, starting straight away from the flag.
    protected bool FindExpelSpot(vector playerPos, vector flagPos, string ownGroupID, float radius, float margin, PlayerBase player, out vector spot)
    {
        float startAngle = Math.RandomFloat(0.0, Math.PI2);
        float dx = playerPos[0] - flagPos[0];
        float dz = playerPos[2] - flagPos[2];
        if ((dx * dx) + (dz * dz) > 1.0)
            startAngle = Math.Atan2(dz, dx);

        int ring;
        int step;
        float distance = radius + margin;
        for (ring = 0; ring < 8; ring = ring + 1)
        {
            for (step = 0; step < 24; step = step + 1)
            {
                // 0, +15, -15, +30, -30... degrees from the starting direction.
                int offset = (step + 1) / 2;
                if (step % 2 == 0)
                    offset = -offset;
                float angle = startAngle + Math.PI2 * offset / 24.0;
                spot[0] = flagPos[0] + Math.Cos(angle) * distance;
                spot[2] = flagPos[2] + Math.Sin(angle) * distance;
                spot[1] = GetGame().SurfaceY(spot[0], spot[2]);
                if (IsExpelSpot(spot, ownGroupID, radius, player))
                    return true;
            }
            distance = distance + 10.0 + 10.0 * ring;
        }
        return false;
    }

    // Called when the logout is final, before the character is saved.
    void ExpelOnLogout(PlayerBase player, string playerUID)
    {
        if (!m_Config || m_Config.m_LogoutExpelRadiusMeters <= 0)
            return;
        ExpelFromBase(player, playerUID, m_Config.m_LogoutExpelRadiusMeters, 0.5, "Logout");
    }

    // Called for a stored character before its player takes control of it. True when
    // it was moved: the caller warns the player once the client controls it.
    bool ExpelOnLogin(PlayerBase player, string playerUID)
    {
        if (!m_Config)
            return false;
        if (!m_BootAuditDone)
        {
            GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(RetryExpelOnLogin, 1000, false, player, playerUID);
            return false;
        }
        return ExpelFromBase(player, playerUID, m_Config.m_BuildRadiusMeters + 5.0, 0.5, "Login");
    }

    // The player connected before the groups were checked after a boot.
    void RetryExpelOnLogin(PlayerBase player, string playerUID)
    {
        if (!player || !player.IsAlive())
            return;
        if (ExpelOnLogin(player, playerUID))
            WarnExpelled(player);
    }

    // Vanilla's own notice for a character moved while it was offline.
    void WarnExpelled(PlayerBase player)
    {
        PlayerIdentity identity = player.GetIdentity();
        if (identity)
            GetGame().RPCSingleParam(player, ERPCs.RPC_WARNING_TELEPORT, null, true, identity);
    }

    protected bool ExpelFromBase(PlayerBase player, string playerUID, float radius, float margin, string moment)
    {
        // Without a trusted group list every member would look like an outsider.
        if (!m_BootAuditDone || m_GroupsLoadFailed || m_IsShuttingDown)
            return false;

        vector fromPos = player.GetWorldPosition();
        string ownGroupID = GetPlayerGroupID(playerUID);
        vector flagPos;
        string groupID = FindExpelGroup(fromPos, ownGroupID, radius, flagPos);
        if (groupID == "")
            return false;
        if (playerUID == "")
        {
            LFPG_Log.Error(moment + " expulsion skipped near group " + groupID + ": the player's id is unknown.");
            return false;
        }

        vector spot;
        if (!FindExpelSpot(fromPos, flagPos, ownGroupID, radius, margin, player, spot))
        {
            LFPG_Log.Error(moment + " expulsion: no free spot around " + flagPos.ToString() + "; " + playerUID + " stays inside group " + groupID + ".");
            return false;
        }

        // SetPosition on a seated player would be relative to the vehicle.
        Transport transport = Transport.Cast(player.GetParent());
        if (transport)
        {
            int seat = transport.CrewMemberIndex(player);
            if (seat >= 0)
                transport.CrewGetOut(seat);
            // CrewGetOut frees the seat but leaves the player attached for now.
            if (player.GetParent())
                player.UnlinkFromLocalSpace();
        }
        // Still attached: a relative position could be saved far off the map.
        if (player.GetParent())
        {
            LFPG_Log.Error(moment + " expulsion: " + playerUID + " is still attached to " + player.GetParent().ClassName() + "; stays inside group " + groupID + ".");
            return false;
        }

        player.SetPosition(spot);
        vector movedTo = player.GetWorldPosition();
        if (vector.DistanceSq(movedTo, spot) > 4.0)
        {
            player.SetPosition(fromPos);
            LFPG_Log.Error(moment + " expulsion: " + playerUID + " did not move out of group " + groupID + "; ended at " + movedTo.ToString() + ", put back at " + fromPos.ToString() + ".");
            return false;
        }
        LFPG_Log.Info(moment + " expulsion: " + playerUID + " moved from " + fromPos.ToString() + " to " + spot.ToString() + ", outside group " + groupID + ".");
        PluginAdminLog adminLog = PluginAdminLog.Cast(GetPlugin(PluginAdminLog));
        if (adminLog)
            adminLog.PlayerTeleportedLog(player, fromPos, spot, moment + " in another group's territory");
        return true;
    }

    // ========================================================================
    // FIND GROUP BY POSITION - Helper para ModdedBBB y ModdedGardenPlot
    // FIX I-24: Retorna el groupID cuya distancia sea MENOR (no el primero)
    //           para consistencia cuando hay builds solapadas.
    // ========================================================================
    string FindGroupIDAtPosition(vector pos)
    {
        if (!m_Config)
            return "";

        string bestGroupID = "";
        float bestDistSq = m_Config.m_BuildRadiusSq;

        int j;
        int cnt = m_FlagPositions.Count();
        for (j = 0; j < cnt; j = j + 1)
        {
            LFPG_FlagPositionCache cacheEntry = m_FlagPositions[j];
            if (!cacheEntry)
                continue;
            // Excluir entradas ABANDONED - no son grupos activos
            if (cacheEntry.m_GroupID == LFPG_ABANDONED_GROUP)
                continue;

            float fdx = pos[0] - cacheEntry.m_Position[0];
            float fdz = pos[2] - cacheEntry.m_Position[2];
            float dSq = (fdx * fdx) + (fdz * fdz);
            if (dSq < bestDistSq)
            {
                bestDistSq = dSq;
                bestGroupID = cacheEntry.m_GroupID;
            }
        }
        return bestGroupID;
    }

    // Nearest other group whose flag lies inside the build radius (XZ) and whose
    // live raise progress is above zero. A registered flag wins. With none, a
    // pending flag of that group at the cached position supplies live progress.
    // Otherwise the cached value is kept. Empty string means no foreign owner.
    // A groupless actor passes "" and any such group is foreign.
    // extraMeters widens the search past the build radius. Crafting uses it so a
    // result spawned ahead of the player cannot land inside a foreign zone.
    string GetForeignOwnerAt(vector pos, string actorGroupID, float extraMeters = 0)
    {
        if (!m_Config)
            return "";

        float searchRadius = m_Config.m_BuildRadiusMeters;
        if (extraMeters > 0.0)
            searchRadius = searchRadius + extraMeters;

        string nearestID = "";
        float nearestDistSq = searchRadius * searchRadius;

        int fo;
        int foCount = m_FlagPositions.Count();
        for (fo = 0; fo < foCount; fo = fo + 1)
        {
            LFPG_FlagPositionCache foEntry = m_FlagPositions[fo];
            if (!foEntry)
                continue;
            if (foEntry.m_GroupID == LFPG_ABANDONED_GROUP)
                continue;
            if (actorGroupID != "" && foEntry.m_GroupID == actorGroupID)
                continue;

            float fodx = pos[0] - foEntry.m_Position[0];
            float fodz = pos[2] - foEntry.m_Position[2];
            float foDistSq = (fodx * fodx) + (fodz * fodz);
            if (foDistSq >= nearestDistSq)
                continue;

            float liveProgress = foEntry.m_RaiseProgress;
            if (m_GroupFlags && m_GroupFlags.Contains(foEntry.m_GroupID))
            {
                LFPG_FlagBase foFlag = m_GroupFlags.Get(foEntry.m_GroupID);
                if (foFlag)
                    liveProgress = foFlag.ComputeCurrentRaiseProgress();
            }
            else
            {
                LFPG_FlagBase foPending = FindPendingFlagAt(foEntry.m_GroupID, foEntry.m_Position);
                if (foPending)
                    liveProgress = foPending.ComputeCurrentRaiseProgress();
            }
            if (liveProgress <= 0.0)
                continue;

            nearestDistSq = foDistSq;
            nearestID = foEntry.m_GroupID;
        }
        return nearestID;
    }

    // Pending flag of this group whose position matches the cache entry.
    // Used when the group has no registered flag. Null keeps the cached progress.
    protected LFPG_FlagBase FindPendingFlagAt(string groupID, vector pos)
    {
        if (groupID == "")
            return null;

        int pendFind;
        int pendFindCount = m_PendingFlags.Count();
        for (pendFind = 0; pendFind < pendFindCount; pendFind = pendFind + 1)
        {
            LFPG_FlagBase pendFindFlag = m_PendingFlags[pendFind];
            if (!pendFindFlag)
                continue;
            if (pendFindFlag.GetGroupID() != groupID)
                continue;

            vector pendFindPos = pendFindFlag.GetPosition();
            float pendDx = pos[0] - pendFindPos[0];
            float pendDz = pos[2] - pendFindPos[2];
            float pendDistSq = (pendDx * pendDx) + (pendDz * pendDz);
            if (pendDistSq < 4.0)
                return pendFindFlag;
        }
        return null;
    }

    // ========================================================================
    // FIX G-2: True when a different group owns pos inside the build radius.
    // Uses the build radius (m_BuildRadiusSq), not the territory radius, and
    // the live raise progress from GetForeignOwnerAt.
    // Excludes LFPG_ABANDONED_GROUP and the actor's own group.
    // ========================================================================
    bool IsPositionInOtherTerritory(vector pos, string ownGroupID)
    {
        string foreignID = GetForeignOwnerAt(pos, ownGroupID);
        if (foreignID == "")
            return false;
        return true;
    }

    // ========================================================================
    // DEPLOY / GARDEN COUNTERS - O(1) runtime
    // FIX M2: Counters usan MarkDirty (save diferido) en vez de SaveGroups
    // ========================================================================
    bool CanDeploy(string groupID)
    {
        if (!m_Groups.Contains(groupID))
            return false;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return false;

        int limit = group.GetDeployLimit(m_Config);
        return (group.m_DeployedCount < limit);
    }

    void IncrementDeployCount(string groupID)
    {
        if (!m_Groups.Contains(groupID))
            return;
        LFPG_GroupData group = m_Groups.Get(groupID);
        if (group)
        {
            group.m_DeployedCount = group.m_DeployedCount + 1;
            // Keep routine counter updates at debug level.
            string incMsg = "IncrementDeploy: group=";
            incMsg = incMsg + groupID;
            incMsg = incMsg + " newCount=";
            incMsg = incMsg + group.m_DeployedCount.ToString();
            LFPG_Log.Debug(incMsg);
            MarkDirty();
            SendCounterSyncToMembers(group);
        }
    }

    void DecrementDeployCount(string groupID)
    {
        if (!m_Groups.Contains(groupID))
            return;
        LFPG_GroupData group = m_Groups.Get(groupID);
        if (group && group.m_DeployedCount > 0)
        {
            group.m_DeployedCount = group.m_DeployedCount - 1;
            MarkDirty();
            SendCounterSyncToMembers(group);
        }
    }

    bool CanPlaceGarden(string groupID)
    {
        if (!m_Groups.Contains(groupID))
            return false;
        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return false;
        return (group.m_GardenPlotCount < m_Config.m_MaxGardenPlotsPerFlag);
    }

    void IncrementGardenCount(string groupID)
    {
        if (!m_Groups.Contains(groupID))
            return;
        LFPG_GroupData group = m_Groups.Get(groupID);
        if (group)
        {
            group.m_GardenPlotCount = group.m_GardenPlotCount + 1;
            MarkDirty();
            SendCounterSyncToMembers(group);
        }
    }

    void DecrementGardenCount(string groupID)
    {
        if (!m_Groups.Contains(groupID))
            return;
        LFPG_GroupData group = m_Groups.Get(groupID);
        if (group && group.m_GardenPlotCount > 0)
        {
            group.m_GardenPlotCount = group.m_GardenPlotCount - 1;
            MarkDirty();
            SendCounterSyncToMembers(group);
        }
    }

    // FIX M2: Marcar como dirty (save diferido en siguiente ValidationTick)
    void MarkDirty()
    {
        m_IsDirty = true;
    }

    // FIX G-3 + D-8: Recalibrate por grupo (en vez de global O(N x m))
    // Se llama:
    //   - al arranque una vez (primer tick post-load)
    //   - on-demand via QueueRecalibrate(groupID) cuando el tracker este sospechoso
    //   - como fallback integrity check cada m_RecalibrationIntervalSeconds (default 1800s=30min)
    protected void RecalibrateGroup(string groupID)
    {
        if (!m_Groups.Contains(groupID))
            return;

        LFPG_GroupData group = m_Groups.Get(groupID);
        LFPG_FlagBase flag = GetGroupFlag(groupID);
        if (!group || !flag)
            return;

        vector pos = flag.GetPosition();
        float radius = m_Config.m_BuildRadiusMeters;

        m_RecalObjectBuffer.Clear();
        m_RecalCargoBuffer.Clear();
        GetGame().GetObjectsAtPosition(pos, radius, m_RecalObjectBuffer, m_RecalCargoBuffer);

        int deployCount = 0;
        int gardenCount = 0;
        bool enablePlots = m_Config.m_EnablePlots;

        // Limpiar SOLO las entries de este grupo (no global)
        LFPG_DeployTracker.ClearByGroup(groupID);

        if (!group.m_DeployedItemNames)
            group.m_DeployedItemNames = new array<string>;
        if (!group.m_GardenItemNames)
            group.m_GardenItemNames = new array<string>;
        group.m_DeployedItemNames.Clear();
        group.m_GardenItemNames.Clear();

        bool countTypes = m_Config && m_Config.m_StorageCountsEnabled;
        if (countTypes)
        {
            if (!group.m_DeployedTypeCounts)
                group.m_DeployedTypeCounts = new map<string, int>;
            if (!group.m_GardenTypeCounts)
                group.m_GardenTypeCounts = new map<string, int>;
            group.m_DeployedTypeCounts.Clear();
            group.m_GardenTypeCounts.Clear();
        }

        int objCount = m_RecalObjectBuffer.Count();
        int j;
        for (j = 0; j < objCount; j = j + 1)
        {
            Object obj = m_RecalObjectBuffer[j];
            if (!obj)
                continue;

            EntityAI ent = EntityAI.Cast(obj);
            if (!ent)
                continue;

            // An item dropped over the furniture limit is not part of the base.
            ItemBase recalItem = ItemBase.Cast(ent);
            if (recalItem && recalItem.m_LFPG_UnprotectedDropMs != 0)
                continue;

            // AUDIT #10 L2-F08 / P1-F12: mismas reglas que el camino vivo. Las
            // listas A (NoBaseRequired) y B (Unrestricted) no cuentan en ningun
            // handler de placement ni de drop (ModdedItemBase OnPlacementComplete
            // y drop, ModdedBaseBuildingBase, ModdedGardenPlot).
            if (m_Config && (m_Config.IsNoBaseRequired(ent) || m_Config.IsUnrestricted(ent)))
                continue;

            if (GardenPlot.Cast(obj))
            {
                string gardenName = ent.GetDisplayName();
                if (enablePlots)
                {
                    gardenCount = gardenCount + 1;
                    LFPG_DeployTracker.TrackGarden(ent, groupID);
                    group.m_GardenItemNames.Insert(gardenName);
                    if (countTypes)
                        AddTypeCount(group.m_GardenTypeCounts, ent);
                }
                else
                {
                    deployCount = deployCount + 1;
                    LFPG_DeployTracker.Track(ent, groupID);
                    group.m_DeployedItemNames.Insert(gardenName);
                    if (countTypes)
                        AddTypeCount(group.m_DeployedTypeCounts, ent);
                }
                continue;
            }

            if (LFPG_IsExcludedFromDeploy(ent))
                continue;

            if (m_Config && m_Config.IsTypeExcludedFromFurniture(ent))
                continue;

            if (m_Config && m_Config.IsGreenhouse(ent))
            {
                string ghName = ent.GetDisplayName();
                gardenCount = gardenCount + 1;
                LFPG_DeployTracker.TrackGarden(ent, groupID);
                group.m_GardenItemNames.Insert(ghName);
                if (countTypes)
                    AddTypeCount(group.m_GardenTypeCounts, ent);
                continue;
            }

            if (LFPG_CountsAsFurniture(ent, false))
            {
                deployCount = deployCount + 1;
                LFPG_DeployTracker.Track(ent, groupID);
                string furnName = ent.GetDisplayName();
                group.m_DeployedItemNames.Insert(furnName);
                if (countTypes)
                    AddTypeCount(group.m_DeployedTypeCounts, ent);
            }
        }

        if (countTypes)
        {
            group.m_TypeScanAt = LFPG_JsonText.UtcStamp();
            m_StorageCountsDirty = true;
        }

        bool changed = (group.m_DeployedCount != deployCount || group.m_GardenPlotCount != gardenCount);
        if (changed)
        {
            string calMsg = "Counter recal for ";
            calMsg = calMsg + groupID;
            calMsg = calMsg + ": deploy ";
            calMsg = calMsg + group.m_DeployedCount.ToString();
            calMsg = calMsg + "->";
            calMsg = calMsg + deployCount.ToString();
            calMsg = calMsg + ", garden ";
            calMsg = calMsg + group.m_GardenPlotCount.ToString();
            calMsg = calMsg + "->";
            calMsg = calMsg + gardenCount.ToString();
            LFPG_Log.Debug(calMsg);

            group.m_DeployedCount = deployCount;
            group.m_GardenPlotCount = gardenCount;
            MarkDirty();
            SendCounterSyncToMembers(group);
        }
    }

    // Recalibrate global de fallback (integrity check lento - cada 30min por defecto)
    // y post-startup (1er tick). BeginRecount lists the groups and the spread timer
    // recounts one per step; with no groups it finishes in this call.
    protected void BeginRecount()
    {
        m_RecountPendingIDs.Clear();
        int groupCount = m_Groups.Count();
        int i;
        for (i = 0; i < groupCount; i = i + 1)
        {
            m_RecountPendingIDs.Insert(m_Groups.GetKey(i));
        }
        m_RecountPendingCursor = 0;
        m_RecalPerfTicks = 0;
        m_RecalPerfSteps = 0;
        m_RecalPerfMaxTicks = 0;
        int perfStart = 0;
        if (m_PerfLog)
            perfStart = TickCount(0);
        if (m_RecountPendingIDs.Count() == 0)
        {
            FinishRecount();
            EndRecalPerf(perfStart);
            return;
        }
        AccountRecalPerf(perfStart);
    }

    // One spread step of the full recount: one group. RecalibrateGroup skips a
    // group that dissolved in the meantime.
    protected void StepRecount()
    {
        int perfStart = 0;
        if (m_PerfLog)
            perfStart = TickCount(0);
        string groupID = m_RecountPendingIDs[m_RecountPendingCursor];
        m_RecountPendingCursor = m_RecountPendingCursor + 1;
        RecalibrateGroup(groupID);
        if (m_RecountPendingCursor >= m_RecountPendingIDs.Count())
        {
            FinishRecount();
            EndRecalPerf(perfStart);
            return;
        }
        AccountRecalPerf(perfStart);
    }

    protected void FinishRecount()
    {
        LFPG_Log.Info("Counter recalibration (all groups) complete.");
        if (m_Config && m_Config.m_StorageCountsEnabled)
            WriteStorageCounts();
    }

    protected bool IsRecountInProgress()
    {
        return m_RecountPendingCursor < m_RecountPendingIDs.Count();
    }

    protected void AccountRecalPerf(int perfStart)
    {
        if (!m_PerfLog)
            return;
        int ticks = TickCount(perfStart);
        m_RecalPerfTicks = m_RecalPerfTicks + ticks;
        m_RecalPerfSteps = m_RecalPerfSteps + 1;
        if (ticks > m_RecalPerfMaxTicks)
            m_RecalPerfMaxTicks = ticks;
    }

    protected void EndRecalPerf(int perfStart)
    {
        if (!m_PerfLog)
            return;
        AccountRecalPerf(perfStart);
        string perfRecal = "groups=" + m_RecountPendingIDs.Count().ToString();
        perfRecal = perfRecal + " steps=" + m_RecalPerfSteps.ToString();
        perfRecal = perfRecal + " max_ticks=" + m_RecalPerfMaxTicks.ToString();
        PerfLine("recalibrate", m_RecalPerfTicks, perfRecal);
        m_RecalPerfTicks = 0;
        m_RecalPerfSteps = 0;
        m_RecalPerfMaxTicks = 0;
    }

    // TickCount counts CPU ticks of an unstated unit; measure it once against
    // the game clock. 250 ms keeps even a GHz counter inside a signed int.
    protected void PerfCalibrate()
    {
        int ticks = TickCount(m_PerfCalTick);
        int ms = GetGame().GetTime() - m_PerfCalTime;
        if (ms > 0 && ticks > 0)
        {
            m_PerfTicksPerMs = ticks;
            m_PerfTicksPerMs = m_PerfTicksPerMs / ms;
        }
        string cal = "perf calibration ticks=" + ticks.ToString();
        cal = cal + " over_ms=" + ms.ToString();
        cal = cal + " ticks_per_ms=" + m_PerfTicksPerMs.ToString();
        LFPG_Log.Info(cal);
    }

    // One line per measured operation; ms=-1 until calibrated.
    protected void PerfLine(string what, int ticks, string extra)
    {
        float ms = -1;
        if (m_PerfTicksPerMs > 0)
        {
            ms = ticks;
            ms = ms / m_PerfTicksPerMs;
        }
        string line = "perf " + what;
        line = line + " ms=" + ms.ToString();
        line = line + " ticks=" + ticks.ToString();
        line = line + " " + extra;
        LFPG_Log.Info(line);
    }

    protected static void AddTypeCount(map<string, int> counts, EntityAI ent)
    {
        if (!counts || !ent)
            return;
        string typeName = ent.GetType();
        int prev = 0;
        counts.Find(typeName, prev);
        counts.Set(typeName, prev + 1);
    }

    protected static string TypeCountsJson(map<string, int> counts)
    {
        string json = "{";
        if (counts)
        {
            int count = counts.Count();
            int i;
            for (i = 0; i < count; i = i + 1)
            {
                if (i > 0)
                    json = json + ",";
                json = json + LFPG_JsonText.JsonString(counts.GetKey(i)) + ":" + counts.GetElement(i).ToString();
            }
        }
        return json + "}";
    }

    // SPEC-F2: writes $profile:SimpleGroup/admin/storage_counts.json whole,
    // through a .tmp promoted with CopyFile (the groups.json pattern). Groups
    // without a flag or not yet scanned are left out.
    protected void WriteStorageCounts()
    {
        m_StorageCountsDirty = false;
        m_StorageCountsWrittenAt = GetGame().GetTime();
        if (m_StorageCountsWrittenAt == 0)
            m_StorageCountsWrittenAt = 1;

        array<string> parts = new array<string>;
        string head = "{\"v\":" + LFPG_STORAGE_COUNTS_VERSION.ToString();
        head = head + ",\"written_at\":" + LFPG_JsonText.JsonString(LFPG_JsonText.UtcStamp());
        head = head + ",\"scope\":\"furniture_limit\"";
        head = head + ",\"scan_interval_s\":" + m_Config.m_RecalibrationIntervalSeconds.ToString();
        head = head + ",\"groups\":[";
        parts.Insert(head);

        bool first = true;
        int groupCount = m_Groups.Count();
        int i;
        for (i = 0; i < groupCount; i = i + 1)
        {
            string groupID = m_Groups.GetKey(i);
            LFPG_GroupData group = m_Groups.GetElement(i);
            if (!group || group.m_TypeScanAt == "" || !GetGroupFlag(groupID))
                continue;

            map<string, int> vehicleTypes = new map<string, int>;
            int vehiclesUnbound = 0;
            int vehiclesTotal = 0;
            if (m_VehicleProtection)
                vehiclesTotal = m_VehicleProtection.CountGroupVehicles(groupID, vehicleTypes, vehiclesUnbound);

            string entry = "";
            if (!first)
                entry = ",";
            first = false;
            entry = entry + "{\"group\":" + LFPG_JsonText.JsonString(groupID);
            entry = entry + ",\"scanned_at\":" + LFPG_JsonText.JsonString(group.m_TypeScanAt);
            entry = entry + ",\"deployed_total\":" + group.m_DeployedCount.ToString();
            entry = entry + ",\"garden_total\":" + group.m_GardenPlotCount.ToString();
            entry = entry + ",\"deployed_by_type\":" + TypeCountsJson(group.m_DeployedTypeCounts);
            entry = entry + ",\"garden_by_type\":" + TypeCountsJson(group.m_GardenTypeCounts);
            entry = entry + ",\"vehicles_total\":" + vehiclesTotal.ToString();
            entry = entry + ",\"vehicles_by_type\":" + TypeCountsJson(vehicleTypes);
            entry = entry + ",\"vehicles_unbound\":" + vehiclesUnbound.ToString() + "}";
            parts.Insert(entry);
        }
        parts.Insert("]}\n");

        string error = "";
        string adminDir = LFPG_TerritoryConfig.GetAdminDir();
        if (!FileExist(adminDir))
            MakeDirectory(adminDir);
        string tmpPath = LFPG_TerritoryConfig.GetStorageCountsTmpPath();
        string finalPath = LFPG_TerritoryConfig.GetStorageCountsPath();
        if (!FileExist(adminDir))
        {
            error = "cannot create " + adminDir;
        }
        else if (!LFPG_JsonText.WriteParts(tmpPath, parts))
        {
            error = "cannot write " + tmpPath;
        }
        else if (!CopyFile(tmpPath, finalPath))
        {
            if (FileExist(finalPath))
                DeleteFile(finalPath);
            if (!CopyFile(tmpPath, finalPath))
                error = "cannot promote " + tmpPath;
        }

        if (error != "")
        {
            // Retry on the existing poll timer, even if no group is scanned
            // again. Keep the attempt timestamp so the minimum gap still applies.
            m_StorageCountsDirty = true;
            if (!m_StorageCountsErrorLogged)
                LFPG_Log.Error("Storage counts: " + error);
            m_StorageCountsErrorLogged = true;
            return;
        }
        DeleteFile(tmpPath);
        m_StorageCountsErrorLogged = false;
    }

    // FIX G-3: Queue on-demand para un solo grupo (invocado al crear/dissolver/upgrade)
    void QueueRecalibrate(string groupID)
    {
        if (groupID == "")
            return;
        RecalibrateGroup(groupID);
    }

    // ========================================================================
    // GROUP CRUD OPERATIONS
    // ========================================================================

    // Crear grupo: jugador sin grupo coloca bandera o reclama una abandonada.
    // freshPlacement: true solo cuando la bandera acaba de colocarse (kit T1); una
    // reclamacion (RegisterTerritory) lo deja en false para no rellenar su tiempo.
    string CreateGroup(string playerUID, string playerName, string groupName, LFPG_FlagBase flag, bool freshPlacement = false)
    {
        if (!CanMutateGroups())
            return "";

        // Validaciones
        if (m_PlayerToGroup.Contains(playerUID))
            return "";

        if (m_GroupNames.Contains(GroupNameKey(groupName)))
            return "";

        if (!flag)
            return "";

        // Crear ID
        string groupID = LFPG_GroupData.GenerateGroupID(playerUID);
        if (m_Groups.Contains(groupID))
        {
            LFPG_Log.Error("CreateGroup: generated group ID already exists; creation rejected");
            return "";
        }

        // Crear datos del grupo
        LFPG_GroupData group = new LFPG_GroupData();
        group.m_GroupID = groupID;
        group.m_GroupName = groupName;
        group.m_LeaderUID = playerUID;
        group.m_Tier = flag.GetTier();
        group.m_DeployedCount = 0;
        group.m_GardenPlotCount = 0;

        // Anadir lider como primer miembro
        LFPG_MemberData member = new LFPG_MemberData();
        member.Set(playerUID, playerName, GetGame().GetTime());
        group.m_Members.Insert(member);

        // NetworkID de la bandera
        int netLow = 0;
        int netHigh = 0;
        flag.GetNetworkID(netLow, netHigh);
        group.m_FlagNetLow = netLow;
        group.m_FlagNetHigh = netHigh;

        // Registrar en estructuras
        m_Groups.Set(groupID, group);
        m_PlayerToGroup.Set(playerUID, groupID);
        // FIX C-5: No anadir nombres temporales al set de unicidad
        // (se normalizaran cuando el lider escoja un nombre real)
        if (!IsTempGroupName(groupName))
        {
            m_GroupNames.Set(GroupNameKey(groupName), true);
        }

        // Configurar la bandera
        flag.SetGroupID(groupID);
        flag.SetMemberCount(1);
        group.m_FlagPosition = flag.GetPosition();
        if (!RegisterFlag(flag, groupID))
        {
            string regErrCreate = "CreateGroup: flag register rejected for group ";
            regErrCreate = regErrCreate + groupID;
            LFPG_Log.Error(regErrCreate);
        }

        // Establecer SyncVar de acciones habilitadas segun config del tier
        flag.InitFlagActionsEnabled();

        // Auto-raise: una bandera recien colocada empieza completamente subida.
        // Decae con el tiempo segun la duracion del tier. Con m_LowTierFlagFixed = 1
        // reclamar una bandera abandonada T1/T2 no la rellena; la T3 y la opcion a 0
        // conservan el comportamiento historico de izarla tambien al reclamar.
        if (freshPlacement || !m_Config || m_Config.m_LowTierFlagFixed != 1 || flag.GetTier() >= 3)
            flag.SetFullyRaised();

        // Persistir
        RequestSave();

        string logMsg = "Group created: ";
        logMsg = logMsg + groupName;
        logMsg = logMsg + " (";
        logMsg = logMsg + groupID;
        logMsg = logMsg + ") by ";
        logMsg = logMsg + playerUID;
        LFPG_Log.Info(logMsg);

        return groupID;
    }

    // Disolver grupo: se llama al destruir bandera o grupo huerfano
    // byUID: who did it, for the event log. Not needed when the reason tells:
    // an admin, the leader with the hatchet, or nobody.
    void DissolveGroup(string groupID, int reason, string byUID = "")
    {
        if (m_GroupsLoadFailed)
            return;

        // R9-18: with the boot safety net armed the loaded state cannot be
        // trusted, so nothing dissolves on its own. Deliberate dissolves
        // (admin, last member, leader) still run.
        if (m_DissolveDisabled && LFPG_IsAutomaticDissolve(reason))
        {
            if (!m_AutoDissolveBlockedLogged)
            {
                m_AutoDissolveBlockedLogged = true;
                string blockedMsg = "Automatic dissolve refused: boot safety net is active this session. First group kept: ";
                blockedMsg = blockedMsg + groupID;
                blockedMsg = blockedMsg + " reason=";
                blockedMsg = blockedMsg + reason.ToString();
                LFPG_Log.Error(blockedMsg);
            }
            return;
        }

        // Durante el apagado el estado final ya se guardo: ni mutar ni persistir.
        if (m_IsShuttingDown)
        {
            string shutDis = "DissolveGroup skipped, shutting down: ";
            shutDis = shutDis + groupID;
            LFPG_Log.Debug(shutDis);
            return;
        }

        if (!m_Groups.Contains(groupID))
            return;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return;

        // Limpiar m_PlayerToGroup para todos los miembros
        int i;
        int memberCount = group.m_Members.Count();
        for (i = 0; i < memberCount; i = i + 1)
        {
            LFPG_MemberData member = group.m_Members[i];
            if (member)
            {
                if (m_PlayerToGroup.Contains(member.m_PlayerUID))
                {
                    m_PlayerToGroup.Remove(member.m_PlayerUID);
                }

                // Notificar a cada miembro online
                SendGroupDissolved(member.m_PlayerUID, groupID);
            }
        }

        // Legacy v1 profiles may contain names that normalize to the same key.
        // Keep the reservation until the last group using that name dissolves.
        if (!IsTempGroupName(group.m_GroupName) && m_GroupNames.Contains(GroupNameKey(group.m_GroupName)))
        {
            string releasedNameKey = GroupNameKey(group.m_GroupName);
            bool nameStillUsed = false;
            foreach (string otherGroupID, LFPG_GroupData otherGroup: m_Groups)
            {
                if (otherGroup && otherGroupID != groupID && !IsTempGroupName(otherGroup.m_GroupName) && GroupNameKey(otherGroup.m_GroupName) == releasedNameKey)
                {
                    nameStillUsed = true;
                    break;
                }
            }
            if (!nameStillUsed)
                m_GroupNames.Remove(releasedNameKey);
        }

        // SG-13: detach both counters before ObjectDelete. An inline EEDelete
        // could otherwise send a lightweight sync after GROUP_DISSOLVED and
        // repopulate the client cache. Clear even if the objects survive (I-23).
        LFPG_DeployTracker.ClearByGroup(groupID);

        // Destruir objetos desplegados si la config lo indica
        // ANTES de UnregisterFlag - DestroyDeployedObjects usa GetGroupFlag()
        if (m_Config && m_Config.m_DestroyDeployedOnDissolve)
        {
            DestroyDeployedObjects(group);
        }

        // The vehicle queue belongs to the group: icons go off, lifetimes stay.
        if (m_VehicleProtection)
            m_VehicleProtection.DropGroup(groupID, "dissolved");

        // Limpiar flag references (DESPUES de destruir deployed objects)
        UnregisterFlag(groupID);

        if (m_EventLog)
        {
            if (byUID == "" && reason == LFPG_DISSOLVE_ADMIN)
                byUID = LFPG_EVENT_BY_ADMIN;
            if (byUID == "" && reason == LFPG_DISSOLVE_LEADER_DESTROY)
                byUID = group.m_LeaderUID;
            m_EventLog.RecordGroupDissolved(groupID, byUID, reason, group.m_GroupName, group.m_Tier);
        }

        // Eliminar grupo
        m_Groups.Remove(groupID);

        RequestSave();

        string logMsg = "Group dissolved: ";
        logMsg = logMsg + groupID;
        LFPG_Log.Info(logMsg);
    }

    // Dissolve and leave the flag in the world, abandoned: no group, 0 members,
    // invite off, raise progress reset and its position cached as abandoned so
    // new flags still cannot be placed next to it. Used when the last member
    // leaves and by the admin channel.
    void DissolveGroupAbandonFlag(string groupID, int reason, string byUID = "")
    {
        // Capture the flag BEFORE dissolving: DissolveGroup -> UnregisterFlag
        // clears m_GroupFlags.
        LFPG_FlagBase abandonedFlag = GetGroupFlag(groupID);
        vector abandonedPos = vector.Zero;
        int abandonedTier = 1;
        if (abandonedFlag)
        {
            abandonedPos = abandonedFlag.GetPosition();
            abandonedTier = abandonedFlag.GetTier();
        }

        DissolveGroup(groupID, reason, byUID);

        // DissolveGroup returns early (load failed, shutting down, safety net): keep the flag.
        if (!abandonedFlag || m_Groups.Contains(groupID))
            return;

        // FIX BUG2: the flag stays in the world without group or members.
        abandonedFlag.SetGroupID("");
        abandonedFlag.SetMemberCount(0);

        // FIX AUDIT: no "Join Group" on a flag without owner.
        abandonedFlag.DeactivateInviteMode();

        // FIX AUDIT: the flag goes down visually and the ghost build zone goes off.
        abandonedFlag.ResetRaiseProgress();

        // Keep blocking new flags near it (IsTooCloseForNewFlag).
        UpdateFlagPositionCache(LFPG_ABANDONED_GROUP, abandonedPos, 0.0, abandonedTier);

        string abandonMsg = "Flag abandoned at ";
        abandonMsg = abandonMsg + abandonedPos.ToString();
        LFPG_Log.Info(abandonMsg);
    }

    // Anadir miembro
    bool AddMember(string groupID, string playerUID, string playerName)
    {
        if (!CanMutateGroups())
            return false;

        if (!m_Groups.Contains(groupID))
            return false;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return false;

        if (group.GetMemberCount() >= m_Config.m_MaxGroupSize)
            return false;

        if (group.IsMember(playerUID))
            return false;

        if (m_PlayerToGroup.Contains(playerUID))
            return false;

        // FIX G-16: Double-check que el grupo sigue existiendo tras los guards anteriores
        // (grupo disuelto mientras terminaba la accion de unirse)
        if (!m_Groups.Contains(groupID))
            return false;

        LFPG_MemberData member = new LFPG_MemberData();
        member.Set(playerUID, playerName, GetGame().GetTime());
        group.m_Members.Insert(member);

        m_PlayerToGroup.Set(playerUID, groupID);

        // Actualizar SyncVar en la bandera
        LFPG_FlagBase flag = GetGroupFlag(groupID);
        if (flag)
        {
            flag.SetMemberCount(group.GetMemberCount());

            // FIX AUDIT: Desactivar invite mode si el grupo llego a capacidad maxima
            if (group.GetMemberCount() >= m_Config.m_MaxGroupSize)
            {
                flag.DeactivateInviteMode();
            }
        }

        RequestSave();

        // Notificar a todos los miembros online
        SendGroupSyncUpdateToMembers(group, LFPG_SYNC_MEMBER_ADDED);

        if (m_EventLog)
            m_EventLog.RecordMemberAdded(groupID, playerUID);

        return true;
    }

    // Quitar miembro - con traspaso de liderazgo si es lider que abandona
    bool RemoveMember(string groupID, string playerUID)
    {
        if (!CanMutateGroups())
            return false;

        if (!m_Groups.Contains(groupID))
            return false;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return false;

        int memberIdx = group.FindMemberIndex(playerUID);
        if (memberIdx < 0)
            return false;

        bool wasLeader = group.IsLeader(playerUID);

        // Quitar del array de miembros
        group.m_Members.RemoveOrdered(memberIdx);

        // Quitar del lookup rapido
        if (m_PlayerToGroup.Contains(playerUID))
        {
            m_PlayerToGroup.Remove(playerUID);
        }

        // Si era el lider Y quedan miembros -> traspasar liderazgo
        if (wasLeader && group.GetMemberCount() > 0)
        {
            string newLeaderUID = group.GetNextLeaderUID();
            if (newLeaderUID != "")
            {
                group.m_LeaderUID = newLeaderUID;
            }
            else
            {
                // Fallback: primer miembro
                LFPG_MemberData first = group.m_Members[0];
                if (first)
                {
                    group.m_LeaderUID = first.m_PlayerUID;
                }
            }
            // El nuevo lider pierde el rango admin.
            int promotedIdx = group.FindMemberIndex(group.m_LeaderUID);
            if (promotedIdx >= 0)
            {
                LFPG_MemberData promoted = group.m_Members[promotedIdx];
                if (promoted)
                    promoted.m_IsAdmin = false;
            }
        }

        // Si no quedan miembros -> manejar abandono
        if (group.GetMemberCount() <= 0)
        {
            SendGroupDissolved(playerUID, groupID);
            if (m_EventLog)
                m_EventLog.RecordMemberRemoved(groupID, playerUID, m_EventActor, true);
            DissolveGroupAbandonFlag(groupID, LFPG_DISSOLVE_LAST_MEMBER, m_EventActor);
            return true;
        }

        // Actualizar SyncVar
        LFPG_FlagBase flag = GetGroupFlag(groupID);
        if (flag)
        {
            flag.SetMemberCount(group.GetMemberCount());
        }

        RequestSave();

        // Notificar al que se fue
        SendGroupDissolved(playerUID, groupID);

        // Notificar al resto
        SendGroupSyncUpdateToMembers(group, LFPG_SYNC_MEMBER_REMOVED);

        if (m_EventLog)
        {
            m_EventLog.RecordMemberRemoved(groupID, playerUID, m_EventActor, false);
            if (wasLeader)
                m_EventLog.RecordLeaderChanged(groupID, group.m_LeaderUID, playerUID, m_EventActor, "leader_left");
        }

        return true;
    }

    // Transferir liderazgo (solo por peticion voluntaria del lider)
    bool TransferLeadership(string groupID, string currentLeaderUID, string newLeaderUID)
    {
        if (!CanMutateGroups())
            return false;

        if (!m_Groups.Contains(groupID))
            return false;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return false;

        if (!group.IsLeader(currentLeaderUID))
            return false;

        if (newLeaderUID == currentLeaderUID)
            return false;

        if (!group.IsMember(newLeaderUID))
            return false;

        // Convertirse en lider hace perder el rango admin (antes de cambiar
        // m_LeaderUID, porque SetAdmin nunca toca al lider actual).
        int newLeaderIdx = group.FindMemberIndex(newLeaderUID);
        if (newLeaderIdx >= 0)
        {
            LFPG_MemberData newLeaderMember = group.m_Members[newLeaderIdx];
            if (newLeaderMember)
                newLeaderMember.m_IsAdmin = false;
        }
        group.m_LeaderUID = newLeaderUID;
        // Como el resto de cambios de miembros: un guardado por segundo (SG-25),
        // no esperar al tick de validacion (hasta m_ValidationTickSeconds).
        RequestSave();

        SendGroupSyncUpdateToMembers(group, LFPG_SYNC_LEADER_CHANGED);
        if (m_EventLog)
            m_EventLog.RecordLeaderChanged(groupID, newLeaderUID, currentLeaderUID, currentLeaderUID, "transferred");
        return true;
    }

    // FIX I-6: Helper de integrity — existe el grupo en memoria?
    bool GroupExists(string groupID)
    {
        return m_Groups.Contains(groupID);
    }

    // FIX C-5: Detecta nombres temporales #TEMP#*
    static bool IsTempGroupName(string name)
    {
        string prefix = "#TEMP#";
        int prefixLen = prefix.Length();
        int nameLen = name.Length();
        if (nameLen < prefixLen)
            return false;
        string start = name.Substring(0, prefixLen);
        return (start == prefix);
    }

    // Obtener grupo de un jugador
    LFPG_GroupData GetGroupByPlayer(string playerUID)
    {
        if (!m_PlayerToGroup.Contains(playerUID))
            return null;

        string groupID = m_PlayerToGroup.Get(playerUID);
        if (!m_Groups.Contains(groupID))
            return null;

        return m_Groups.Get(groupID);
    }

    // Obtener la bandera de un grupo
    LFPG_FlagBase GetGroupFlag(string groupID)
    {
        if (!m_GroupFlags.Contains(groupID))
            return null;
        return m_GroupFlags.Get(groupID);
    }

    // ?Tiene este jugador un grupo?
    bool HasGroup(string playerUID)
    {
        return m_PlayerToGroup.Contains(playerUID);
    }

    // Obtener groupID de un jugador
    string GetPlayerGroupID(string playerUID)
    {
        if (!m_PlayerToGroup.Contains(playerUID))
            return "";
        return m_PlayerToGroup.Get(playerUID);
    }

    // ========================================================================
    // STALE GROUP CLEANUP - Detecta y disuelve grupos cuya bandera ya no existe
    // Llamado defensivamente antes de operaciones criticas (colocar bandera)
    // Si EEDelete fallo por cualquier razon, esto lo atrapa
    // ========================================================================
    bool CleanupStaleGroupForPlayer(string playerUID)
    {
        if (!CanMutateGroups())
            return false;

        // Con la red de seguridad activa nadie borra grupos, ni siquiera por
        // la via del kit: el estado de arranque no es de fiar.
        if (m_DissolveDisabled)
            return false;

        if (!HasGroup(playerUID))
            return false;

        string groupID = GetPlayerGroupID(playerUID);
        if (groupID == "")
            return false;

        LFPG_FlagBase flag = GetGroupFlag(groupID);
        if (flag)
            return false;

        // Flag entity is gone but group persists — stale group
        string logMsg = "Stale group detected (flag destroyed), dissolving: ";
        logMsg = logMsg + groupID;
        logMsg = logMsg + " for player: ";
        logMsg = logMsg + playerUID;
        LFPG_Log.Error(logMsg);
        DissolveGroup(groupID, LFPG_DISSOLVE_STALE);
        return true;
    }

    // ========================================================================
    // UPGRADE - Swap de entidad de bandera
    // ========================================================================
    // keepState: a class swap of the same tier (ConvertT3FlagsToConfig). The new
    // flag keeps the old one's remaining time and raise progress (TransferStateFrom)
    // instead of starting fully raised (TransferDataFrom, the upgrade).
    bool UpgradeFlag(string groupID, string newClassName, LFPG_FlagBase oldFlag, bool keepState = false)
    {
        if (!CanMutateGroups())
            return false;

        if (!oldFlag || groupID == "")
            return false;

        if (GetGroupFlag(groupID) != oldFlag)
            return false;

        if (!m_Groups.Contains(groupID))
            return false;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return false;

        // Guardar datos de la vieja bandera
        vector pos = oldFlag.GetPosition();
        vector ori = oldFlag.GetOrientation();
        int memberCount = oldFlag.GetMemberCount();

        // Spawn nueva bandera en la posicion EXACTA de la vieja
        // ECE_CREATEPHYSICS preserva posicion exacta (ECE_PLACE_ON_SURFACE puede mover Y)
        Object obj = GetGame().CreateObjectEx(newClassName, pos, ECE_CREATEPHYSICS);
        LFPG_FlagBase newFlag = LFPG_FlagBase.Cast(obj);
        if (!newFlag)
        {
            // ABORT - no borrar vieja, no modificar nada
            string errMsg = "Failed to spawn upgrade entity: ";
            errMsg = errMsg + newClassName;
            LFPG_Log.Error(errMsg);
            return false;
        }

        // The vanilla flag (Material_FPole_Flag) moves to the new entity before anything else
        // changes; if it cannot, the new entity is deleted and the old one keeps its flag and
        // materials. Runs before TransferDataFrom, which raises the new flag and locks the T3 slot.
        string bannerSlotName = "Material_FPole_Flag";
        int bannerSlot = InventorySlots.GetSlotIdFromString(bannerSlotName);
        EntityAI banner = oldFlag.GetInventory().FindAttachment(bannerSlot);
        if (banner)
        {
            if (!newFlag.ServerTakeEntityAsAttachmentEx(banner, bannerSlot))
            {
                string bannerErr = "UpgradeFlag: cannot move the flag to ";
                bannerErr = bannerErr + newClassName;
                LFPG_Log.Error(bannerErr);
                newFlag.SetSkipDissolveOnDelete();
                GetGame().ObjectDelete(newFlag);
                return false;
            }
        }

        // Configurar nueva bandera - posicion y orientacion EXACTAS
        newFlag.SetPosition(pos);
        newFlag.SetOrientation(ori);
        if (keepState)
            newFlag.TransferStateFrom(oldFlag);
        else
            newFlag.TransferDataFrom(oldFlag);
        newFlag.SetMemberCount(memberCount);

        // Actualizar tier en grupo
        group.m_Tier = newFlag.GetTier();

        // FIX M-4: Actualizar FlagPosition persistida (aunque la posicion no cambia,
        // reafirmamos la coherencia por si el SetPosition sufrio drift minimo)
        group.m_FlagPosition = newFlag.GetPosition();

        // Actualizar NetworkID
        int netLow = 0;
        int netHigh = 0;
        newFlag.GetNetworkID(netLow, netHigh);
        group.m_FlagNetLow = netLow;
        group.m_FlagNetHigh = netHigh;

        // Finalizar estado fisico de la nueva bandera
        newFlag.Update();

        // FIX I-11: Re-anchor de pathgraph tras upgrade (defensivo si el terreno cambio)
        // UpdatePathgraphRegionByObject vive en CGame, no en la entidad — se pasa la entidad como param4 de CallLater.
        newFlag.SetAffectPathgraph(true, false);
        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(GetGame().UpdatePathgraphRegionByObject, 100, false, newFlag);

        // Registrar nueva bandera, desregistrar vieja
        UnregisterFlag(groupID);
        if (!RegisterFlag(newFlag, groupID))
        {
            string regErrUpgrade = "UpgradeFlag: flag register rejected for group ";
            regErrUpgrade = regErrUpgrade + groupID;
            LFPG_Log.Error(regErrUpgrade);
        }

        // FIX C-8: Cancelar CallLater huerfano de DeactivateInviteMode en la vieja
        // antes del delete + resetear invite state en la nueva.
        oldFlag.DeactivateInviteMode();
        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).Remove(oldFlag.DeactivateInviteMode);

        // Borrar entidad vieja (DESPUES de registrar la nueva)
        // FIX: Desactivar dissolve en EEDelete — la vieja bandera ya no es duena del grupo
        oldFlag.SetSkipDissolveOnDelete();
        GetGame().ObjectDelete(oldFlag);

        // FIX M-4: Persistir inmediatamente (no diferir con MarkDirty: un restart
        // en la ventana de 60s del tick perderia el cambio de tier)
        SaveGroups();

        // Notificar miembros
        SendGroupSyncUpdateToMembers(group, LFPG_SYNC_TIER_CHANGED);

        string logMsg = "Flag upgraded: group=";
        if (keepState)
            logMsg = "Flag class swapped: group=";
        logMsg = logMsg + groupID;
        logMsg = logMsg + " newTier=";
        logMsg = logMsg + newFlag.GetTier().ToString();
        logMsg = logMsg + " class=";
        logMsg = logMsg + newClassName;
        LFPG_Log.Info(logMsg);

        return true;
    }

    // ========================================================================
    // T3 CLASS BY CONFIG - plain T3 <-> electric T3 (m_BatteryFlag)
    // Runs once, at the end of the boot audit: every T3 registered to a group
    // becomes the class the config asks for, keeping its raise state. Going to
    // the plain T3, the battery is put on the ground first; if it cannot be,
    // that flag stays electric (nothing is deleted with it). Flags without a
    // group (abandoned) keep their class.
    // ========================================================================
    protected void ConvertT3FlagsToConfig()
    {
        if (!m_Config || !CanMutateGroups())
            return;

        bool wantElectric = (m_Config.m_BatteryFlag == 1);
        string targetClass = "LFPG_Flag_T3";
        if (wantElectric)
            targetClass = "LFPG_Flag_T3_Electric";

        array<string> convertIDs = new array<string>;
        array<LFPG_FlagBase> convertFlags = new array<LFPG_FlagBase>;
        foreach (string groupID, LFPG_FlagBase flag : m_GroupFlags)
        {
            if (!flag || flag.GetTier() != 3)
                continue;
            bool isElectric = (LFPG_Flag_T3_Electric.Cast(flag) != null);
            if (isElectric == wantElectric)
                continue;
            convertIDs.Insert(groupID);
            convertFlags.Insert(flag);
        }

        int converted = 0;
        int failed = 0;
        int ci;
        for (ci = 0; ci < convertIDs.Count(); ci = ci + 1)
        {
            string convID = convertIDs[ci];
            LFPG_FlagBase oldFlag = convertFlags[ci];
            if (!oldFlag)
                continue;

            if (!wantElectric && !DropFlagBattery(oldFlag))
            {
                failed = failed + 1;
                string dropErr = "T3 class swap: battery could not be dropped, flag kept electric: group=";
                dropErr = dropErr + convID;
                LFPG_Log.Error(dropErr);
                continue;
            }

            if (UpgradeFlag(convID, targetClass, oldFlag, true))
                converted = converted + 1;
            else
                failed = failed + 1;
        }

        if (converted > 0 || failed > 0)
        {
            string convMsg = "T3 class swap to ";
            convMsg = convMsg + targetClass;
            convMsg = convMsg + ": converted=";
            convMsg = convMsg + converted.ToString();
            convMsg = convMsg + " failed=";
            convMsg = convMsg + failed.ToString();
            LFPG_Log.Info(convMsg);
        }
    }

    // Puts the battery of an electric T3 on the ground next to it, outside the
    // rock pile at the base (DropEntity would leave it at the flag origin,
    // buried in the rocks). True when there is no battery or it is now out of
    // the flag.
    protected bool DropFlagBattery(LFPG_FlagBase flag)
    {
        string batterySlotName = "LFPG_FlagBattery";
        EntityAI battery = flag.FindAttachmentBySlotName(batterySlotName);
        if (!battery)
            return true;

        vector groundMat[4];
        flag.GetTransform(groundMat);
        vector groundPos = flag.GetPosition() + flag.GetDirection() * LFPG_FLAG_BATTERY_DROP_DIST;
        groundPos[1] = GetGame().SurfaceY(groundPos[0], groundPos[2]);
        groundMat[3] = groundPos;

        InventoryLocation src = new InventoryLocation();
        InventoryLocation dst = new InventoryLocation();
        bool moved = false;
        if (battery.GetInventory().GetCurrentInventoryLocation(src))
        {
            dst.SetGround(battery, groundMat);
            moved = flag.ServerTakeToDst(src, dst);
        }
        if (!moved)
        {
            // Fallback: plain drop at the flag origin.
            if (!flag.GetInventory().DropEntity(InventoryMode.SERVER, flag, battery))
                return false;
        }

        return (flag.FindAttachmentBySlotName(batterySlotName) == null);
    }

    // ========================================================================
    // NAME VALIDATION
    // ========================================================================
    static string GroupNameKey(string name)
    {
        name.TrimInPlace();
        name.ToLower();
        return name;
    }

    int ValidateGroupName(string name)
    {
        name.TrimInPlace();
        int nameLen = name.Length();
        if (nameLen < m_Config.m_GroupNameMinLength)
            return LFPG_NAME_TOO_SHORT;

        if (nameLen > m_Config.m_GroupNameMaxLength)
            return LFPG_NAME_TOO_LONG;

        // Check caracteres permitidos
        int i;
        for (i = 0; i < nameLen; i = i + 1)
        {
            string ch = name[i];
            int charIdx = LFPG_NAME_ALLOWED_CHARS.IndexOf(ch);
            if (charIdx < 0)
                return LFPG_NAME_INVALID_CHARS;
        }

        // Check nombre duplicado - O(1) via map
        if (m_GroupNames.Contains(GroupNameKey(name)))
            return LFPG_NAME_TAKEN;

        return LFPG_NAME_OK;
    }

    // ========================================================================
    // RPC RATE LIMITING - Anti-spam
    // FIX M-2: Throttle configurable via m_Config.m_RpcThrottleMs
    // ========================================================================
    // AUDIT #10 L1-F07/L3-F08: cubo por (UID, tipo de RPC). Antes un unico
    // cubo por UID: un REQUEST_GROUP_DATA automatico (panel/hologram) se comia
    // el Kick/Leave/Transfer/SetName del usuario dentro de la misma ventana.
    protected bool IsRPCThrottled(string playerUID, int rpcType)
    {
        int now = GetGame().GetTime();
        int throttleMs = 500;
        if (m_Config && m_Config.m_RpcThrottleMs > 0)
            throttleMs = m_Config.m_RpcThrottleMs;

        string key = playerUID;
        key = key + ":";
        key = key + rpcType.ToString();

        if (m_RPCThrottle.Contains(key))
        {
            int lastTime = m_RPCThrottle.Get(key);
            int diff = now - lastTime;
            if (diff < throttleMs)
                return true;
        }
        m_RPCThrottle.Set(key, now);
        PruneRPCThrottle(now, throttleMs);
        return false;
    }

    // Poda acotada: con clave por tipo el mapa crece mas rapido; se limpian
    // entradas caducadas solo al superar el umbral (coste amortizado).
    protected void PruneRPCThrottle(int now, int throttleMs)
    {
        if (m_RPCThrottle.Count() <= 512)
            return;

        array<string> stale = new array<string>;
        int count = m_RPCThrottle.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            int t = m_RPCThrottle.GetElement(i);
            if (now - t >= throttleMs)
                stale.Insert(m_RPCThrottle.GetKey(i));
        }
        int s;
        for (s = 0; s < stale.Count(); s = s + 1)
        {
            m_RPCThrottle.Remove(stale[s]);
        }
    }

    // Respuesta de rechazo solo para RPCs iniciados por el usuario; los
    // automaticos (REQUEST_GROUP_DATA) siguen descartandose en silencio.
    protected void NotifyRPCThrottled(PlayerIdentity sender, int rpcType)
    {
        bool userRpc = false;
        if (rpcType == LFPG_RPC_C2S_REQUEST_LEAVE)
            userRpc = true;
        else if (rpcType == LFPG_RPC_C2S_REQUEST_KICK)
            userRpc = true;
        else if (rpcType == LFPG_RPC_C2S_REQUEST_TRANSFER)
            userRpc = true;
        else if (rpcType == LFPG_RPC_C2S_SET_GROUP_NAME)
            userRpc = true;
        else if (rpcType == LFPG_RPC_C2S_SET_PANEL_NAME)
            userRpc = true;
        else if (rpcType == LFPG_RPC_C2S_GRANT_ADMIN)
            userRpc = true;
        else if (rpcType == LFPG_RPC_C2S_REVOKE_ADMIN)
            userRpc = true;

        if (!userRpc)
            return;

        PlayerBase pb = PlayerBase.Cast(sender.GetPlayer());
        SendErrorToPlayer(sender, pb, "#STR_LFPG_ERR_RPC_THROTTLED");
    }

    // ========================================================================
    // FIX C-7, G-15: Validacion de propiedad + distancia para RPCs in-situ
    // ========================================================================
    protected bool ValidateSenderOwnsFlag(PlayerIdentity sender, LFPG_FlagBase flag)
    {
        if (!sender || !flag)
            return false;
        string senderUID = sender.GetPlainId();
        string senderGroup = GetPlayerGroupID(senderUID);
        if (senderGroup == "")
            return false;
        if (flag.GetGroupID() != senderGroup)
            return false;
        return true;
    }

    protected bool IsSenderNearFlag(PlayerIdentity sender, LFPG_FlagBase flag, float maxDist)
    {
        if (!sender || !flag)
            return false;
        Man man = sender.GetPlayer();
        if (!man)
            return false;
        float distSq = vector.DistanceSq(man.GetPosition(), flag.GetPosition());
        return (distSq <= maxDist * maxDist);
    }

    // ========================================================================
    // CREATE_GROUP, REQUEST_JOIN, START_INVITE and DESTROY_FLAG are unused.
    // Enum values stay so older clients do not shift the id space.
    protected bool IsRetiredClientRpc(int rpc_type)
    {
        if (rpc_type == LFPG_RPC_C2S_CREATE_GROUP)
            return true;
        if (rpc_type == LFPG_RPC_C2S_REQUEST_JOIN)
            return true;
        if (rpc_type == LFPG_RPC_C2S_START_INVITE)
            return true;
        if (rpc_type == LFPG_RPC_C2S_DESTROY_FLAG)
            return true;
        return false;
    }

    // RPC HANDLER - Server-side dispatcher
    // ========================================================================
    void HandleRPC(PlayerIdentity sender, int rpc_type, ParamsReadContext ctx, LFPG_FlagBase flag)
    {
        if (!sender)
            return;

        string senderUID = sender.GetPlainId();
        string senderName = sender.GetName();

        // Rate limiting (por tipo de RPC; rechazo visible para RPCs de usuario)
        if (IsRPCThrottled(senderUID, rpc_type))
        {
            NotifyRPCThrottled(sender, rpc_type);
            return;
        }

        if (IsRetiredClientRpc(rpc_type))
        {
            if (!m_LoggedRetiredRpc)
            {
                m_LoggedRetiredRpc = true;
                LFPG_Log.Debug("Ignored a retired client RPC");
            }
            return;
        }

        if (!CanMutateGroups() && rpc_type != LFPG_RPC_C2S_REQUEST_GROUP_DATA)
        {
            SendGroupsUnavailable(PlayerBase.Cast(sender.GetPlayer()));
            return;
        }

        m_EventActor = senderUID;
        if (rpc_type == LFPG_RPC_C2S_SET_GROUP_NAME)
        {
            HandleSetGroupName(sender, ctx, flag);
        }
        else if (rpc_type == LFPG_RPC_C2S_SET_PANEL_NAME)
        {
            HandleSetGroupName(sender, ctx, null, true);
        }
        else if (rpc_type == LFPG_RPC_C2S_REQUEST_LEAVE)
        {
            HandleRequestLeave(sender, ctx, flag);
        }
        else if (rpc_type == LFPG_RPC_C2S_REQUEST_KICK)
        {
            HandleRequestKick(sender, ctx, flag);
        }
        else if (rpc_type == LFPG_RPC_C2S_REQUEST_TRANSFER)
        {
            HandleRequestTransfer(sender, ctx, flag);
        }
        else if (rpc_type == LFPG_RPC_C2S_GRANT_ADMIN)
        {
            HandleRequestSetAdmin(sender, ctx, true);
        }
        else if (rpc_type == LFPG_RPC_C2S_REVOKE_ADMIN)
        {
            HandleRequestSetAdmin(sender, ctx, false);
        }
        else if (rpc_type == LFPG_RPC_C2S_REQUEST_GROUP_DATA)
        {
            HandleRequestGroupData(sender, ctx, flag);
        }
        m_EventActor = "";
    }

    // ========================================================================
    // RPC HANDLERS - Individual operations
    // ========================================================================

    protected void HandleSetGroupName(PlayerIdentity sender, ParamsReadContext ctx, LFPG_FlagBase flag, bool fromPanel = false)
    {
        string senderUID = sender.GetPlainId();

        string newName = "";
        if (!ctx.Read(newName))
            return;
        newName.TrimInPlace();

        string requestedGroupID = "";
        if (fromPanel)
        {
            // Nonempty trailing identity also rejects truncated native payloads.
            if (!ctx.Read(requestedGroupID))
                return;
            if (requestedGroupID == "")
                return;
        }

        string groupID = GetPlayerGroupID(senderUID);
        if (groupID == "")
            return;
        if (fromPanel && requestedGroupID != groupID)
            return;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return;

        // Solo el lider o un admin pueden renombrar (el lider conserva la
        // prioridad; el admin tiene los poderes del lider salvo los reservados).
        if (!group.IsLeader(senderUID) && !group.IsAdmin(senderUID))
            return;

        // A real name is final. The dialog is only offered while the name is still #TEMP#.
        // The leader and an admin can have the dialog open at once: the second request
        // gets OK so its dialog closes; the group sync shows the name already chosen.
        if (!IsTempGroupName(group.m_GroupName))
        {
            SendNameResult(sender, flag, LFPG_NAME_OK);
            return;
        }

        // Validar nombre
        int result = ValidateGroupName(newName);
        if (result != LFPG_NAME_OK)
        {
            SendNameResult(sender, flag, result);
            return;
        }

        // Quitar nombre viejo del set (si no era temporal — los temp nunca entraron)
        if (!IsTempGroupName(group.m_GroupName) && m_GroupNames.Contains(GroupNameKey(group.m_GroupName)))
        {
            m_GroupNames.Remove(GroupNameKey(group.m_GroupName));
        }

        // Asignar nuevo nombre (el nombre validado no puede ser temp — LFPG_NAME_ALLOWED_CHARS no incluye '#')
        group.m_GroupName = newName;
        m_GroupNames.Set(GroupNameKey(newName), true);

        // El renombrado se guarda en el siguiente guardado agrupado (SG-25),
        // no al tick de validacion (hasta m_ValidationTickSeconds).
        RequestSave();

        SendNameResult(sender, flag, LFPG_NAME_OK);
        // Notificar a todos con sync completo (nombre cambio)
        SendGroupSyncUpdateToMembers(group, LFPG_SYNC_COUNT_CHANGED);

        if (m_EventLog)
            m_EventLog.RecordGroupRenamed(groupID, senderUID, newName);
    }

    protected void HandleRequestLeave(PlayerIdentity sender, ParamsReadContext ctx, LFPG_FlagBase flag)
    {
        string senderUID = sender.GetPlainId();
        string groupID = GetPlayerGroupID(senderUID);
        if (groupID == "")
            return;

        RemoveMember(groupID, senderUID);
    }

    protected void HandleRequestKick(PlayerIdentity sender, ParamsReadContext ctx, LFPG_FlagBase flag)
    {
        string senderUID = sender.GetPlainId();
        string groupID = GetPlayerGroupID(senderUID);
        if (groupID == "")
            return;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return;

        bool senderIsLeader = group.IsLeader(senderUID);
        if (!senderIsLeader && !group.IsAdmin(senderUID))
            return;

        string targetUID = "";
        if (!ctx.Read(targetUID))
            return;
        if (targetUID == "")
            return;

        // No puedes kickearte a ti mismo
        if (targetUID == senderUID)
            return;

        if (!group.IsMember(targetUID))
            return;

        // Un admin puede echar a otro admin, pero nadie echa al lider.
        if (group.IsLeader(targetUID))
            return;

        RemoveMember(groupID, targetUID);
    }

    // Dar o quitar admin. Solo el lider del grupo; fail-closed en todo lo demas.
    protected void HandleRequestSetAdmin(PlayerIdentity sender, ParamsReadContext ctx, bool admin)
    {
        string senderUID = sender.GetPlainId();
        if (senderUID == "")
            return;
        string groupID = GetPlayerGroupID(senderUID);
        if (groupID == "")
            return;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group || !group.IsLeader(senderUID))
            return;

        string targetUID = "";
        if (!ctx.Read(targetUID))
            return;
        if (targetUID == "" || targetUID == senderUID)
            return;
        if (!group.IsMember(targetUID))
            return;
        if (group.IsLeader(targetUID))
            return;

        int targetIdx = group.FindMemberIndex(targetUID);
        if (targetIdx < 0)
            return;
        LFPG_MemberData member = group.m_Members[targetIdx];
        if (!member)
            return;
        if (member.m_IsAdmin == admin)
            return;

        member.m_IsAdmin = admin;
        RequestSave();
        SendGroupSyncUpdateToMembers(group, LFPG_SYNC_ADMIN_CHANGED);
    }

    protected void HandleRequestTransfer(PlayerIdentity sender, ParamsReadContext ctx, LFPG_FlagBase flag)
    {
        string senderUID = sender.GetPlainId();
        string groupID = GetPlayerGroupID(senderUID);
        if (groupID == "")
            return;

        string targetUID = "";
        if (!ctx.Read(targetUID))
            return;

        TransferLeadership(groupID, senderUID, targetUID);
    }

    protected void HandleRequestGroupData(PlayerIdentity sender, ParamsReadContext ctx, LFPG_FlagBase flag)
    {
        string senderUID = sender.GetPlainId();
        SendPlacementRules(GetPlayerByUID(senderUID));
        string groupID = GetPlayerGroupID(senderUID);
        if (groupID == "")
            return;

        // SG-24 (#20): the RPC may arrive through any flag, including a foreign
        // one. Never trust it: always resolve the sender's own group flag
        // (null outside the bubble; the sync then falls back to the saved position).
        flag = GetGroupFlag(groupID);

        // Resolver player como fallback de rpcTarget cuando flag no esta disponible
        // (fuera de network bubble o aun no cargada tras restart)
        // AUDIT #10 L1-F01: PlayerBase primero (llega a cualquier distancia);
        // la flag solo como fallback si el PlayerBase no se resuelve.
        PlayerBase senderPlayer = GetPlayerByUID(senderUID);
        Object sendVia = senderPlayer;
        if (!sendVia)
        {
            sendVia = flag;
        }

        if (!sendVia)
            return;

        SendGroupSyncFull(sender, groupID, flag, sendVia);
    }

    // ========================================================================
    // PLAYER JOIN/LEAVE SERVER - Llamado desde modded PlayerBase
    // ========================================================================
    void OnPlayerJoined(string playerUID, PlayerBase player)
    {
        SendPlacementRules(player);
        if (m_GroupsLoadFailed)
            SendGroupsUnavailable(player);
        if (!HasGroup(playerUID))
            return;

        string groupID = GetPlayerGroupID(playerUID);
        LFPG_FlagBase flag = GetGroupFlag(groupID);

        PlayerIdentity identity = player.GetIdentity();
        if (!identity)
            return;

        // FIX RECONNECT: Enviar FULL sync via PlayerBase (siempre existe en client).
        // LightweightSync no incluye datos de miembros -> lista vacia en UI.
        // PlayerBase como rpcTarget garantiza entrega incluso si flag fuera de network bubble.
        SendGroupSyncFull(identity, groupID, flag, player);

        // Si el grupo tiene nombre temporal y este jugador es lider,
        // re-enviar dialogo de nombre (forzado)
        // Prefijo temporal "#TEMP#" - contiene '#' que no esta en
        // LFPG_NAME_ALLOWED_CHARS, imposible que un jugador lo escriba
        if (m_Groups.Contains(groupID))
        {
            LFPG_GroupData group = m_Groups.Get(groupID);
            if (group && group.IsLeader(playerUID))
            {
                string prefix = "#TEMP#";
                int prefixLen = prefix.Length();
                int nameLen = group.m_GroupName.Length();
                if (nameLen >= prefixLen)
                {
                    string nameStart = group.m_GroupName.Substring(0, prefixLen);
                    if (nameStart == prefix)
                    {
                        if (flag)
                        {
                            SendOpenNameDialog(identity, flag, groupID);
                        }
                    }
                }
            }
        }
    }

    // ========================================================================
    // SEND RPC HELPERS - Server -> Client
    // ========================================================================

    // Independent policy sync also reaches players without a group. Existing
    // group payloads and saved files keep their original wire/storage format.
    void SendPlacementRules(PlayerBase player)
    {
        if (!m_Config || !player || !player.GetIdentity())
            return;
        ScriptRPC rules = new ScriptRPC();
        int count = 0;
        if (m_Config.m_FurnitureExcludedTypes)
            count = m_Config.m_FurnitureExcludedTypes.Count();
        rules.Write(count);
        for (int i = 0; i < count; i = i + 1)
            rules.Write(m_Config.m_FurnitureExcludedTypes[i]);
        int noBaseCount = 0;
        if (m_Config.m_NoBaseRequiredTypes)
            noBaseCount = m_Config.m_NoBaseRequiredTypes.Count();
        rules.Write(noBaseCount);
        for (int n = 0; n < noBaseCount; n = n + 1)
            rules.Write(m_Config.m_NoBaseRequiredTypes[n]);
        int unrestrictedCount = 0;
        if (m_Config.m_UnrestrictedTypes)
            unrestrictedCount = m_Config.m_UnrestrictedTypes.Count();
        rules.Write(unrestrictedCount);
        for (int u = 0; u < unrestrictedCount; u = u + 1)
            rules.Write(m_Config.m_UnrestrictedTypes[u]);
        rules.Write(LFPG_PLACEMENT_RULES_END);
        // Optional suffix, including for players without a group.
        rules.Write(m_Config.EnabledNotifications);
        // Build radius for players without a group.
        rules.Write(m_Config.m_BuildRadiusSq);
        rules.Send(player, LFPG_RPC_S2C_PLACEMENT_RULES, true, player.GetIdentity());
    }

    // rpcTarget: entidad via la que se envia el RPC al cliente.
    // Normalmente es flag (cuando el jugador esta cerca y la flag esta en su network bubble).
    // Para reconnect o RequestGroupData con flag fuera de bubble, pasar PlayerBase.
    void SendGroupSyncFull(PlayerIdentity target, string groupID, LFPG_FlagBase flag, Object rpcTarget)
    {
        if (!target || !rpcTarget)
            return;

        if (!m_Groups.Contains(groupID))
            return;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return;

        ScriptRPC rpc = new ScriptRPC();
        rpc.Write(group.m_GroupID);
        rpc.Write(group.m_GroupName);
        rpc.Write(group.m_LeaderUID);
        rpc.Write(group.m_Tier);
        rpc.Write(group.m_DeployedCount);
        rpc.Write(group.m_GardenPlotCount);

        // Miembros + online status
        int memberCount = group.GetMemberCount();
        rpc.Write(memberCount);

        // Un solo GetPlayers para resolver online status de todos los miembros
        m_PlayerSearchBuffer.Clear();
        GetGame().GetPlayers(m_PlayerSearchBuffer);
        int playerCount = m_PlayerSearchBuffer.Count();

        int i;
        for (i = 0; i < memberCount; i = i + 1)
        {
            LFPG_MemberData member = group.m_Members[i];
            if (member)
            {
                rpc.Write(member.m_PlayerUID);
                rpc.Write(member.m_PlayerName);

                // Check online contra el buffer local
                bool isOnline = false;
                int p;
                for (p = 0; p < playerCount; p = p + 1)
                {
                    Man man = m_PlayerSearchBuffer[p];
                    if (man)
                    {
                        PlayerIdentity pid = man.GetIdentity();
                        if (pid && pid.GetPlainId() == member.m_PlayerUID)
                        {
                            isOnline = true;
                            break;
                        }
                    }
                }
                rpc.Write(isOnline);
                rpc.Write(member.m_IsAdmin);
            }
        }

        // Deploy limit para este tier
        int deployLimit = group.GetDeployLimit(m_Config);
        rpc.Write(deployLimit);

        // Posicion de la bandera (para cache del cliente)
        // Fallback a posicion persistida si flag es null (fuera de network bubble)
        vector flagPos = vector.Zero;
        if (flag)
        {
            flagPos = flag.GetPosition();
        }
        else
        {
            flagPos = group.m_FlagPosition;
        }
        rpc.Write(flagPos);

        // Config values sincronizados (m_Config garantizado por Init)
        rpc.Write(m_Config.m_BuildRadiusSq);
        rpc.Write(m_Config.m_MaxGardenPlotsPerFlag);
        rpc.Write(m_Config.m_MaxGroupSize);

        // Config flags para client
        rpc.Write(m_Config.m_EnablePlots);
        rpc.Write(m_Config.m_EnableGreenhouseAsPlot);

        // Greenhouse whitelist (para hologram client-side)
        int ghCount = 0;
        if (m_Config.m_GreenhouseWhitelist)
        {
            ghCount = m_Config.m_GreenhouseWhitelist.Count();
        }
        rpc.Write(ghCount);
        int gh;
        for (gh = 0; gh < ghCount; gh = gh + 1)
        {
            rpc.Write(m_Config.m_GreenhouseWhitelist[gh]);
        }

        // v3+: NoBaseRequired types (lista A) - placement sin grupo pero no en ajeno
        int nbrCount = 0;
        if (m_Config.m_NoBaseRequiredTypes)
        {
            nbrCount = m_Config.m_NoBaseRequiredTypes.Count();
        }
        rpc.Write(nbrCount);
        int nbrI;
        for (nbrI = 0; nbrI < nbrCount; nbrI = nbrI + 1)
        {
            rpc.Write(m_Config.m_NoBaseRequiredTypes[nbrI]);
        }

        // v3+: Unrestricted types (lista B) - sin restriccion alguna
        int urCount = 0;
        if (m_Config.m_UnrestrictedTypes)
        {
            urCount = m_Config.m_UnrestrictedTypes.Count();
        }
        rpc.Write(urCount);
        int urI;
        for (urI = 0; urI < urCount; urI = urI + 1)
        {
            rpc.Write(m_Config.m_UnrestrictedTypes[urI]);
        }

        // FIX I-9: Truncar a max 32 items y nombres a 32 chars para limitar packet size
        // con grupos grandes. Tooltip muestra lo que quepa; admin puede ajustar deploy limit.
        int deployNameCount = 0;
        if (group.m_DeployedItemNames)
        {
            deployNameCount = group.m_DeployedItemNames.Count();
        }
        if (deployNameCount > 32)
            deployNameCount = 32;
        rpc.Write(deployNameCount);
        int dn;
        for (dn = 0; dn < deployNameCount; dn = dn + 1)
        {
            string dnFull = group.m_DeployedItemNames[dn];
            if (dnFull.Length() > 32)
                dnFull = dnFull.Substring(0, 32);
            rpc.Write(dnFull);
        }

        int gardenNameCount = 0;
        if (group.m_GardenItemNames)
        {
            gardenNameCount = group.m_GardenItemNames.Count();
        }
        if (gardenNameCount > 32)
            gardenNameCount = 32;
        rpc.Write(gardenNameCount);
        int gn;
        for (gn = 0; gn < gardenNameCount; gn = gn + 1)
        {
            string gnFull = group.m_GardenItemNames[gn];
            if (gnFull.Length() > 32)
                gnFull = gnFull.Substring(0, 32);
            rpc.Write(gnFull);
        }

        rpc.Send(rpcTarget, LFPG_RPC_S2C_GROUP_SYNC_FULL, true, target);
    }

    // Lightweight sync unificado - rpcTarget puede ser flag o PlayerBase
    // Usar flag cuando esta en network bubble, PlayerBase para reconnect (siempre disponible)
    void SendLightweightSync(PlayerIdentity target, string groupID, LFPG_FlagBase flag, Object rpcTarget)
    {
        if (!target || !rpcTarget)
            return;

        if (!m_Groups.Contains(groupID))
            return;

        LFPG_GroupData group = m_Groups.Get(groupID);
        if (!group)
            return;

        ScriptRPC rpc = new ScriptRPC();
        WriteLightweightSyncPayload(rpc, group, flag);
        rpc.Send(rpcTarget, LFPG_RPC_S2C_LIGHTWEIGHT_SYNC, true, target);
    }

    // Payload comun del lightweight sync (evita duplicacion)
    protected void WriteLightweightSyncPayload(ScriptRPC rpc, LFPG_GroupData group, LFPG_FlagBase flag)
    {
        rpc.Write(group.m_GroupID);
        rpc.Write(group.m_GroupName);
        rpc.Write(group.m_LeaderUID);
        rpc.Write(group.m_Tier);
        rpc.Write(group.m_DeployedCount);
        rpc.Write(group.GetDeployLimit(m_Config));

        if (flag)
        {
            rpc.Write(flag.GetPosition());
            rpc.Write(flag.ComputeCurrentRaiseProgress());
        }
        else
        {
            // Fallback: usar posicion persistida del grupo cuando la entidad flag
            // aun no ha cargado (e.g., reconnect temprano, flag fuera de network bubble)
            rpc.Write(group.m_FlagPosition);
            rpc.Write(0.0);
        }

        rpc.Write(m_Config.m_BuildRadiusSq);
        rpc.Write(group.m_GardenPlotCount);
        rpc.Write(m_Config.m_MaxGardenPlotsPerFlag);
        rpc.Write(group.GetMemberCount());
        rpc.Write(m_Config.m_MaxGroupSize);
        rpc.Write(m_Config.m_EnablePlots);
    }

    protected void SendGroupSyncUpdateToMembers(LFPG_GroupData group, int updateType)
    {
        if (!group)
            return;

        LFPG_FlagBase flag = GetGroupFlag(group.m_GroupID);

        // SendGroupSyncFull uses m_PlayerSearchBuffer for online status. Keep
        // recipients separate so its nested call cannot invalidate this loop.
        m_SyncRecipientBuffer.Clear();
        GetGame().GetPlayers(m_SyncRecipientBuffer);

        int memberCount = group.m_Members.Count();
        int playerCount = m_SyncRecipientBuffer.Count();
        int i;
        int j;

        for (i = 0; i < memberCount; i = i + 1)
        {
            LFPG_MemberData member = group.m_Members[i];
            if (!member)
                continue;

            for (j = 0; j < playerCount; j = j + 1)
            {
                Man man = m_SyncRecipientBuffer[j];
                if (!man)
                    continue;
                PlayerIdentity identity = man.GetIdentity();
                if (!identity)
                    continue;
                if (identity.GetPlainId() == member.m_PlayerUID)
                {
                    // AUDIT #10 L1-F01: siempre via PlayerBase (man). La flag
                    // solo llega a clientes dentro de su network bubble; un
                    // miembro lejos perdia altas/bajas/lider/tier.
                    Object syncTarget = man;
                    SendGroupSyncFull(identity, group.m_GroupID, flag, syncTarget);
                    break;
                }
            }
        }
    }

    // FIX C: Enviar lightweight sync de counters a todos los miembros online
    // Llamado tras cada Increment/Decrement de deploy o garden counters
    // Usa lightweight sync (mas ligero que full sync, no incluye lista de miembros)
    protected void SendCounterSyncToMembers(LFPG_GroupData group)
    {
        if (!group)
            return;

        LFPG_FlagBase flag = GetGroupFlag(group.m_GroupID);

        m_PlayerSearchBuffer.Clear();
        GetGame().GetPlayers(m_PlayerSearchBuffer);

        int memberCount = group.m_Members.Count();
        int playerCount = m_PlayerSearchBuffer.Count();
        int i;
        int j;

        for (i = 0; i < memberCount; i = i + 1)
        {
            LFPG_MemberData member = group.m_Members[i];
            if (!member)
                continue;

            for (j = 0; j < playerCount; j = j + 1)
            {
                Man man = m_PlayerSearchBuffer[j];
                if (!man)
                    continue;
                PlayerIdentity identity = man.GetIdentity();
                if (!identity)
                    continue;
                if (identity.GetPlainId() == member.m_PlayerUID)
                {
                    // AUDIT #10 L1-F01: siempre via PlayerBase (ver arriba)
                    Object syncTarget = man;
                    SendLightweightSync(identity, group.m_GroupID, flag, syncTarget);
                    break;
                }
            }
        }
    }

    protected void SendGroupDissolved(string playerUID, string groupID)
    {
        PlayerBase player = GetPlayerByUID(playerUID);
        if (!player)
            return;

        PlayerIdentity identity = player.GetIdentity();
        if (!identity)
            return;

        // Enviar via PlayerBase (siempre existe en client)
        // La flag puede estar siendo destruida o fuera del network bubble
        ScriptRPC rpc = new ScriptRPC();
        rpc.Write(groupID);
        rpc.Send(player, LFPG_RPC_S2C_GROUP_DISSOLVED, true, identity);
    }

    void SendOpenNameDialog(PlayerIdentity target, LFPG_FlagBase flag, string groupID)
    {
        if (!target || !flag)
            return;

        ScriptRPC rpc = new ScriptRPC();
        rpc.Write(groupID);
        rpc.Send(flag, LFPG_RPC_S2C_OPEN_NAME_DIALOG, true, target);
    }

    protected void SendNameResult(PlayerIdentity target, LFPG_FlagBase flag, int result)
    {
        if (!target)
            return;

        ScriptRPC rpc = new ScriptRPC();
        rpc.Write(result);
        if (flag)
        {
            rpc.Send(flag, LFPG_RPC_S2C_NAME_RESULT, true, target);
            return;
        }

        PlayerBase player = GetPlayerByUID(target.GetPlainId());
        string groupID = GetPlayerGroupID(target.GetPlainId());
        if (!player || groupID == "")
            return;
        rpc.Write(groupID);
        rpc.Send(player, LFPG_RPC_S2C_PANEL_NAME_RESULT, true, target);
    }

    // FIX AUDIT: Helper para enviar error via PlayerBase (siempre disponible)
    void SendErrorToPlayer(PlayerIdentity target, PlayerBase player, string msg)
    {
        if (!target || !player)
            return;

        ScriptRPC rpc = new ScriptRPC();
        rpc.Write(msg);
        // An action can fail before the delayed join sync reaches this player.
        if (m_Config)
            rpc.Write(m_Config.EnabledNotifications);
        rpc.Send(player, LFPG_RPC_S2C_ERROR_MSG, true, target);
    }

    // ========================================================================
    // UTILITY
    // ========================================================================

    protected PlayerBase GetPlayerByUID(string uid)
    {
        // FIX H5: Reutilizar buffer en vez de new array
        m_PlayerSearchBuffer.Clear();
        GetGame().GetPlayers(m_PlayerSearchBuffer);
        int i;
        int count = m_PlayerSearchBuffer.Count();
        for (i = 0; i < count; i = i + 1)
        {
            Man man = m_PlayerSearchBuffer[i];
            if (!man)
                continue;
            PlayerIdentity identity = man.GetIdentity();
            if (!identity)
                continue;
            if (identity.GetPlainId() == uid)
            {
                return PlayerBase.Cast(man);
            }
        }
        return null;
    }

    // FIX G-5: Destruir TODOS los deployables del grupo (BBB + GardenPlot + tracked items)
    // Selection uses nearby entities and the flag position cache, not the deploy tracker.
    protected void DestroyDeployedObjects(LFPG_GroupData group)
    {
        LFPG_FlagBase flag = GetGroupFlag(group.m_GroupID);
        if (!flag)
            return;

        vector pos = flag.GetPosition();
        float radius = m_Config.m_BuildRadiusMeters;
        string ownerGroupID = group.m_GroupID;

        m_RecalObjectBuffer.Clear();
        m_RecalCargoBuffer.Clear();
        GetGame().GetObjectsAtPosition(pos, radius, m_RecalObjectBuffer, m_RecalCargoBuffer);

        int i;
        int count = m_RecalObjectBuffer.Count();
        for (i = 0; i < count; i = i + 1)
        {
            Object obj = m_RecalObjectBuffer[i];
            if (!obj)
                continue;

            EntityAI ent = EntityAI.Cast(obj);
            if (!ent)
                continue;

            // Excluir flags y items en listas A/B (no estan atados al territorio)
            if (ent.IsKindOf("LFPG_FlagBase"))
                continue;
            if (m_Config && (m_Config.IsNoBaseRequired(ent) || m_Config.IsUnrestricted(ent)))
                continue;

            // Verificar que pertenece a ESTE grupo (evita danyo colateral con bases cercanas).
            string objOwner = FindGroupIDAtPosition(ent.GetPosition());
            if (objOwner != ownerGroupID)
                continue;

            // BBB: paredes, torres, shelters
            if (BaseBuildingBase.Cast(obj))
            {
                GetGame().ObjectDelete(obj);
                continue;
            }

            // GardenPlot y derivados
            if (GardenPlot.Cast(obj))
            {
                GetGame().ObjectDelete(obj);
                continue;
            }

            // Items deployables (barrels, crates, mod storages)
            ItemBase ib = ItemBase.Cast(obj);
            if (ib && ib.IsDeployable())
            {
                // Doble check exclusions para no borrar items vanilla no-muebles
                if (LFPG_IsExcludedFromDeploy(ent))
                    continue;
                if (m_Config && m_Config.IsTypeExcludedFromFurniture(ent))
                    continue;
                GetGame().ObjectDelete(obj);
            }
        }
    }

    // ========================================================================
    // PERSISTENCE - recoverable JSON replacement (not atomic)
    // ========================================================================
    // AUDIT #10 L1-F06 / L3-F03: lectura verificada de un fichero de grupos.
    // true solo si deserializa y su version es soportada; groupCount = grupos.
    // Un fichero valido con 0 grupos es legitimo (se disolvio el ultimo).
    // Validate the entire staged file before installing a single group/index.
    protected bool ValidateGroupsData(LFPG_GroupsFileData data)
    {
        if (!data || !data.m_Groups || data.m_Version != LFPG_GROUPS_FILE_VERSION)
            return false;

        map<string, bool> groupIDs = new map<string, bool>;
        map<string, bool> memberUIDs = new map<string, bool>;
        int i;
        int j;
        for (i = 0; i < data.m_Groups.Count(); i = i + 1)
        {
            LFPG_GroupData record = data.m_Groups[i];
            if (!record || record.m_GroupID == "" || record.m_LeaderUID == "")
                return false;
            if (!record.m_Members || record.m_Members.Count() == 0)
                return false;
            if (groupIDs.Contains(record.m_GroupID))
                return false;
            groupIDs.Set(record.m_GroupID, true);
            bool leaderPresent = false;
            for (j = 0; j < record.m_Members.Count(); j = j + 1)
            {
                LFPG_MemberData recordMember = record.m_Members[j];
                if (!recordMember || recordMember.m_PlayerUID == "")
                    return false;
                if (memberUIDs.Contains(recordMember.m_PlayerUID))
                    return false;
                memberUIDs.Set(recordMember.m_PlayerUID, true);
                if (recordMember.m_PlayerUID == record.m_LeaderUID)
                    leaderPresent = true;
            }
            if (!leaderPresent)
                return false;
        }
        return true;
    }

    protected bool ReadGroupsFile(string path, out int groupCount)
    {
        groupCount = 0;
        LFPG_GroupsFileData probe = new LFPG_GroupsFileData();
        string probeErr = "";
        if (!LFPG_GroupsStorage.LoadFile(path, probe, probeErr))
            return false;
        if (!ValidateGroupsData(probe))
            return false;
        groupCount = probe.m_Groups.Count();
        return true;
    }

    // True when the file holds exactly this text. An empty text never matches.
    protected bool FileHasText(string path, string expected)
    {
        if (expected == "")
            return false;
        string text;
        if (!LFPG_GroupsStorage.ReadText(path, text))
            return false;
        return text == expected;
    }

    protected bool IsFutureGroupsFile(string path)
    {
        return LFPG_GroupsStorage.ReadVersion(path) > LFPG_GroupsStorage.FILE_VERSION;
    }

    protected bool HasStoredGroups()
    {
        string path = LFPG_TerritoryConfig.GetGroupsPath();
        return FileExist(path) || FileExist(path + ".tmp") || FileExist(path + ".bak") || FileExist(path + ".bak2");
    }

    protected void LoadWorldStorage()
    {
        string dir = LFPG_TerritoryConfig.GetStorageDir();
        if (!FileExist(dir))
            MakeDirectory(dir);

        // A failed/interrupted copy cannot be mistaken for an empty save or a
        // complete backup set. Never try to write back to the profile instead.
        if (!FileExist(dir) || FileExist(dir + "/migration.pending"))
        {
            m_GroupsLoadFailed = true;
            LFPG_Log.Error("Storage unavailable or migration incomplete in " + dir + ". READ ONLY. Check this save before restarting.");
            return;
        }
        // Before anything reads, moves or writes the files of this save.
        LFPG_UpdateBackup.BackupWorld();
        if (!HasStoredGroups() && !ImportMatchingProfile(dir))
        {
            m_GroupsLoadFailed = true;
            LFPG_Log.Error("Legacy migration refused or incomplete. READ ONLY. Check groups and flags for this save. Original profile retained.");
            return;
        }
        if (!PrepareGroupsFiles())
        {
            m_GroupsLoadFailed = true;
            LFPG_Log.Error("Init: groups recovery refused. READ ONLY; candidates retained.");
            return;
        }
        LFPG_Log.Info("World data: " + dir);
        LoadGroups();
        if (!m_GroupsLoadFailed && m_Config.m_OverrideVehicleLifetime)
            m_VehicleProtection.Load();
    }

    // The old profile has no save identity. Match each group within one metre.
    // Require a bijection with restored flags, including their saved position.
    // An empty world, a partial match or a duplicate owner is never evidence.
    protected bool MatchesRestoredFlags(string path)
    {
        LFPG_GroupsFileData data;
        string error;
        if (!LFPG_GroupsStorage.LoadFile(path, data, error) || !ValidateGroupsData(data))
            return false;
        int n = data.m_Groups.Count();
        if (n == 0 || n != m_PendingFlags.Count())
            return false;
        map<string, LFPG_FlagBase> restored = new map<string, LFPG_FlagBase>;
        int i;
        for (i = 0; i < n; i = i + 1)
        {
            LFPG_FlagBase flag = m_PendingFlags[i];
            if (!flag || flag.GetGroupID() == "" || restored.Contains(flag.GetGroupID()))
                return false;
            restored.Set(flag.GetGroupID(), flag);
        }
        for (i = 0; i < n; i = i + 1)
        {
            LFPG_GroupData group = data.m_Groups[i];
            LFPG_FlagBase matchedFlag = restored.Get(group.m_GroupID);
            vector anchor = group.m_FlagPosition;
            if (!matchedFlag || (anchor[0] == 0.0 && anchor[2] == 0.0))
                return false;
            if (!(vector.DistanceSq(anchor, matchedFlag.GetPosition()) <= 1.0))
                return false;
        }
        return true;
    }

    protected bool WriteMigrationMarker(string path)
    {
        if (FileExist(path))
            return false;
        FileHandle handle = OpenFile(path, FileMode.WRITE);
        if (!handle)
            return false;
        FPrint(handle, "SimpleGroup");
        CloseFile(handle);
        string text;
        return LFPG_GroupsStorage.ReadText(path, text) && text == "SimpleGroup";
    }

    protected bool ImportMatchingProfile(string dir)
    {
        if (m_PendingFlags.Count() == 0)
            return true;

        string oldDir = LFPG_TerritoryConfig.GetConfigDir();
        string done = oldDir + "/storage-migrated";
        if (FileExist(done) || FileExist(dir + "/groups.json.corrupt") || FileExist(dir + "/vehicles.json.corrupt"))
            return false;

        // Only import an unambiguous primary. Backups and an interrupted
        // save may be older than the last membership change.
        string primary = oldDir + "/groups.json";
        if (!MatchesRestoredFlags(primary))
            return false;
        if (IsFutureGroupsFile(primary + ".tmp") || IsFutureGroupsFile(primary + ".bak") || IsFutureGroupsFile(primary + ".bak2"))
            return false;

        array<string> files = {"groups.json", "groups.json.tmp", "groups.json.bak", "groups.json.bak2", "groups.json.bakslot", "vehicles.json", "vehicles.json.tmp", "vehicles.json.bak"};
        int i;
        for (i = 0; i < files.Count(); i = i + 1)
        {
            if (FileExist(dir + "/" + files[i]))
                return false;
        }
        string pending = dir + "/migration.pending";
        if (!WriteMigrationMarker(pending))
            return false;

        // Copy only, with read-back. The profile marker survives rotation of
        // storage_N. A failed operation leaves the guard in the affected save.
        for (i = 0; i < files.Count(); i = i + 1)
        {
            string fromPath = oldDir + "/" + files[i];
            string toPath = dir + "/" + files[i];
            if (!FileExist(fromPath))
                continue;
            if (FileExist(toPath) || !CopyFile(fromPath, toPath) || !LFPG_GroupsStorage.FilesEqual(fromPath, toPath))
                return false;
        }
        if (!MatchesRestoredFlags(LFPG_TerritoryConfig.GetGroupsPath()) || !WriteMigrationMarker(done))
            return false;
        if (!DeleteFile(pending))
            return false;
        LFPG_Log.Info("Imported matching groups and vehicle files into " + dir + ". Original profile retained.");
        return true;
    }

    protected bool PrepareGroupsFiles()
    {
        string finalPath = LFPG_TerritoryConfig.GetGroupsPath();
        string tmpPath = LFPG_TerritoryConfig.GetGroupsTmpPath();
        string bakPath = LFPG_TerritoryConfig.GetGroupsBackupPath();
        string bak2Path = LFPG_TerritoryConfig.GetGroupsBackup2Path();
        m_LastBackupSlot = ReadBackupSlotMarker();
        if (IsFutureGroupsFile(finalPath) || IsFutureGroupsFile(tmpPath) || IsFutureGroupsFile(bakPath) || IsFutureGroupsFile(bak2Path))
            return false;
        int count;
        // SG-05 (#20): a final that does not verify (copy cut short) is recovered
        // only from a tmp that verifies on its own: the final goes aside as
        // .corrupt and the tmp branch below promotes the tmp. Without a verified
        // tmp the server stays read-only for the administrator, as before.
        if (FileExist(finalPath) && !ReadGroupsFile(finalPath, count))
        {
            if (!FileExist(tmpPath) || !ReadGroupsFile(tmpPath, count))
                return false;
            if (!MoveAside(finalPath, ".corrupt"))
                return false;
            LFPG_Log.Error("groups.json did not verify; kept as groups.json.corrupt. Recovering from the verified groups.json.tmp.");
        }
        if (FileExist(finalPath))
        {
            // Final wins; preserve an interrupted/unused tmp, even if truncated.
            if (FileExist(tmpPath))
            {
                WarnIfDiscardingNewerTmp(tmpPath, finalPath);
                if (!MoveAside(tmpPath, ".discarded"))
                    return false;
            }
            bool validBak = FileExist(bakPath);
            if (validBak && !ReadGroupsFile(bakPath, count))
            {
                if (!MoveAside(bakPath, ".corrupt"))
                    return false;
                validBak = false;
            }
            bool validBak2 = FileExist(bak2Path);
            if (validBak2 && !ReadGroupsFile(bak2Path, count))
            {
                if (!MoveAside(bak2Path, ".corrupt"))
                    return false;
                validBak2 = false;
            }
            // The first save after recovery creates a final without rotating.
            // On restart the marker can still point away from the only good copy.
            if (validBak && !validBak2)
                m_LastBackupSlot = 1;
            else if (validBak2 && !validBak)
                m_LastBackupSlot = 2;
            return true;
        }
        if (FileExist(tmpPath))
        {
            if (!ReadGroupsFile(tmpPath, count))
            {
                if (!MoveAside(tmpPath, ".discarded"))
                    return false;
            }
            else
            {
                LFPG_GroupsFileData recovered;
                string error;
                if (!LFPG_GroupsStorage.LoadFile(tmpPath, recovered, error))
                    return false;
                if (!CopyFile(tmpPath, finalPath) || !GroupsFileMatches(finalPath, recovered))
                    return false;
                // Failure to remove tmp is recoverable: next boot final still wins.
                DeleteFile(tmpPath);
                // Keep a verified backup cold if possible. None is required:
                // the promoted final has already verified.
                PreferVerifiedBackup();
                return true;
            }
        }
        return PreferVerifiedBackup();
    }

    protected void RememberBackupSlot(string path)
    {
        m_LastBackupSlot = 1;
        if (path == LFPG_TerritoryConfig.GetGroupsBackup2Path())
            m_LastBackupSlot = 2;
    }

    // Without a final or tmp, refuse only if backups exist but none verify.
    protected bool PreferVerifiedBackup()
    {
        int count;
        array<string> backups = BackupPathsNewestFirst();
        if (backups.Count() == 0)
            return true;
        for (int b = 0; b < backups.Count(); b = b + 1)
        {
            if (ReadGroupsFile(backups[b], count))
            {
                RememberBackupSlot(backups[b]);
                return true;
            }
        }
        return false;
    }

    protected int ReadBackupSlotMarker()
    {
        string text;
        if (!LFPG_GroupsStorage.ReadText(LFPG_TerritoryConfig.GetGroupsBackupSlotPath(), text))
            return 0;
        text = text.Trim();
        if (text == "1")
            return 1;
        if (text == "2")
            return 2;
        return 0;
    }

    // A lost or damaged marker only changes which backup is tried first.
    protected void WriteBackupSlotMarker(int slot)
    {
        FileHandle handle = OpenFile(LFPG_TerritoryConfig.GetGroupsBackupSlotPath(), FileMode.WRITE);
        if (!handle)
            return;
        FPrint(handle, slot.ToString());
        CloseFile(handle);
    }

    protected string BackupPathForSlot(int slot)
    {
        if (slot == 2)
            return LFPG_TerritoryConfig.GetGroupsBackup2Path();
        return LFPG_TerritoryConfig.GetGroupsBackupPath();
    }

    // Existing backups, preferring the last written or recovered slot.
    protected array<string> BackupPathsNewestFirst()
    {
        array<string> paths = new array<string>;
        int first = 1;
        if (m_LastBackupSlot == 2)
            first = 2;
        int second = 3 - first;
        string firstPath = BackupPathForSlot(first);
        string secondPath = BackupPathForSlot(second);
        if (FileExist(firstPath))
            paths.Insert(firstPath);
        if (FileExist(secondPath))
            paths.Insert(secondPath);
        return paths;
    }

    // F2 (#20): a valid tmp that differs from the final means the last promotion
    // failed (final locked or read-only) and that session's work is being set
    // aside. Say so; an unreadable tmp is an ordinary interrupted write.
    protected void WarnIfDiscardingNewerTmp(string tmpPath, string finalPath)
    {
        LFPG_GroupsFileData tmpData;
        string error = "";
        if (!LFPG_GroupsStorage.LoadFile(tmpPath, tmpData, error))
            return;
        if (!ValidateGroupsData(tmpData))
            return;
        if (GroupsFileMatches(finalPath, tmpData))
            return;
        string warn = "groups.json.tmp is valid and differs from groups.json: the last save never replaced the final file (locked or read-only?). ";
        warn = warn + "The final file wins; the tmp is kept as groups.json.tmp.discarded for manual recovery.";
        LFPG_Log.Error(warn);
    }

    // Compare the complete persisted payload, including member identities.
    protected bool GroupsFileMatches(string path, LFPG_GroupsFileData expected)
    {
        LFPG_GroupsFileData actual = new LFPG_GroupsFileData();
        string error = "";
        if (!LFPG_GroupsStorage.LoadFile(path, actual, error))
            return false;
        if (!ValidateGroupsData(actual))
            return false;
        string expectedJSON = "";
        string actualJSON = "";
        if (!JsonFileLoader<LFPG_GroupsFileData>.MakeData(expected, expectedJSON, error, false))
            return false;
        if (!JsonFileLoader<LFPG_GroupsFileData>.MakeData(actual, actualJSON, error, false))
            return false;
        return expectedJSON == actualJSON;
    }

    // Aparta un fichero sin destruirlo: copia a path+suffix y solo borra el
    // original si la copia salio bien. Los apartados anteriores se preservan
    // con un sufijo numerico. false = el original sigue en su sitio.
    protected bool MoveAside(string path, string suffix, bool logFailure = true)
    {
        string aside = path + suffix;
        int asideIndex = 0;
        while (FileExist(aside))
        {
            asideIndex = asideIndex + 1;
            aside = path + suffix + "." + asideIndex.ToString();
        }
        if (!CopyFile(path, aside))
        {
            // SG-10 (#20): drop a partial copy so a retry reuses this index
            // instead of leaving one more file behind on every attempt.
            if (FileExist(aside))
                DeleteFile(aside);
            string mvErr = "MoveAside: cannot copy ";
            mvErr = mvErr + path;
            mvErr = mvErr + " to ";
            mvErr = mvErr + aside;
            if (logFailure)
                LFPG_Log.Error(mvErr);
            return false;
        }
        // A source the text reader cannot read (NUL bytes after a power loss)
        // is verified by its byte count instead, so its bytes are preserved and
        // a valid final or backup can still load.
        string sourceText;
        if (LFPG_GroupsStorage.ReadText(path, sourceText))
        {
            if (!LFPG_GroupsStorage.FilesEqual(path, aside))
            {
                DeleteFile(aside);
                return false;
            }
        }
        else
        {
            int sourceBytes = LFPG_GroupsStorage.ReadByteCount(path);
            if (sourceBytes <= 0 || sourceBytes >= LFPG_GroupsStorage.MAX_BYTES)
            {
                DeleteFile(aside);
                return false;
            }
            if (LFPG_GroupsStorage.ReadByteCount(aside) != sourceBytes)
            {
                DeleteFile(aside);
                return false;
            }
        }
        return DeleteFile(path);
    }

    // Unix second at which the group's flag vanishes if nobody raises it again
    // (groups.json m_FlagExpiresAt, SPEC-V2 §4). While raised: the raise time left
    // (tier decay) plus the CE lifetime MaintainRegisteredFlagLifetimes keeps full
    // until it lowers. Lowered: the CE lifetime left. A powered T3 does not decay;
    // it reports as if the power stopped now. The decay clock only runs while the
    // server runs, so downtime moves the real moment later. 0 = no registered flag.
    protected int ComputeFlagExpiresAt(string groupID, int nowUnix)
    {
        LFPG_FlagBase flag;
        if (!m_GroupFlags.Find(groupID, flag))
            return 0;
        if (!flag || !IsOwnedRegisteredFlag(flag))
            return 0;
        float secondsLeft = 0.0;
        float progress = flag.ComputeCurrentRaiseProgress();
        if (progress > 0.0)
        {
            float tierDuration = GetCachedTierDuration(flag.GetTier());
            secondsLeft = progress * tierDuration + LFPG_FlagBase.LFPG_GROUP_FLAG_LIFETIME;
        }
        else
        {
            secondsLeft = flag.GetLifetime();
        }
        if (secondsLeft <= 0.0)
            return 0;
        int left = Math.Floor(secondsLeft);
        return nowUnix + left;
    }

    // True when some group's saved m_FlagExpiresAt is off by an hour or more:
    // a raise, a lowering, power or the end of the decay. The panel rule works
    // in hours (flag_expiry_hours), so a smaller drift does not justify a save.
    protected bool FlagExpiryDrifted()
    {
        int nowUnix = LFPG_EventLog.UnixNow();
        int count = m_Groups.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_GroupData group = m_Groups.GetElement(i);
            if (!group)
                continue;
            int expected = ComputeFlagExpiresAt(group.m_GroupID, nowUnix);
            int drift = expected - group.m_FlagExpiresAt;
            if (drift < 0)
                drift = -drift;
            if (drift >= LFPG_FLAG_EXPIRY_DRIFT_SECONDS)
                return true;
        }
        return false;
    }

    // SG-25: one full save for every change made within LFPG_SAVE_COALESCE_MS.
    // Before, each create, join, leave and dissolve wrote the whole file in the
    // same tick, so a burst of changes stalled the server for the sum of them.
    // The shutdown save (SaveGroupsIfDirty) flushes a pending request.
    void RequestSave()
    {
        if (m_GroupsLoadFailed)
            return;
        MarkDirty();
        if (m_SaveScheduled)
            return;
        m_SaveScheduled = true;
        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(this.FlushRequestedSave, LFPG_SAVE_COALESCE_MS, false);
    }

    void FlushRequestedSave()
    {
        m_SaveScheduled = false;
        if (m_IsShuttingDown)
            return;
        SaveGroupsIfDirty();
    }

    bool SaveGroupsIfDirty()
    {
        if (!m_IsDirty)
            return true;
        return SaveGroups();
    }

    // Every caller goes through here: a failure with a reason becomes one
    // save_failed event (SPEC-V2 §3). Load-failed sessions and saves before the
    // boot audit return false with no reason and no event.
    bool SaveGroups()
    {
        m_LastSaveError = "";
        int perfStart = 0;
        if (m_PerfLog)
            perfStart = TickCount(0);
        bool saved = SaveGroupsImpl();
        if (m_PerfLog)
        {
            string perfSave = "groups=" + m_Groups.Count().ToString();
            if (saved)
                perfSave = perfSave + " ok=1";
            else
                perfSave = perfSave + " ok=0";
            perfSave = perfSave + m_SavePerfParts;
            PerfLine("save", TickCount(perfStart), perfSave);
        }
        if (m_EventLog)
        {
            if (saved)
                m_EventLog.RecordSaveOk();
            else if (m_LastSaveError != "")
                m_EventLog.RecordSaveFailed(m_LastSaveError);
        }
        return saved;
    }

    protected bool SaveFailed(string reason)
    {
        LFPG_Log.Error(reason);
        m_LastSaveError = reason;
        return false;
    }

    protected bool SaveGroupsImpl()
    {
        // Failed-load sessions never write ANY groups file, including .session.
        if (m_GroupsLoadFailed)
            return false;
        m_IsDirty = true;
        m_SavePerfParts = "";
        if (!m_BootAuditDone)
            return false;
        int partStart = 0;
        if (m_PerfLog)
            partStart = TickCount(0);
        LFPG_GroupsFileData fileData = new LFPG_GroupsFileData();
        fileData.m_Version = LFPG_GROUPS_FILE_VERSION;
        fileData.m_Groups = new array<ref LFPG_GroupData>;

        // Copiar grupos al array
        int i;
        int count = m_Groups.Count();
        int nowUnix = LFPG_EventLog.UnixNow();
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_GroupData group = m_Groups.GetElement(i);
            if (group)
            {
                group.m_FlagExpiresAt = ComputeFlagExpiresAt(group.m_GroupID, nowUnix);
                fileData.m_Groups.Insert(group);
            }
        }

        if (!ValidateGroupsData(fileData))
        {
            return SaveFailed("SaveGroups: inconsistent in-memory groups; save refused.");
        }

        string tmpPath = LFPG_TerritoryConfig.GetGroupsTmpPath();
        // F1 (#20): write the slot NOT written last, so the other backup stays
        // cold through this save. Unknown (no marker): .bak2, keeping a legacy .bak.
        int backupSlot = 2;
        if (m_LastBackupSlot == 2)
            backupSlot = 1;
        string bakPath = BackupPathForSlot(backupSlot);
        string finalPath = LFPG_TerritoryConfig.GetGroupsPath();

        // The checks below only parse a file whose text changed since this
        // session verified it. Parsing every file on every save, checksum
        // included, was most of the cost of saving.
        string bak1Path = LFPG_TerritoryConfig.GetGroupsBackupPath();
        string bak2Path = LFPG_TerritoryConfig.GetGroupsBackup2Path();
        bool finalKnown = FileHasText(finalPath, m_VerifiedFinalText);
        bool bak1Known = FileHasText(bak1Path, m_VerifiedBak1Text);
        bool bak2Known = FileHasText(bak2Path, m_VerifiedBak2Text);
        bool futureFile = IsFutureGroupsFile(tmpPath);
        if (!finalKnown && IsFutureGroupsFile(finalPath))
            futureFile = true;
        if (!bak1Known && IsFutureGroupsFile(bak1Path))
            futureFile = true;
        if (!bak2Known && IsFutureGroupsFile(bak2Path))
            futureFile = true;
        if (futureFile)
        {
            return SaveFailed("SaveGroups: newer groups format found. Save paused; dirty state retained.");
        }

        int diskCount;
        bool finalInvalid = !finalKnown && FileExist(finalPath) && !ReadGroupsFile(finalPath, diskCount);
        if (finalInvalid && !m_HasVerifiedGroupsTmp)
        {
            return SaveFailed("SaveGroups: final unreadable/invalid. Save paused; dirty state retained.");
        }
        string legacySource = finalPath;
        if (!FileExist(legacySource))
        {
            array<string> legacyBackups = BackupPathsNewestFirst();
            if (legacyBackups.Count() > 0)
                legacySource = legacyBackups[0];
            else
                legacySource = bakPath;
        }
        // A verified pending write already preserved its legacy source before
        // creating tmp. Neither its own partial final nor a backup it failed
        // to rotate may prevent completing it.
        // A known final was written by this session, so it is already v2.
        if (!finalKnown && !finalInvalid && !m_HasVerifiedGroupsTmp && !LFPG_GroupsStorage.PreserveLegacy(legacySource, finalPath + ".pre-v2"))
        {
            return SaveFailed("SaveGroups: cannot preserve v1 migration backup. Save refused.");
        }

        // Finish a previous verified write before reusing tmp. Otherwise a
        // truncated retry could erase the only copy of the most recent state.
        bool retryPending = false;
        LFPG_GroupsFileData pendingData = new LFPG_GroupsFileData();
        string pendingError = "";
        if (FileExist(tmpPath))
        {
            if (LFPG_GroupsStorage.LoadFile(tmpPath, pendingData, pendingError))
            {
                if (ValidateGroupsData(pendingData) && !GroupsFileMatches(finalPath, pendingData))
                {
                    retryPending = true;
                    fileData = pendingData;
                }
            }
        }

        int checkTicks = 0;
        if (m_PerfLog)
        {
            checkTicks = TickCount(partStart);
            partStart = TickCount(0);
        }

        // 1. Serializar a tmp. Si falla, no se toca ni el final ni el bak.
        string saveError = "";
        if (!retryPending && !LFPG_GroupsStorage.SaveFile(tmpPath, fileData, saveError))
        {
            string err1 = "SaveGroups: SaveFile to tmp failed: ";
            err1 = err1 + saveError;
            return SaveFailed(err1);
        }

        int writeTicks = 0;
        if (m_PerfLog)
        {
            writeTicks = TickCount(partStart);
            partStart = TickCount(0);
        }

        // 2. Re-read the complete payload before touching final/backup. This is
        // the one full check of a normal save; the copies made from this file
        // are then compared with its exact text.
        if (!GroupsFileMatches(tmpPath, fileData))
        {
            return SaveFailed("SaveGroups: tmp payload mismatch. Rotation aborted.");
        }
        string tmpText;
        if (!LFPG_GroupsStorage.ReadText(tmpPath, tmpText))
        {
            return SaveFailed("SaveGroups: tmp unreadable after verification. Rotation aborted.");
        }
        m_HasVerifiedGroupsTmp = true;

        int verifyTicks = 0;
        if (m_PerfLog)
        {
            verifyTicks = TickCount(partStart);
            partStart = TickCount(0);
        }

        // 3. Rotate only a verified final. Backup failure must not freeze saves.
        // An invalid final is moved aside without rotating the backup.
        if (FileExist(finalPath))
        {
            string previousText = m_VerifiedFinalText;
            bool previousGood = finalKnown;
            if (!previousGood)
                previousGood = ReadGroupsFile(finalPath, diskCount) && LFPG_GroupsStorage.ReadText(finalPath, previousText);
            if (previousGood)
            {
                string backupError = "";
                bool bakKnown = bak1Known;
                if (backupSlot == 2)
                    bakKnown = bak2Known;
                if (!bakKnown && FileExist(bakPath) && !ReadGroupsFile(bakPath, diskCount))
                {
                    if (!MoveAside(bakPath, ".corrupt", false))
                        backupError = "SaveGroups: cannot move invalid backup aside; continuing promotion.";
                }
                if (backupError == "" && FileExist(bakPath))
                {
                    if (!DeleteFile(bakPath))
                        backupError = "SaveGroups: cannot delete stale backup; continuing promotion.";
                }
                if (backupError == "" && !CopyFile(finalPath, bakPath))
                {
                    backupError = "SaveGroups: cannot copy final to backup; continuing promotion.";
                }
                if (backupError == "" && !FileHasText(bakPath, previousText))
                {
                    backupError = "SaveGroups: backup payload mismatch; continuing promotion.";
                }
                if (backupError != "")
                    LFPG_Log.Error(backupError);
                else
                {
                    if (backupSlot == 2)
                        m_VerifiedBak2Text = previousText;
                    else
                        m_VerifiedBak1Text = previousText;
                    m_LastBackupSlot = backupSlot;
                    WriteBackupSlotMarker(backupSlot);
                }
            }
            else
            {
                if (!MoveAside(finalPath, ".corrupt"))
                {
                    return SaveFailed("SaveGroups: final does not verify and cannot be moved aside. Rotation aborted.");
                }
                LFPG_Log.Error("SaveGroups: final did not verify; backup kept, final moved to groups.json.corrupt.");
            }
        }

        // 4. Promover tmp -> final SIN borrar el final antes. Solo si la copia
        //    directa falla se borra y se reintenta una vez.
        if (!CopyFile(tmpPath, finalPath))
        {
            if (FileExist(finalPath))
            {
                if (!DeleteFile(finalPath))
                {
                    return SaveFailed("SaveGroups: cannot delete final before retry. Rotation aborted.");
                }
            }
            if (!CopyFile(tmpPath, finalPath))
            {
                return SaveFailed("SaveGroups: cannot promote tmp to final. Verified tmp retained.");
            }
        }

        // CopyFile success alone is not proof of a complete destination.
        if (!FileHasText(finalPath, tmpText))
        {
            return SaveFailed("SaveGroups: final payload mismatch. Verified tmp retained; save will retry.");
        }
        m_VerifiedFinalText = tmpText;

        m_HasVerifiedGroupsTmp = false;
        // 5. Limpiar tmp solo tras una rotacion completa.
        if (FileExist(tmpPath))
        {
            DeleteFile(tmpPath);
        }
        if (m_PerfLog)
        {
            m_SavePerfParts = " bytes=" + tmpText.Length().ToString();
            m_SavePerfParts = m_SavePerfParts + " check_ticks=" + checkTicks.ToString();
            m_SavePerfParts = m_SavePerfParts + " write_ticks=" + writeTicks.ToString();
            m_SavePerfParts = m_SavePerfParts + " verify_ticks=" + verifyTicks.ToString();
            m_SavePerfParts = m_SavePerfParts + " copy_ticks=" + TickCount(partStart).ToString();
        }
        // Bounded to one retry: final now matches pendingData even if removing
        // tmp failed, so the next call writes the current in-memory state.
        if (retryPending)
            return SaveGroupsImpl();
        m_IsDirty = false;
        return true;
    }

    void LoadGroups()
    {
        if (m_GroupsLoadFailed)
            return;

        string filePath = LFPG_TerritoryConfig.GetGroupsPath();
        array<string> backups = BackupPathsNewestFirst();

        m_GroupsSourceMissing = !FileExist(filePath) && backups.Count() == 0 && !FileExist(LFPG_TerritoryConfig.GetGroupsTmpPath());

        LFPG_GroupsFileData fileData = new LFPG_GroupsFileData();
        string loadError = "";
        bool loaded = false;

        // Carga primaria.
        if (FileExist(filePath))
        {
            if (LFPG_GroupsStorage.LoadFile(filePath, fileData, loadError))
            {
                if (fileData.m_Version > LFPG_GROUPS_FILE_VERSION)
                {
                    m_GroupsLoadFailed = true;
                    LFPG_Log.Error("LoadGroups: newer groups format. READ ONLY; no fallback or rewrite.");
                    return;
                }
                // Un fichero valido con 0 grupos es un estado legitimo (se disolvio
                // el ultimo grupo). Tratarlo como corrupto hacia caer al backup y
                // RESUCITAR grupos ya borrados.
                if (fileData && fileData.m_Groups)
                    loaded = true;
            }
        }

        if (!loaded && FileExist(filePath))
        {
            m_GroupsLoadFailed = true;
            LFPG_Log.Error("LoadGroups: existing final invalid. READ ONLY; no fallback.");
            return;
        }

        // FIX PERS-1: el backup se intenta TAMBIEN cuando el primario no existe.
        // Ese es justo el estado que deja un crash durante la rotacion de SaveGroups.
        for (int bi = 0; bi < backups.Count() && !loaded; bi = bi + 1)
        {
            string bakPath = backups[bi];
            {
                fileData = new LFPG_GroupsFileData();
                if (LFPG_GroupsStorage.LoadFile(bakPath, fileData, loadError))
                {
                    if (ValidateGroupsData(fileData))
                    {
                        loaded = true;
                        // The first save must use the actual source for v1 migration.
                        RememberBackupSlot(bakPath);
                        LFPG_Log.Info("groups.json missing; loaded verified backup " + bakPath + " (including zero groups).");
                    }
                }
            }
        }

        if (!loaded)
        {
            if (!m_GroupsSourceMissing)
            {
                m_GroupsLoadFailed = true;
                LFPG_Log.Error("LoadGroups: no usable groups file. READ ONLY; restore groups.json and restart. No groups files will be written.");
            }
            else
            {
                LFPG_Log.Info("LoadGroups: no groups in the active SimpleGroup save. Checking restored flags before accepting a fresh world.");
                // Cover flags restored during super.OnInit, before this load.
                int missingIndex;
                for (missingIndex = 0; missingIndex < m_PendingFlags.Count(); missingIndex = missingIndex + 1)
                {
                    LFPG_FlagBase missingFlag = m_PendingFlags[missingIndex];
                    if (missingFlag && missingFlag.GetGroupID() != "")
                    {
                        m_GroupsLoadFailed = true;
                        m_DissolveDisabled = true;
                        LFPG_Log.Error("Owned flags restored without groups in the active SimpleGroup save. READ ONLY. Restore this save and restart.");
                        break;
                    }
                }
            }
            return;
        }

        if (!ValidateGroupsData(fileData))
        {
            m_GroupsLoadFailed = true;
            LFPG_Log.Error("LoadGroups: unsupported version or invalid/duplicate group/member record. READ ONLY; no partial groups loaded.");
            return;
        }

        // Reconstruir estructuras en memoria con VALIDACION por grupo (FIX I-22)
        int i;
        int count = fileData.m_Groups.Count();
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_GroupData group = fileData.m_Groups[i];

            // Sanear nombre si es temporal o invalido (se renombrara al siguiente login)
            if (group.m_GroupName == "")
            {
                group.m_GroupName = LFPG_GroupData.GenerateTempName(group.m_LeaderUID);
            }

            // Sanear counters negativos
            if (group.m_DeployedCount < 0)
                group.m_DeployedCount = 0;
            if (group.m_GardenPlotCount < 0)
                group.m_GardenPlotCount = 0;

            m_Groups.Set(group.m_GroupID, group);

            // Reconstruir nombre set (excluyendo prefijo temporal #TEMP# - FIX C-5)
            string tempPrefixCheck = "#TEMP#";
            int tpLen = tempPrefixCheck.Length();
            bool isTempName = false;
            if (group.m_GroupName.Length() >= tpLen)
            {
                string namePrefix = group.m_GroupName.Substring(0, tpLen);
                if (namePrefix == tempPrefixCheck)
                    isTempName = true;
            }
            if (!isTempName && group.m_GroupName != "")
            {
                m_GroupNames.Set(GroupNameKey(group.m_GroupName), true);
            }

            // Reconstruir player->group map con validacion de UID
            int j;
            int memberCount = group.m_Members.Count();
            for (j = 0; j < memberCount; j = j + 1)
            {
                LFPG_MemberData member = group.m_Members[j];
                if (member && member.m_PlayerUID != "")
                {
                    // El lider nunca lleva rango admin.
                    if (member.m_PlayerUID == group.m_LeaderUID)
                        member.m_IsAdmin = false;
                    m_PlayerToGroup.Set(member.m_PlayerUID, group.m_GroupID);
                }
            }
        }

        string logMsg = "Loaded ";
        logMsg = logMsg + m_Groups.Count().ToString();
        logMsg = logMsg + " groups from JSON.";
        LFPG_Log.Info(logMsg);
    }
};
