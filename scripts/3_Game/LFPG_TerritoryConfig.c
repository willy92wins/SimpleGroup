// ============================================================================
// LFPG_TerritoryConfig.c - 3_Game
// Configuracion del servidor - serializable a/desde JSON
//
// Archivo: $profile/SimpleGroup/config.json
// Se carga una vez al inicio del servidor.
// Si no existe, se crea con valores por defecto.
//
// FIX I-1, I-2, I-13: m_FurnitureExcludedTypes default ampliado con tipos
//   conocidos de mods populares (Expansion, Traders, Fireplace, Fortifications)
// FIX G-3: m_RecalibrationIntervalSeconds default subido a 1800s (30min)
// FIX M-2: Magic numbers movidos a config (m_RpcThrottleMs, etc.)
// FIX M-21: m_ConfigVersion para merge de defaults nuevos al actualizar el mod
// FIX M-22: Sanity check de valores negativos
// ============================================================================

// FIX M-21: version actual del config. Si el config loaded tiene version < esta,
// se mergen defaults de los campos nuevos sin sobrescribir los existentes.
// v2 -> v3: anadidos m_NoBaseRequiredTypes y m_UnrestrictedTypes
// v3 -> v4: m_FurnitureCountedTypes and m_NoDropInForeignTerritoryTypes
// v4 -> v5: m_MinRefreshLifetime (seconds). Negative disables base refresh.
// v5 -> v6: vehicle protection (m_OverrideVehicleLifetime, m_VehicleLifetime,
//           m_T1VehiclesProtected, m_T2VehiclesProtected, m_T3VehiclesProtected).
// v6 -> v7: slot budget per group by weight (m_VehicleSlotsPerGroup,
//           m_MotorbikeSlotWeight) and boot cleanup (m_DeleteExcessVehiclesOnBoot).
//           The protected lifetime is now the flag tier duration, so m_VehicleLifetime
//           and the per-tier counts are still read but unused since v7.
// v7 -> v8: m_BatteryFlag. 0 (default): a T2 upgrades to the plain LFPG_Flag_T3;
//           1: it upgrades to LFPG_Flag_T3_Electric (battery slot and LFPowerGrid).
// v8 -> v9: admin command channel (m_AdminQueueEnabled, m_AdminQueuePollSeconds).
//           Off by default: absent keys keep it off.
// v9 -> v10: event log for the panel's incident tray (m_EventsEnabled, SPEC-V2 §3).
//           Off by default: absent key keeps it off.
// v10 -> v11: per-group storage counts for the panel (m_StorageCountsEnabled,
//           admin/storage_counts.json, docs/SPEC-F2-storage-counts.md). Off by default.
// v11 -> v12: timing lines for the load test (m_PerfLogEnabled, #10). Off by default.
// v12 -> v13: server-wide message channel. Omitted or zero uses local chat.
// v13 -> v14: m_LowTierFlagFixed. 1 (default): T1 and T2 flags do not offer Raise
//            or Lower; they are raised at placement and only decay until upgraded.
// v14 -> v15: m_LogoutExpelRadiusMeters. 80 (default): a player who finishes logging
//            out that close to another group's raised flag is saved outside. 0: off.
// Unversioned: m_TerritoryRadiusMeters defaults to 300 (was 500) and is now also
// where constructions may stand. A config.json without the key gets it written
// in once (AddMissingTerritoryRadius); every other byte of the file is kept.
const int LFPG_CONFIG_VERSION = 15;

// Decode a quoted JSON key with the engine, including escaped key names.
class LFPG_ConfigKeyToken
{
    string key;
};

class LFPG_TerritoryConfig
{
    // --- Versionado ---
    int m_ConfigVersion;

    // --- Grupo ---
    int m_MaxGroupSize;

    // --- Radios ---
    int m_BuildRadiusMeters;
    int m_TerritoryRadiusMeters;
    // Logging out within this distance (XZ) of another group's raised flag saves
    // the character outside of it (v15). 0 disables it.
    int m_LogoutExpelRadiusMeters;

    // --- Invitacion ---
    int m_InviteDurationSeconds;

    // --- Nombre de grupo ---
    int m_GroupNameMinLength;
    int m_GroupNameMaxLength;

    // --- Tiers ---
    ref array<int> m_TierDeployLimits;
    ref array<int> m_TierDurations;
    int m_MaxGardenPlotsPerFlag;

    // --- Bandera ---
    float m_FlagRaiseRatePerSecond;
    float m_FlagLowerRatePerSecond;

    // --- Acciones de bandera por tier (1=habilitado, 0=deshabilitado) ---
    // Admin puede poner [1,1,0] para impedir subir/bajar manual en T3 (solo control via bateria)
    ref array<int> m_TierFlagActionsEnabled;

    // --- Comportamiento ---
    bool m_DestroyDeployedOnDissolve;

    // FIX E: Restriccion de drops de contenedores deployables
    bool m_EnforceContainerDropRestrictions;

    // --- Whitelist: tipos excluidos del conteo de muebles ---
    // Items deployables vanilla/mods que NO deben contar (BatteryCharger, Fireplace,
    // ExpansionMarket, Traders, etc.). Usa IsKindOf para cubrir herencia.
    // Tambien exentos de grupo/zona/cupo al colocar; la blacklist sigue prevaleciendo.
    ref array<string> m_FurnitureExcludedTypes;

    // --- Garden Plots ---
    bool m_EnablePlots;

    // --- Greenhouses como Plot ---
    bool m_EnableGreenhouseAsPlot;
    ref array<string> m_GreenhouseWhitelist;

    // --- Whitelist: placement con reglas especiales (v3+) ---
    // Lista A: items que se pueden colocar aunque el jugador NO tenga grupo/territorio,
    //   pero SIGUEN bloqueados si caen dentro de territorio ajeno. Ejemplo: el propio
    //   LFPG_FlagKit_T1 (creas tu primera bandera sin tener todavia grupo).
    // Lista B: items sin restriccion alguna — colocables en cualquier sitio incluyendo
    //   territorio ajeno, y NO cuentan al limite de deploys del tier.
    // Ambas listas chequean con IsKindOf para cubrir herencia.
    ref array<string> m_NoBaseRequiredTypes;
    ref array<string> m_UnrestrictedTypes;

    // Types that count as furniture in addition to base-building parts and deployables.
    ref array<string> m_FurnitureCountedTypes;

