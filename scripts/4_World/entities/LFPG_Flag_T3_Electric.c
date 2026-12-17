// ============================================================================
// LFPG_Flag_T3_Electric.c - 4_World/entities
// Tier 3 con sistema de energia. Es el T3 al que mejora un T2 cuando el config
// del servidor tiene m_BatteryFlag = 1 (LFPG_ActionUpgradeT3). El T3 normal
// (LFPG_Flag_T3) no tiene bateria, cables ni caja electrica.
//
// ENERGIA:
//   Bateria de coche (slot LFPG_FlagBattery): drena a m_BatteryDrainPerSecond.
//   LFPowerGrid consumer (10 u/s): via duck-typing #ifdef LFPowerGrid.
//   Grid tiene prioridad: si hay grid, la bateria NO drena.
//   Con energia la bandera se auto-sube al 100% y no baja.
//
// DUCK-TYPING:
//   No hereda LFPG_DeviceBase (herencia simple → LFPG_Flag_T3 → LFPG_FlagBase).
//   Declara metodos LFPG_* que el DeviceAPI detecta via reflexion.
//
// PERSISTENCIA: la escribe LFPG_Flag_T3 (device id v2+), igual en las dos clases.
// ============================================================================

class LFPG_Flag_T3_Electric extends LFPG_Flag_T3
{
    // ========================================================================
    // BATTERY STATE (siempre presente, sin #ifdef)
    // PERF (issue #24, PR2): el drenaje lo hace un unico Timer global en
    // GroupManager (OnBatteryTick). Esta entidad ya no posee timer propio:
    // con N banderas T3 habia N timers repitiendo el mismo trabajo cada 10 s.
    // Se registra en el manager donde antes arrancaba su timer y se retira
    // donde lo paraba; el registro no depende de que la bandera tenga grupo.
    // ========================================================================
    protected bool m_HasBatteryPower;

    // ========================================================================
    // POWERGRID STATE
    // ========================================================================
    protected bool m_GridPowered;

    #ifdef LFPowerGrid
    protected bool m_LFPG_Deleting;
    #endif

    // ========================================================================
    // CONSTRUCTOR
    // ========================================================================
    void LFPG_Flag_T3_Electric()
    {
        m_HasBatteryPower = false;
        m_GridPowered = false;

        #ifdef LFPowerGrid
        m_LFPG_Deleting = false;

        string varIdLow = "m_DeviceIdLow";
        RegisterNetSyncVariableInt(varIdLow);

        string varIdHigh = "m_DeviceIdHigh";
        RegisterNetSyncVariableInt(varIdHigh);
        #endif
    }

    void ~LFPG_Flag_T3_Electric()
    {
        StopBatteryDrain();
    }

    // ========================================================================
    // POWER — Estado combinado bateria + grid
    // ========================================================================
    override bool IsPowered()
    {
        return (m_HasBatteryPower || m_GridPowered);
    }

    // Evalua estado combinado y dispara transiciones
    // FIX G-12: Solo auto-raise en la transicion OFF->ON, no en cada tick
    // donde el estado sigue siendo ON (intermitencias de bateria no resetean)
    protected void UpdatePowerState()
    {
        #ifdef SERVER
        bool nowPowered = IsPowered();
        bool wasNetPowered = m_IsPoweredNet;

        if (nowPowered != wasNetPowered)
        {
            OnPowerStateChanged(nowPowered);
            m_IsPoweredNet = nowPowered;

            // Auto-raise: solo en la transicion OFF -> ON (latch)
            // Evita resets continuos si la bateria parpadea
            if (nowPowered && !wasNetPowered)
            {
                // Already powered, ComputeCurrentRaiseProgress skips the decay
                // of the time without power; the synced value is current.
                float progressBefore = m_RaiseProgressNet;
                SetFullyRaised();
                LFPG_GroupManager powerMgr = LFPG_GroupManager.Get();
                if (powerMgr)
                    powerMgr.RecordFlagMove(null, this, progressBefore);
            }

            SetSynchDirty();
        }
        #endif
    }

    // ========================================================================
    // BATTERY — Attachment / detachment / drain
    // ========================================================================
    override void EEItemAttached(EntityAI item, string slot_name)
    {
        super.EEItemAttached(item, slot_name);

        if (slot_name == "LFPG_FlagBattery")
            LFPG_SetBatteryCablesVisible(true);

        #ifdef SERVER
        if (slot_name == "LFPG_FlagBattery")
        {
            CheckBatteryPower();
            if (m_HasBatteryPower)
            {
                StartBatteryDrain();
            }
            UpdatePowerState();
        }
        #endif
    }

    override void EEItemDetached(EntityAI item, string slot_name)
    {
        super.EEItemDetached(item, slot_name);

        if (slot_name == "LFPG_FlagBattery")
            LFPG_SetBatteryCablesVisible(false);

        #ifdef SERVER
        if (slot_name == "LFPG_FlagBattery")
        {
            m_HasBatteryPower = false;
            StopBatteryDrain();
            UpdatePowerState();
        }
        #endif
    }