    // Classnames that cannot be dropped or placed inside a foreign territory.
    ref array<string> m_NoDropInForeignTerritoryTypes;

    // --- Recalibracion ---
    // FIX G-3: Interval largo por default (integrity check). Recalibrate es on-demand.
    int m_RecalibrationIntervalSeconds;

    // While a flag is raised, objects inside the build radius whose max lifetime
    // is at least this many seconds are reset to that max. Negative disables it.
    int m_MinRefreshLifetime;

    // --- Vehicle protection (v6, slot budget since v7) ---
    // While a flag is raised, every vehicle that entered its build radius keeps the
    // lifetime of the flag tier duration while it holds a slot: m_VehicleSlotsPerGroup
    // slots per group, a motorbike costing m_MotorbikeSlotWeight and anything else 1.0.
    // Other vehicles in the radius keep their own lifetime and the base refresh skips them.
    // When false, the base refresh treats vehicles like any other object.
    bool m_OverrideVehicleLifetime;
    // Unused since v7: the protected lifetime is the flag tier duration. Still read
    // from the file and kept in the class for compatibility with existing configs.
    int m_VehicleLifetime;
    // Unused since v7: slots are counted by weight. Still read from the file and
    // kept in the class for compatibility with existing configs.
    int m_T1VehiclesProtected;
    int m_T2VehiclesProtected;
    int m_T3VehiclesProtected;

    // --- Vehicle slot budget (v7) ---
    // Slots of one group (a motorbike costs m_MotorbikeSlotWeight, any other vehicle
    // 1.0). Vehicles beyond the budget do not get protection, and at boot the ones
    // already in vehicles.json are deleted with their cargo when the next option is on.
    float m_VehicleSlotsPerGroup;
    float m_MotorbikeSlotWeight;
    bool m_DeleteExcessVehiclesOnBoot;

    // --- Banderas T1/T2 (v14) ---
    // 1: T1 and T2 flags do not offer Raise/Lower; they are placed fully raised
    // and only decay until upgraded. 0: the historical behaviour (manual raise/lower).
    // Any other value is read as 0.
    int m_LowTierFlagFixed;

    // --- Energia T3 ---
    // 1: the T2 upgrades to the electric T3 (LFPG_Flag_T3_Electric); 0: to the plain T3.
    // Any other value is read as 0. At boot, existing group T3 flags are swapped to
    // the class this value selects (a battery on an electric T3 is dropped beside it).
    int m_BatteryFlag;
    float m_BatteryDrainPerSecond;
    float m_PowerGridConsumption;

    // --- Admin command channel (v9) ---
    // File queue under $profile:SimpleGroup/admin/ for the admin panel (remove a member,
    // dissolve a group). Fail-closed: false creates no folder and reads nothing.
    // Poll period clamped to [2, 60] s. Contract: ADMIN-QUEUE.md v1.
    bool m_AdminQueueEnabled;
    int m_AdminQueuePollSeconds;

    // --- Event log (v10) ---
    // $profile:SimpleGroup/events/events-<YYYYMMDD>.jsonl for the panel's incident
    // tray and the history of each group: who raised the flag, who removed a member
    // (SPEC-V2 §3). Buffered in memory and written on the channel poll period
    // (m_AdminQueuePollSeconds). false: nothing is buffered, no folder, no file.
    bool m_EventsEnabled;

    // --- Storage counts (v11) ---
    // $profile:SimpleGroup/admin/storage_counts.json: per group, what counts
    // toward the furniture limit by classname, plus protected vehicles by model.
    // Built from the existing recalibration scan; no scan of its own.
    // false: no per-type map, no file.
    bool m_StorageCountsEnabled;

    // --- Perf log (v12) ---
    // One script-log line per full save and per full recalibration with its
    // duration, for the 100-120 player load test (#10). false: no timing.
    bool m_PerfLogEnabled;

    // 0 = chat local del jugador, 1 = notificaciones de DayZ.
    int EnabledNotifications;

    // --- Timings ajustables (FIX M-2) ---
    int m_RpcThrottleMs;
    int m_PlayerSyncDelayMs;
    int m_ValidationTickSeconds;

    // --- Pre-computed (runtime only, NO serializado) ---
    [NonSerialized()]
    float m_BuildRadiusSq;
    [NonSerialized()]
    float m_TerritoryRadiusSq;

    void LFPG_TerritoryConfig()
    {
        m_ConfigVersion = LFPG_CONFIG_VERSION;

        // Valores por defecto
        m_MaxGroupSize = 6;
        m_BuildRadiusMeters = 30;
        m_TerritoryRadiusMeters = 300;
        m_LogoutExpelRadiusMeters = 80;
        m_InviteDurationSeconds = 10;
        m_GroupNameMinLength = 3;
        m_GroupNameMaxLength = 24;

        m_TierDeployLimits = new array<int>;
        m_TierDeployLimits.Insert(8);
        m_TierDeployLimits.Insert(12);
        m_TierDeployLimits.Insert(16);

        // Duracion en segundos: T1=2d, T2=5d, T3=7d
        m_TierDurations = new array<int>;
        m_TierDurations.Insert(172800);
        m_TierDurations.Insert(432000);
        m_TierDurations.Insert(604800);

        m_MaxGardenPlotsPerFlag = 3;
        m_FlagRaiseRatePerSecond = 0.15;
        m_FlagLowerRatePerSecond = 0.08;

        // Por defecto: acciones de subir/bajar habilitadas para todos los tiers (1=on, 0=off)
        // Admin puede poner [1,1,0] para que T3 no permita subir/bajar manual
        m_TierFlagActionsEnabled = new array<int>;
        m_TierFlagActionsEnabled.Insert(1);
        m_TierFlagActionsEnabled.Insert(1);
        m_TierFlagActionsEnabled.Insert(1);

        m_DestroyDeployedOnDissolve = false;
        m_EnforceContainerDropRestrictions = true;

        // FIX I-1, I-2: Whitelist ampliada de tipos NO-mueble.
        // Cubre: BatteryCharger, Fireplace (y variantes), Traps (mines, bear, tripwire),
        // ExpansionMarket + ExpansionFlag (territory mod), Traders (NPCs/stalls),
        // Vehiculos (Transport/CarScript) para evitar falsos positivos con coches atados.
        m_FurnitureExcludedTypes = new array<string>;
        string e1 = "BatteryCharger";        m_FurnitureExcludedTypes.Insert(e1);
        string e2 = "FireplaceBase";         m_FurnitureExcludedTypes.Insert(e2);
        string e3 = "FireplaceIndoor";       m_FurnitureExcludedTypes.Insert(e3);
        string e4 = "Fireplace";             m_FurnitureExcludedTypes.Insert(e4);
        string e5 = "TrapBase";              m_FurnitureExcludedTypes.Insert(e5);
        string e6 = "BearTrap";              m_FurnitureExcludedTypes.Insert(e6);
        string e7 = "LandMineTrap";          m_FurnitureExcludedTypes.Insert(e7);
        string e8 = "TripwireTrap";          m_FurnitureExcludedTypes.Insert(e8);
        string e9 = "ExpansionMarketBoxContainer"; m_FurnitureExcludedTypes.Insert(e9);
        string e10 = "ExpansionFlag";        m_FurnitureExcludedTypes.Insert(e10);
        string e11 = "Trader_Base";          m_FurnitureExcludedTypes.Insert(e11);
        string e12 = "TraderBase";           m_FurnitureExcludedTypes.Insert(e12);
        string e13 = "CarScript";            m_FurnitureExcludedTypes.Insert(e13);
        string e14 = "Transport";            m_FurnitureExcludedTypes.Insert(e14);
        m_FurnitureExcludedTypes.Insert("Plastic_Explosive");
        m_FurnitureExcludedTypes.Insert("ImprovisedExplosive");
        m_FurnitureExcludedTypes.Insert("ClaymoreMine");

        // FIX G-3: Recalibrate default 30min (antes 30s). Es fallback integrity check;
        // el flujo normal es on-demand por grupo.
        m_RecalibrationIntervalSeconds = 1800;
        m_MinRefreshLifetime = 86400;

        m_OverrideVehicleLifetime = true;
        m_VehicleLifetime = 86400;
        m_T1VehiclesProtected = 2;
        m_T2VehiclesProtected = 3;
        m_T3VehiclesProtected = 4;

        // v7: 2 slots per group, a motorbike costs half, excess deleted at boot.
        m_VehicleSlotsPerGroup = 2.0;
        m_MotorbikeSlotWeight = 0.5;
        m_DeleteExcessVehiclesOnBoot = true;

        // Garden plots: conteo separado por defecto
        m_EnablePlots = true;

        // Greenhouses: desactivado por defecto
        m_EnableGreenhouseAsPlot = false;
        m_GreenhouseWhitelist = new array<string>;

        // Lista A — items placeables sin grupo/territorio propio, pero NO en ajeno.
        // Default: nuestro flag kit (crea la primera bandera del jugador).
        m_NoBaseRequiredTypes = new array<string>;
        string nbr1 = "LFPG_FlagKit_T1"; m_NoBaseRequiredTypes.Insert(nbr1);

        // Lista B — items sin restriccion alguna. Vacia por defecto; el admin
        // rellena segun necesidad del servidor.
        m_UnrestrictedTypes = new array<string>;

        m_FurnitureCountedTypes = new array<string>;
        string fc1 = "WoodenCrate"; m_FurnitureCountedTypes.Insert(fc1);
        string fc2 = "SeaChest"; m_FurnitureCountedTypes.Insert(fc2);
        string fc3 = "Barrel_ColorBase"; m_FurnitureCountedTypes.Insert(fc3);

        m_NoDropInForeignTerritoryTypes = new array<string>;
        string nd1 = "WoodenCrate"; m_NoDropInForeignTerritoryTypes.Insert(nd1);

        m_LowTierFlagFixed = 1;

        m_BatteryFlag = 0;
        m_BatteryDrainPerSecond = 0.01;
        m_PowerGridConsumption = 10.0;

        m_AdminQueueEnabled = false;
        m_AdminQueuePollSeconds = 5;
        m_EventsEnabled = false;
        m_StorageCountsEnabled = false;
        m_PerfLogEnabled = false;
        EnabledNotifications = 0;

        // FIX M-2: Magic numbers movidos a config
        m_RpcThrottleMs = 500;
        m_PlayerSyncDelayMs = 2000;
        m_ValidationTickSeconds = 60;

        m_BuildRadiusSq = 0;
        m_TerritoryRadiusSq = 0;
    }