    // Battery cables: simpleHiddenSelections[0] in config.cpp, shown only while a battery is attached.
    // Called on server and client; the client renders it.
    protected void LFPG_SetBatteryCablesVisible(bool visible)
    {
        SetSimpleHiddenSelectionState(0, visible);
    }

    protected void LFPG_RefreshBatteryCables()
    {
        string slotName = "LFPG_FlagBattery";
        EntityAI batteryEnt = FindAttachmentBySlotName(slotName);
        bool hasBattery = false;
        if (batteryEnt)
            hasBattery = true;

        LFPG_SetBatteryCablesVisible(hasBattery);
    }

    protected void CheckBatteryPower()
    {
        string slotName = "LFPG_FlagBattery";
        EntityAI batteryEnt = FindAttachmentBySlotName(slotName);
        if (!batteryEnt)
        {
            m_HasBatteryPower = false;
            return;
        }

        ItemBase battery = ItemBase.Cast(batteryEnt);
        if (!battery)
        {
            m_HasBatteryPower = false;
            return;
        }

        // FIX G-11: Una bateria ruined no alimenta (consistencia con vehiculos vanilla)
        if (battery.IsRuined())
        {
            m_HasBatteryPower = false;
            return;
        }

        ComponentEnergyManager cem = battery.GetCompEM();
        if (!cem || cem.GetEnergy() <= 0.0)
        {
            m_HasBatteryPower = false;
            return;
        }

        m_HasBatteryPower = true;
    }

    // Alta/baja en el registro de drenaje del GroupManager (antes Start/Stop
    // del Timer propio). Registrar de nuevo reinicia los 10 s, como Timer.Run.
    protected void StartBatteryDrain()
    {
        #ifdef SERVER
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (mgr)
            mgr.RegisterBatteryDrain(this);
        #endif
    }

    protected void StopBatteryDrain()
    {
        #ifdef SERVER
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (mgr)
            mgr.UnregisterBatteryDrain(this);
        #endif
    }

    // Tick de drenaje ejecutado por el Timer global de GroupManager (OnBatteryTick),
    // cada 10 s desde que esta bandera se registro. drainPerSec ya viene resuelto
    // del config (el manager lo lee una vez por tick, no una vez por bandera).
    // El latch OFF->ON, la prioridad del grid y la bateria ruined sin energia
    // se conservan via UpdatePowerState, igual que con el timer por entidad.
    // Devuelve false donde el timer antiguo se paraba: el manager la retira.
    bool BatteryTick(float drainPerSec)
    {
        #ifdef SERVER
        // Si el grid alimenta, la bateria no drena (grid prioridad)
        if (m_GridPowered)
            return true;

        string slotName = "LFPG_FlagBattery";
        EntityAI batteryEnt = FindAttachmentBySlotName(slotName);
        if (!batteryEnt)
        {
            m_HasBatteryPower = false;
            UpdatePowerState();
            return false;
        }

        ItemBase battery = ItemBase.Cast(batteryEnt);
        if (!battery || battery.IsRuined())
        {
            m_HasBatteryPower = false;
            UpdatePowerState();
            return false;
        }

        ComponentEnergyManager cem = battery.GetCompEM();
        if (!cem)
        {
            m_HasBatteryPower = false;
            UpdatePowerState();
            return false;
        }

        float currentEnergy = cem.GetEnergy();
        if (currentEnergy <= 0.0)
        {
            m_HasBatteryPower = false;
            UpdatePowerState();
            return false;
        }

        // Drenar bateria
        float drainAmount = drainPerSec * 10.0;
        float newEnergy = currentEnergy - drainAmount;
        if (newEnergy < 0.0)
            newEnergy = 0.0;

        cem.SetEnergy(newEnergy);

        bool keepDraining = true;
        if (newEnergy <= 0.0)
        {
            m_HasBatteryPower = false;
            keepDraining = false;
        }
        else
        {
            m_HasBatteryPower = true;
        }

        UpdatePowerState();
        return keepDraining;
        #endif
        return false;
    }

    // ========================================================================
    // PERSISTENCE (el formato lo escribe y lee LFPG_Flag_T3)
    // ========================================================================
    override void AfterStoreLoad()
    {
        super.AfterStoreLoad();

        LFPG_RefreshBatteryCables();

        #ifdef SERVER
        CheckBatteryPower();
        if (m_HasBatteryPower)
        {
            StartBatteryDrain();
        }
        UpdatePowerState();
        #endif

        #ifdef LFPowerGrid
        #ifdef SERVER
        // EEInit may have registered a provisional id before OnStoreLoad restored
        // the persisted one; old saves can also hold 0:0.
        if (m_DeviceIdLow == 0 && m_DeviceIdHigh == 0)
        {
            int genLow = 0;
            int genHigh = 0;
            LFPG_Util.GenerateDeviceId(genLow, genHigh);
            m_DeviceIdLow = genLow;
            m_DeviceIdHigh = genHigh;
            SetSynchDirty();
        }
        #endif
        // Reconcile the registry with the loaded id instead of keeping the one
        // registered by EEInit.
        LFPG_TryRegister();
        #endif
    }