    // Calcula valores derivados tras cargar del JSON
    void ComputeDerivedValues()
    {
        // Sanity checks
        if (EnabledNotifications != 1)
            EnabledNotifications = 0;
        if (m_MaxGroupSize < 1)
            m_MaxGroupSize = 1;
        if (m_MaxGroupSize > 20)
            m_MaxGroupSize = 20;
        int previousBuildRadius = m_BuildRadiusMeters;
        int previousTerritoryRadius = m_TerritoryRadiusMeters;
        int previousInviteDuration = m_InviteDurationSeconds;
        // Keep integer products below int.MAX before computing derived values.
        if (m_BuildRadiusMeters < 5)
            m_BuildRadiusMeters = 5;
        // C-3 (#20): the build radius is also the radius of every server and
        // client object scan around a flag; 500 m bounds that cost.
        if (m_BuildRadiusMeters > 500)
            m_BuildRadiusMeters = 500;
        if (m_TerritoryRadiusMeters < 50)
            m_TerritoryRadiusMeters = 50;
        // The territory radius is also the radius of the object scans that refresh
        // and, on dissolve, delete a group's constructions; 1000 m bounds that cost.
        if (m_TerritoryRadiusMeters > 1000)
            m_TerritoryRadiusMeters = 1000;
        if (m_LogoutExpelRadiusMeters < 0)
            m_LogoutExpelRadiusMeters = 0;
        if (m_GroupNameMinLength < 1)
            m_GroupNameMinLength = 1;
        if (m_GroupNameMaxLength > 48)
            m_GroupNameMaxLength = 48;
        // AUDIT #10 F20: min <= max, ambas en [1, 48]. Sin esto un max < min o
        // un max <= 0 dejaba sin ningun nombre valido posible.
        if (m_GroupNameMinLength > 48)
            m_GroupNameMinLength = 48;
        if (m_GroupNameMaxLength < m_GroupNameMinLength)
            m_GroupNameMaxLength = m_GroupNameMinLength;
        if (m_InviteDurationSeconds < 5)
            m_InviteDurationSeconds = 5;
        if (m_InviteDurationSeconds > 3600)
            m_InviteDurationSeconds = 3600;
        if (previousBuildRadius != m_BuildRadiusMeters)
            LFPG_Log.Error("Config: m_BuildRadiusMeters " + previousBuildRadius.ToString() + " is outside 5-500; using " + m_BuildRadiusMeters.ToString() + ". Edit config.json to silence this.");
        if (previousTerritoryRadius != m_TerritoryRadiusMeters)
            LFPG_Log.Error("Config: m_TerritoryRadiusMeters " + previousTerritoryRadius.ToString() + " is outside 50-1000; using " + m_TerritoryRadiusMeters.ToString() + ". Edit config.json to silence this.");
        if (previousInviteDuration != m_InviteDurationSeconds)
            LFPG_Log.Info("Config: m_InviteDurationSeconds clamped to " + m_InviteDurationSeconds.ToString());

        // Keep explicit tier list lengths; consumers supply missing entries.
        if (!m_TierDeployLimits)
            m_TierDeployLimits = new array<int>;
        int tdi;
        for (tdi = 0; tdi < m_TierDeployLimits.Count(); tdi = tdi + 1)
        {
            if (m_TierDeployLimits[tdi] < 0)
                m_TierDeployLimits[tdi] = 0;
        }

        if (!m_TierDurations)
            m_TierDurations = new array<int>;
        int tdu;
        for (tdu = 0; tdu < m_TierDurations.Count(); tdu = tdu + 1)
        {
            if (m_TierDurations[tdu] < 60)
                m_TierDurations[tdu] = 60;
        }

        if (!m_TierFlagActionsEnabled)
            m_TierFlagActionsEnabled = new array<int>;

        // Banderas T1/T2 (v14)
        if (m_LowTierFlagFixed != 0 && m_LowTierFlagFixed != 1)
        {
            LFPG_Log.Info("Config: m_LowTierFlagFixed " + m_LowTierFlagFixed.ToString() + " is not 0 or 1, using 0");
            m_LowTierFlagFixed = 0;
        }

        // Energia T3
        if (m_BatteryFlag != 0 && m_BatteryFlag != 1)
        {
            LFPG_Log.Info("Config: m_BatteryFlag " + m_BatteryFlag.ToString() + " is not 0 or 1, using 0");
            m_BatteryFlag = 0;
        }
        if (m_BatteryDrainPerSecond < 0.001)
            m_BatteryDrainPerSecond = 0.001;
        if (m_PowerGridConsumption < 1.0)
            m_PowerGridConsumption = 1.0;

        // Recalibracion: clamp 60-3600s (default 1800)
        if (m_RecalibrationIntervalSeconds < 60)
            m_RecalibrationIntervalSeconds = 60;
        if (m_RecalibrationIntervalSeconds > 3600)
            m_RecalibrationIntervalSeconds = 3600;

        // R9-20 (#20): the base refresh runs once per recalibration interval. An
        // object whose max lifetime is below that interval but at or above the
        // threshold would be refreshed too late and could expire in between.
        if (m_MinRefreshLifetime >= 0 && m_MinRefreshLifetime < m_RecalibrationIntervalSeconds)
        {
            LFPG_Log.Error("Config: m_MinRefreshLifetime " + m_MinRefreshLifetime.ToString() + " is below m_RecalibrationIntervalSeconds; using " + m_RecalibrationIntervalSeconds.ToString() + ". Edit config.json to silence this.");
            m_MinRefreshLifetime = m_RecalibrationIntervalSeconds;
        }

        // Timings configurables
        if (m_RpcThrottleMs < 100)
            m_RpcThrottleMs = 100;
        if (m_RpcThrottleMs > 10000)
            m_RpcThrottleMs = 10000;
        if (m_PlayerSyncDelayMs < 500)
            m_PlayerSyncDelayMs = 500;
        if (m_PlayerSyncDelayMs > 30000)
            m_PlayerSyncDelayMs = 30000;
        if (m_ValidationTickSeconds < 10)
            m_ValidationTickSeconds = 10;
        if (m_ValidationTickSeconds > 600)
            m_ValidationTickSeconds = 600;

        int previousAdminPoll = m_AdminQueuePollSeconds;
        if (m_AdminQueuePollSeconds < 2)
            m_AdminQueuePollSeconds = 2;
        if (m_AdminQueuePollSeconds > 60)
            m_AdminQueuePollSeconds = 60;
        if (previousAdminPoll != m_AdminQueuePollSeconds)
            LFPG_Log.Info("Config: m_AdminQueuePollSeconds clamped to " + m_AdminQueuePollSeconds.ToString());

        // Vehicle protection. The lifetime floor stays well above the longest
        // validation tick, which is what tops it up again.
        int previousVehicleLifetime = m_VehicleLifetime;
        if (m_VehicleLifetime < 3600)
            m_VehicleLifetime = 3600;
        if (m_VehicleLifetime > 316224000)
            m_VehicleLifetime = 316224000;
        if (previousVehicleLifetime != m_VehicleLifetime)
            LFPG_Log.Info("Config: m_VehicleLifetime clamped to " + m_VehicleLifetime.ToString());
        m_T1VehiclesProtected = ClampVehicleSlots(m_T1VehiclesProtected, "m_T1VehiclesProtected");
        m_T2VehiclesProtected = ClampVehicleSlots(m_T2VehiclesProtected, "m_T2VehiclesProtected");
        m_T3VehiclesProtected = ClampVehicleSlots(m_T3VehiclesProtected, "m_T3VehiclesProtected");

        // Vehicle slot budget (v7): a negative budget protects nothing, and no group
        // of m_MaxGroupSize players needs more than 100. A motorbike weight above 1
        // would make a motorbike cost more than a car.
        float previousSlotsPerGroup = m_VehicleSlotsPerGroup;
        if (m_VehicleSlotsPerGroup < 0.0)
            m_VehicleSlotsPerGroup = 0.0;
        if (m_VehicleSlotsPerGroup > 100.0)
            m_VehicleSlotsPerGroup = 100.0;
        if (previousSlotsPerGroup != m_VehicleSlotsPerGroup)
            LFPG_Log.Info("Config: m_VehicleSlotsPerGroup clamped to " + m_VehicleSlotsPerGroup.ToString());

        float previousMotorbikeWeight = m_MotorbikeSlotWeight;
        if (m_MotorbikeSlotWeight < 0.0)
            m_MotorbikeSlotWeight = 0.0;
        if (m_MotorbikeSlotWeight > 1.0)
            m_MotorbikeSlotWeight = 1.0;
        if (previousMotorbikeWeight != m_MotorbikeSlotWeight)
            LFPG_Log.Info("Config: m_MotorbikeSlotWeight clamped to " + m_MotorbikeSlotWeight.ToString());

        // Asegurar que FurnitureExcludedTypes existe
        if (!m_FurnitureExcludedTypes)
        {
            m_FurnitureExcludedTypes = new array<string>;
        }

        // Asegurar que GreenhouseWhitelist existe
        if (!m_GreenhouseWhitelist)
        {
            m_GreenhouseWhitelist = new array<string>;
        }

        // Asegurar que las nuevas whitelists existen (v3+)
        if (!m_NoBaseRequiredTypes)
        {
            m_NoBaseRequiredTypes = new array<string>;
        }
        if (!m_UnrestrictedTypes)
        {
            m_UnrestrictedTypes = new array<string>;
        }
        if (!m_FurnitureCountedTypes)
        {
            m_FurnitureCountedTypes = new array<string>;
        }
        if (!m_NoDropInForeignTerritoryTypes)
        {
            m_NoDropInForeignTerritoryTypes = new array<string>;
        }

        // Recalcular con valores posiblemente corregidos
        m_BuildRadiusSq = m_BuildRadiusMeters * m_BuildRadiusMeters;
        m_TerritoryRadiusSq = m_TerritoryRadiusMeters * m_TerritoryRadiusMeters;
    }

    // FIX M-21: Mergear defaults de campos nuevos sin sobrescribir los existentes
    // del disco. Se invoca tras carga si m_ConfigVersion < LFPG_CONFIG_VERSION.
    void MergeNewDefaults()
    {
        // Restore legacy timing defaults when no positive value was supplied.

        if (m_RpcThrottleMs <= 0)
            m_RpcThrottleMs = 500;
        if (m_PlayerSyncDelayMs <= 0)
            m_PlayerSyncDelayMs = 2000;
        if (m_ValidationTickSeconds <= 0)
            m_ValidationTickSeconds = 60;

        // The one-entry reset is the pre-v2 legacy list ("BatteryCharger" only).
        // v2 and newer keep the admin list, including an empty list or a single entry.
        // m_ConfigVersion is still the value loaded from disk here.
        if (m_ConfigVersion < 2)
        {
            if (!m_FurnitureExcludedTypes || m_FurnitureExcludedTypes.Count() <= 1)
            {
                LFPG_TerritoryConfig tmp = new LFPG_TerritoryConfig();
                m_FurnitureExcludedTypes = tmp.m_FurnitureExcludedTypes;
            }
        }

        // Load restores omitted lists and the v6/v7 vehicle protection keys from
        // the validated JSON key set.

        // The constructor supplies m_MinRefreshLifetime when the key is absent.
        // Keep an explicit admin value even when the file still declares v4 or older.
        // Load deliberately leaves existing config files unchanged on disk.

        m_ConfigVersion = LFPG_CONFIG_VERSION;
    }

    // Obtiene la duracion del tier en segundos
    int GetTierDuration(int tier)
    {
        int idx = tier - 1;
        if (idx < 0)
            idx = 0;
        if (!m_TierDurations || m_TierDurations.Count() == 0)
            return 172800;
        if (idx >= m_TierDurations.Count() && m_TierDurations.Count() < 3)
            return 172800;
        if (idx >= m_TierDurations.Count())
            idx = m_TierDurations.Count() - 1;
        return m_TierDurations[idx];
    }

    // Vehicle slots of a flag of the given tier; tiers above 3 use the T3 value.
    // Unused since v7: the slots of a group are counted by weight (see
    // LFPG_VehicleProtection.SlotWeight). Kept for callers outside this build.
    int GetVehiclesProtected(int tier)
    {
        if (tier >= 3)
            return m_T3VehiclesProtected;
        if (tier == 2)
            return m_T2VehiclesProtected;
        return m_T1VehiclesProtected;
    }

    // Keeps a per-tier vehicle slot count in [0, 100] and logs a change.
    protected int ClampVehicleSlots(int value, string key)
    {
        int clamped = value;
        if (clamped < 0)
            clamped = 0;
        if (clamped > 100)
            clamped = 100;
        if (clamped != value)
        {
            string clampMsg = "Config: " + key;
            clampMsg = clampMsg + " clamped to " + clamped.ToString();
            LFPG_Log.Info(clampMsg);
        }
        return clamped;
    }

    // Effective vehicle protection settings, logged once at startup.
    string DescribeVehicleProtection()
    {
        string desc = "Vehicle protection: override=";
        if (m_OverrideVehicleLifetime)
            desc = desc + "true";
        else
            desc = desc + "false";
        desc = desc + " slots=" + m_VehicleSlotsPerGroup.ToString();
        desc = desc + " motorbikeWeight=" + m_MotorbikeSlotWeight.ToString();
        desc = desc + " deleteExcessOnBoot=";
        if (m_DeleteExcessVehiclesOnBoot)
            desc = desc + "true";
        else
            desc = desc + "false";
        desc = desc + " (unused since v7: lifetime=" + m_VehicleLifetime.ToString();
        desc = desc + " T1=" + m_T1VehiclesProtected.ToString();
        desc = desc + " T2=" + m_T2VehiclesProtected.ToString();
        desc = desc + " T3=" + m_T3VehiclesProtected.ToString();
        desc = desc + ")";
        return desc;
    }

    // Retorna si las acciones de subir/bajar bandera estan habilitadas para el tier
    bool IsFlagActionEnabled(int tier)
    {
        // v14: with m_LowTierFlagFixed = 1 the low tiers have no manual raise/lower.
        if (m_LowTierFlagFixed == 1 && tier <= 2)
            return false;
        int idx = tier - 1;
        if (idx < 0)
            idx = 0;
        if (!m_TierFlagActionsEnabled || m_TierFlagActionsEnabled.Count() == 0)
            return true;
        if (idx >= m_TierFlagActionsEnabled.Count() && m_TierFlagActionsEnabled.Count() < 3)
            return true;
        if (idx >= m_TierFlagActionsEnabled.Count())
            idx = m_TierFlagActionsEnabled.Count() - 1;
        return (m_TierFlagActionsEnabled[idx] != 0);
    }