    // ========================================================================
    // LIFECYCLE
    // ========================================================================
    override void EEInit()
    {
        super.EEInit();

        LFPG_RefreshBatteryCables();

        #ifdef LFPowerGrid
        #ifdef SERVER
        if (m_DeviceIdLow == 0 && m_DeviceIdHigh == 0)
        {
            int genLow = 0;
            int genHigh = 0;
            LFPG_Util.GenerateDeviceId(genLow, genHigh);
            m_DeviceIdLow = genLow;
            m_DeviceIdHigh = genHigh;
            SetSynchDirty();
        }
        #endif

        LFPG_TryRegister();
        #endif
    }

    // ========================================================================
    // LFPOWERGRID — Device interface via duck-typing
    // Todo el bloque se compila SOLO si el mod LFPowerGrid esta cargado.
    // ========================================================================
    #ifdef LFPowerGrid

    // --- Lifecycle ---
    override void EEDelete(EntityAI parent)
    {
        m_LFPG_Deleting = true;
        LFPG_DeviceLifecycle.OnDeviceDeleted(this, m_DeviceId);
        super.EEDelete(parent);
    }

    override void EEItemLocationChanged(notnull InventoryLocation oldLoc, notnull InventoryLocation newLoc)
    {
        super.EEItemLocationChanged(oldLoc, newLoc);

        #ifdef SERVER
        bool wiresCut = LFPG_DeviceLifecycle.OnDeviceMoved(this, m_DeviceId, oldLoc, newLoc);
        if (wiresCut)
        {
            m_GridPowered = false;
            UpdatePowerState();
        }
        #endif
    }

    override void OnVariablesSynchronized()
    {
        super.OnVariablesSynchronized();
        LFPG_TryRegister();
    }

    // --- Registration ---
    protected void LFPG_UpdateDeviceIdString()
    {
        m_DeviceId = LFPG_Util.MakeDeviceKey(m_DeviceIdLow, m_DeviceIdHigh);
    }

    protected void LFPG_TryRegister()
    {
        if (m_LFPG_Deleting)
            return;

        string oldId = m_DeviceId;
        LFPG_UpdateDeviceIdString();

        if (oldId != "" && oldId != m_DeviceId)
        {
            LFPG_DeviceRegistry.Get().Unregister(oldId, this);
        }

        if (m_DeviceId != "")
        {
            LFPG_DeviceRegistry.Get().Register(this, m_DeviceId);
        }
    }

    // --- IDevice: Identity ---
    string LFPG_GetDeviceId()
    {
        return m_DeviceId;
    }

    int LFPG_GetDeviceType()
    {
        return LFPG_DeviceType.CONSUMER;
    }

    bool LFPG_IsSource()
    {
        return false;
    }

    bool LFPG_HasWireStore()
    {
        return false;
    }

    // --- IDevice: Ports ---
    int LFPG_GetPortCount()
    {
        return 1;
    }

    string LFPG_GetPortName(int idx)
    {
        if (idx == 0)
            return "input_power";
        return "";
    }

    int LFPG_GetPortDir(int idx)
    {
        if (idx == 0)
            return LFPG_PortDir.IN;
        return -1;
    }

    string LFPG_GetPortLabel(int idx)
    {
        if (idx == 0)
            return "Power Input";
        return "";
    }

    bool LFPG_HasPort(string portName, int dir)
    {
        if (dir != LFPG_PortDir.IN)
            return false;
        if (portName == "input_power")
            return true;
        return false;
    }

    vector LFPG_GetPortWorldPos(string portName)
    {
        vector basePos = GetPosition();
        if (portName == "input_power")
        {
            // FIX D-16: 2.5m arriba para estar por encima del tronco real de T3 (~4m alto)
            basePos[1] = basePos[1] + 2.5;
        }
        return basePos;
    }

    // --- IDevice: Energy ---
    float LFPG_GetConsumption()
    {
        LFPG_TerritoryConfig config = GetTerritoryConfig();
        if (config)
            return config.m_PowerGridConsumption;
        return 10.0;
    }

    // --- IDevice: Power state ---
    void LFPG_SetPowered(bool powered)
    {
        #ifdef SERVER
        if (m_GridPowered != powered)
        {
            m_GridPowered = powered;
            UpdatePowerState();
        }
        #endif
    }

    bool LFPG_IsPowered()
    {
        // Local battery/grid fields are not populated on the client; it reads the
        // combined state replicated in m_IsPoweredNet.
        bool powered = m_IsPoweredNet;
        #ifdef SERVER
        powered = IsPowered();
        #endif
        return powered;
    }

    bool LFPG_GetOverloaded()
    {
        return false;
    }

    void LFPG_SetOverloaded(bool val)
    {
        // Consumer sin logica de overload
    }

    #endif
    // ========================================================================
    // FIN #ifdef LFPowerGrid
    // ========================================================================
};