    // Chequea si un EntityAI esta en la greenhouse whitelist
    // PERF (issue #24, PR1): memoized by classname via LFPG_KindMemo.
    bool IsGreenhouse(EntityAI ent)
    {
        if (!m_EnableGreenhouseAsPlot || !m_EnablePlots)
            return false;

        return LFPG_KindMemo.MatchList(ent, "gh", m_GreenhouseWhitelist);
    }

    // Chequea si un EntityAI esta en la lista de exclusion configurable
    // PERF (issue #24, PR1): memoized by classname via LFPG_KindMemo.
    bool IsTypeExcludedFromFurniture(EntityAI ent)
    {
        return LFPG_KindMemo.MatchList(ent, "fexcl", m_FurnitureExcludedTypes);
    }

    // Lista A: placement sin requerir grupo/territorio propio (pero bloqueado en ajeno)
    // PERF (issue #24, PR1): memoized by classname via LFPG_KindMemo.
    bool IsNoBaseRequired(EntityAI ent)
    {
        return LFPG_KindMemo.MatchList(ent, "nbr", m_NoBaseRequiredTypes);
    }

    // Lista B: placement sin restriccion alguna (prioridad sobre lista A)
    // PERF (issue #24, PR1): memoized by classname via LFPG_KindMemo.
    bool IsUnrestricted(EntityAI ent)
    {
        return LFPG_KindMemo.MatchList(ent, "unr", m_UnrestrictedTypes);
    }

    // Extra furniture types (crates, chests, barrels) counted in addition to parts and deployables.
    // PERF (issue #24, PR1): memoized by classname via LFPG_KindMemo.
    bool IsCountedFurnitureType(EntityAI ent)
    {
        return LFPG_KindMemo.MatchList(ent, "cnt", m_FurnitureCountedTypes);
    }

    // Blacklist: cannot be dropped or placed in a foreign territory.
    // PERF (issue #24, PR1): memoized by classname via LFPG_KindMemo.
    bool IsNoDropInForeignTerritory(EntityAI ent)
    {
        return LFPG_KindMemo.MatchList(ent, "ndrp", m_NoDropInForeignTerritoryTypes);
    }

    // ========================================================================
    // Carga/Guarda
    // ========================================================================

    static string GetConfigDir()
    {
        return "$profile:SimpleGroup";
    }

    static string GetConfigPath()
    {
        return "$profile:SimpleGroup/config.json";
    }

    // Same mission and instance ID as the server's Central Economy.
    // Settings, event history and the admin channel stay under $profile:.
    static string GetStorageDir()
    {
        int instanceId = GetGame().ServerConfigGetInt("instanceId");
        return "$mission:storage_" + instanceId.ToString() + "/SimpleGroup";
    }

    static string GetGroupsPath()
    {
        return GetStorageDir() + "/groups.json";
    }

    static string GetGroupsBackupPath()
    {
        return GetGroupsPath() + ".bak";
    }

    // F1 (#20): second backup slot. Saves alternate between .bak and .bak2 so
    // one save never rewrites both the final and the only cold copy.
    static string GetGroupsBackup2Path()
    {
        return GetGroupsPath() + ".bak2";
    }

    // Holds "1" or "2": the backup slot written last (newest backup).
    static string GetGroupsBackupSlotPath()
    {
        return GetGroupsPath() + ".bakslot";
    }

    static string GetAdminDir()
    {
        return "$profile:SimpleGroup/admin";
    }

    static string GetAdminInboxDir()
    {
        return "$profile:SimpleGroup/admin/inbox";
    }

    static string GetAdminOutboxDir()
    {
        return "$profile:SimpleGroup/admin/outbox";
    }

    static string GetEventsDir()
    {
        return "$profile:SimpleGroup/events";
    }

    static string GetStorageCountsPath()
    {
        return "$profile:SimpleGroup/admin/storage_counts.json";
    }

    static string GetStorageCountsTmpPath()
    {
        return "$profile:SimpleGroup/admin/storage_counts.json.tmp";
    }

    static string GetAdminStatusPath()
    {
        return "$profile:SimpleGroup/admin/status.json";
    }

    static string GetGroupsTmpPath()
    {
        return GetGroupsPath() + ".tmp";
    }

    // Carga config desde JSON. Si no existe, crea con defaults y guarda.
    // FIX M-21: Mergea defaults nuevos si version cargada < actual.
    // JsonSerializer turns omitted arrays into allocated empty arrays, even
    // when the destination was null. Capture top-level key presence from the
    // same validated JSON snapshot so an explicit [] remains an admin choice.
    // Scan only engine-validated JSON; decode escaped names with the same parser.
    // C-2 (#20): the explosive exclusions only ship in a new config.json. A
    // server that already declares m_FurnitureExcludedTypes keeps its own list,
    // so say which default explosive classes it lacks (a choice, not an error).
    static void WarnMissingExplosiveExclusions(LFPG_TerritoryConfig config)
    {
        if (!config || !config.m_FurnitureExcludedTypes)
            return;
        array<string> explosives = {"Plastic_Explosive", "ImprovisedExplosive", "ClaymoreMine"};
        string missing = "";
        for (int i = 0; i < explosives.Count(); i = i + 1)
        {
            if (config.m_FurnitureExcludedTypes.Find(explosives[i]) >= 0)
                continue;
            if (missing != "")
                missing = missing + ", ";
            missing = missing + explosives[i];
        }
        if (missing == "")
            return;
        string msg = "Config: m_FurnitureExcludedTypes lacks the default explosive exclusions (";
        msg = msg + missing;
        msg = msg + "). Placed explosives then count against the furniture limit and follow its placement rules. Add them to config.json if that is not intended.";
        LFPG_Log.Info(msg);
    }

    static bool FindTopLevelKeys(string raw, out array<string> keys)
    {
        keys = new array<string>;
        int depth = 0;
        bool hasRoot = false;
        bool inString = false;
        bool escaped = false;
        bool expectKey = false;
        int start = 0;
        int length = raw.Length();
        string block;
        int scanStart = 0;
        if (length >= 3)
        {
            int bomFirst = raw.Get(0).ToAscii();
            int bomSecond = raw.Get(1).ToAscii();
            int bomThird = raw.Get(2).ToAscii();
            if (bomFirst < 0)
                bomFirst = bomFirst + 256;
            if (bomSecond < 0)
                bomSecond = bomSecond + 256;
            if (bomThird < 0)
                bomThird = bomThird + 256;
            if (bomFirst == 239 && bomSecond == 187 && bomThird == 191)
                scanStart = 3;
        }
        for (int i = 0; i < length; i++)
        {
            int inBlock = i % 512;
            if (inBlock == 0)
            {
                int blockLength = length - i;
                if (blockLength > 512)
                    blockLength = 512;
                block = raw.Substring(i, blockLength);
                if (block.Length() != blockLength)
                    return false;
            }
            if (i < scanStart)
                continue;
            string character = block.Get(inBlock);
            if (inString)
            {
                if (escaped)
                    escaped = false;
                else if (character == "\\")
                    escaped = true;
                else if (character == "\"")
                {
                    inString = false;
                    if (depth == 1 && expectKey)
                    {
                        LFPG_ConfigKeyToken token = new LFPG_ConfigKeyToken();
                        string error;
                        string keyJSON = "{\"key\":" + raw.Substring(start, i - start + 1) + "}";
                        if (!JsonFileLoader<LFPG_ConfigKeyToken>.LoadData(keyJSON, token, error))
                            return false;
                        keys.Insert(token.key);
                        expectKey = false;
                    }
                }
                continue;
            }
            if (depth == 0 && character != " " && character != "\t" && character != "\r" && character != "\n")
            {
                if (hasRoot || character != "{")
                    return false;
                hasRoot = true;
            }
            if (character == "\"")
            {
                inString = true;
                start = i;
            }
            else if (character == "{" || character == "[")
            {
                depth++;
                if (depth == 1)
                    expectKey = true;
            }
            else if (character == "}" || character == "]")
                depth--;
            else if (character == "," && depth == 1)
                expectKey = true;
        }
        return hasRoot && depth == 0 && !inString;
    }

    // Writes "m_TerritoryRadiusMeters" into an existing config.json that lacks it,
    // right after the opening brace, and keeps every other byte of the admin's file.
    // Enforce has no rename: the original is first copied to config.json.pre-territory
    // and checked, the new text goes to config.json.tmp and is checked, and only then
    // is it copied over config.json. The final file is never deleted, so a failed
    // copy leaves the original in place; a mismatching copy is restored from the
    // backup. Any failure only logs: the value is already applied in memory.
    protected static void AddMissingTerritoryRadius(string filePath, string raw, int keyCount, int value)
    {
        int brace = raw.IndexOf("{");
        if (brace < 0)
            return;
        string entry = "\n    \"m_TerritoryRadiusMeters\": " + value.ToString();
        if (keyCount > 0)
            entry = entry + ",";
        string tail = raw.Substring(brace + 1, raw.Length() - brace - 1);
        string text = raw.Substring(0, brace + 1) + entry + tail;

        string backupPath = filePath + ".pre-territory";
        string tmpPath = filePath + ".tmp";
        string failure = "";
        if (FileExist(backupPath) && !LFPG_GroupsStorage.FilesEqual(filePath, backupPath))
            failure = backupPath + " already exists with other content";
        else if (!FileExist(backupPath) && (!CopyFile(filePath, backupPath) || !LFPG_GroupsStorage.FilesEqual(filePath, backupPath)))
            failure = "cannot back up to " + backupPath;
        else if (!WriteTextChunked(tmpPath, text))
            failure = "cannot write " + tmpPath;
        else
        {
            string written;
            LFPG_TerritoryConfig probe = new LFPG_TerritoryConfig();
            string probeError = "";
            if (!LFPG_GroupsStorage.ReadText(tmpPath, written) || written != text)
                failure = tmpPath + " did not read back";
            else if (!JsonFileLoader<LFPG_TerritoryConfig>.LoadData(written, probe, probeError) || probe.m_TerritoryRadiusMeters != value)
                failure = tmpPath + " does not parse: " + probeError;
            else if (!CopyFile(tmpPath, filePath))
                failure = "cannot copy " + tmpPath + " over " + filePath;
            else if (!LFPG_GroupsStorage.FilesEqual(tmpPath, filePath))
            {
                failure = filePath + " did not verify";
                if (!CopyFile(backupPath, filePath))
                    failure = failure + "; restore it from " + backupPath;
            }
        }
        if (FileExist(tmpPath))
            DeleteFile(tmpPath);

        if (failure != "")
        {
            LFPG_Log.Error("Config: m_TerritoryRadiusMeters is missing and could not be added to config.json (" + failure + "). Using " + value.ToString() + " for this session.");
            return;
        }
        LFPG_Log.Info("Config: added m_TerritoryRadiusMeters " + value.ToString() + " to config.json. Previous file kept as " + backupPath + ".");
    }

    protected static bool WriteTextChunked(string path, string text)
    {
        FileHandle handle = OpenFile(path, FileMode.WRITE);
        if (!handle)
            return false;
        int size = text.Length();
        int offset = 0;
        while (offset < size)
        {
            int length = size - offset;
            if (length > 1000)
                length = 1000;
            FPrint(handle, text.Substring(offset, length));
            offset = offset + length;
        }
        CloseFile(handle);
        return true;
    }

    static LFPG_TerritoryConfig Load()
    {
        LFPG_TerritoryConfig config;
        string dirPath = GetConfigDir();
        string filePath = GetConfigPath();

        // Crear directorio si no existe
        if (!FileExist(dirPath))
        {
            MakeDirectory(dirPath);
        }

        if (FileExist(filePath))
        {
            config = new LFPG_TerritoryConfig();
            string loadError = "";
            string raw;
            if (!LFPG_GroupsStorage.ReadText(filePath, raw) || !JsonFileLoader<LFPG_TerritoryConfig>.LoadData(raw, config, loadError))
            {
                // Deserialization may have changed a prefix of the object.
                // Discard that partial state and preserve the admin's file.
                LFPG_Log.Error("Config load failed; using defaults for this session. Original file retained: " + loadError);
                config = new LFPG_TerritoryConfig();
                config.ComputeDerivedValues();
                return config;
            }

            // Omitted lists use constructor defaults in every config version.
            array<string> keys;
            if (FindTopLevelKeys(raw, keys))
            {
                LFPG_TerritoryConfig defaults = new LFPG_TerritoryConfig();
                if (keys.Find("m_FurnitureExcludedTypes") < 0)
                    config.m_FurnitureExcludedTypes = defaults.m_FurnitureExcludedTypes;
                else
                    WarnMissingExplosiveExclusions(config);
                if (keys.Find("m_NoBaseRequiredTypes") < 0)
                    config.m_NoBaseRequiredTypes = defaults.m_NoBaseRequiredTypes;
                if (keys.Find("m_FurnitureCountedTypes") < 0)
                    config.m_FurnitureCountedTypes = defaults.m_FurnitureCountedTypes;
                if (keys.Find("m_NoDropInForeignTerritoryTypes") < 0)
                    config.m_NoDropInForeignTerritoryTypes = defaults.m_NoDropInForeignTerritoryTypes;
                if (keys.Find("m_TierDeployLimits") < 0)
                    config.m_TierDeployLimits = defaults.m_TierDeployLimits;
                if (keys.Find("m_TierDurations") < 0)
                    config.m_TierDurations = defaults.m_TierDurations;
                if (keys.Find("m_TierFlagActionsEnabled") < 0)
                    config.m_TierFlagActionsEnabled = defaults.m_TierFlagActionsEnabled;
                // Absent v6 keys take the constructor defaults, whatever the
                // serializer leaves in a scalar that the file does not declare.
                if (keys.Find("m_OverrideVehicleLifetime") < 0)
                    config.m_OverrideVehicleLifetime = defaults.m_OverrideVehicleLifetime;
                if (keys.Find("m_VehicleLifetime") < 0)
                    config.m_VehicleLifetime = defaults.m_VehicleLifetime;
                if (keys.Find("m_T1VehiclesProtected") < 0)
                    config.m_T1VehiclesProtected = defaults.m_T1VehiclesProtected;
                if (keys.Find("m_T2VehiclesProtected") < 0)
                    config.m_T2VehiclesProtected = defaults.m_T2VehiclesProtected;
                if (keys.Find("m_T3VehiclesProtected") < 0)
                    config.m_T3VehiclesProtected = defaults.m_T3VehiclesProtected;
                // Absent v7 keys take the constructor defaults too, so a v6 file
                // loads with 2 slots, half-price motorbikes and boot cleanup on.
                if (keys.Find("m_VehicleSlotsPerGroup") < 0)
                    config.m_VehicleSlotsPerGroup = defaults.m_VehicleSlotsPerGroup;
                if (keys.Find("m_MotorbikeSlotWeight") < 0)
                    config.m_MotorbikeSlotWeight = defaults.m_MotorbikeSlotWeight;
                if (keys.Find("m_DeleteExcessVehiclesOnBoot") < 0)
                    config.m_DeleteExcessVehiclesOnBoot = defaults.m_DeleteExcessVehiclesOnBoot;
                // Absent v14 key: T1 and T2 flags stay fixed (raised at placement, no Raise/Lower).
                if (keys.Find("m_LowTierFlagFixed") < 0)
                    config.m_LowTierFlagFixed = defaults.m_LowTierFlagFixed;
                // Absent v15 key: the logout expulsion is on at its default radius.
                if (keys.Find("m_LogoutExpelRadiusMeters") < 0)
                    config.m_LogoutExpelRadiusMeters = defaults.m_LogoutExpelRadiusMeters;
                // Absent v8 key: the plain T3, as before the option existed for new flags.
                if (keys.Find("m_BatteryFlag") < 0)
                    config.m_BatteryFlag = defaults.m_BatteryFlag;
                // Absent v9 keys: the admin channel stays off.
                if (keys.Find("m_AdminQueueEnabled") < 0)
                    config.m_AdminQueueEnabled = defaults.m_AdminQueueEnabled;
                if (keys.Find("m_AdminQueuePollSeconds") < 0)
                    config.m_AdminQueuePollSeconds = defaults.m_AdminQueuePollSeconds;
                // Absent v10 key: the event log stays off.
                if (keys.Find("m_EventsEnabled") < 0)
                    config.m_EventsEnabled = defaults.m_EventsEnabled;
                // Absent v11 key: storage counts stay off.
                if (keys.Find("m_StorageCountsEnabled") < 0)
                    config.m_StorageCountsEnabled = defaults.m_StorageCountsEnabled;
                if (keys.Find("m_PerfLogEnabled") < 0)
                    config.m_PerfLogEnabled = defaults.m_PerfLogEnabled;
                if (keys.Find("EnabledNotifications") < 0)
                    config.EnabledNotifications = defaults.EnabledNotifications;
                if (keys.Find("m_TerritoryRadiusMeters") < 0)
                {
                    config.m_TerritoryRadiusMeters = defaults.m_TerritoryRadiusMeters;
                    AddMissingTerritoryRadius(filePath, raw, keys.Count(), config.m_TerritoryRadiusMeters);
                }
            }
            else
            {
                // Keep parsed values if the scanner and engine disagree.
                LFPG_Log.Error("Cannot inspect config keys; keeping the parsed admin values.");
            }
            if (config.m_ConfigVersion < LFPG_CONFIG_VERSION)
            {
                string migMsg = "Config version outdated (";
                migMsg = migMsg + config.m_ConfigVersion.ToString();
                migMsg = migMsg + " -> ";
                migMsg = migMsg + LFPG_CONFIG_VERSION.ToString();
                migMsg = migMsg + "), merging new defaults.";
                LFPG_Log.Info(migMsg);
                config.MergeNewDefaults();
                // Apply new defaults in memory. Never truncate an existing
                // admin config during startup just to persist a version bump.
            }

            string loadMsg = "Config loaded from: ";
            loadMsg = loadMsg + filePath;
            LFPG_Log.Info(loadMsg);
        }
        else
        {
            config = new LFPG_TerritoryConfig();
            string saveError = "";
            if (!JsonFileLoader<LFPG_TerritoryConfig>.SaveFile(filePath, config, saveError))
                LFPG_Log.Error("Cannot create default config: " + saveError);
            else
            {
                string createMsg = "Default config created at: ";
                createMsg = createMsg + filePath;
                LFPG_Log.Info(createMsg);
            }
        }

        config.ComputeDerivedValues();
        return config;
    }
};
