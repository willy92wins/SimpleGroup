// ============================================================================
// LFPG_ModdedPlayerBase.c - 4_World/modded
// A new player runs EEInit; a reconnect during logout reuses the entity
// and runs OnReconnect instead. Both need the delayed server snapshot.
// ============================================================================

modded class PlayerBase
{
    // Flag upgrades and dismantling use ContinuousDefaultActionInput (left
    // click). That input detects actions from the item in hands and from the
    // player, not from the target (actioninput.c:611-621); vanilla registers the
    // hands-generic build action on the player the same way (playerbase.c:1733).
    // Registering them here covers every tool accepted by LFPG_ToolMatcher
    // (SledgeHammer, Pickaxe, Hatchet/Axe_Base and mod Mallets) without
    // declaring modded classes for mod-only items.
    override void SetActions(out TInputActionMap InputActionMap)
    {
        super.SetActions(InputActionMap);
        AddAction(LFPG_ActionDestroyFlag, InputActionMap);
        AddAction(LFPG_ActionUpgradeT2, InputActionMap);
        AddAction(LFPG_ActionUpgradeT3, InputActionMap);
    }

    // Plain id kept from the start of the logout: the identity can be gone
    // when the countdown ends. Outside the SERVER guard: MissionServer
    // compiles on clients too.
    string m_LFPG_LogoutUID;

    #ifdef SERVER
    int m_LFPG_SyncGeneration;

    // Null until the first AFK check, and always when the penalty is off.
    ref LFPG_AfkState m_LFPG_Afk;
    float m_LFPG_AfkElapsed;

    // The penalty multiplies all the food and water used in the tick, whatever
    // took it: metabolism, cold, heat, fever or a modifier from another mod.
    override void OnScheduledTick(float deltaTime)
    {
        if (m_LFPG_Afk && m_LFPG_Afk.m_Penalized)
        {
            m_LFPG_Afk.m_DigestedEnergy = 0;
            m_LFPG_Afk.m_DigestedWater = 0;
            float energy = GetStatEnergy().Get();
            float water = GetStatWater().Get();
            super.OnScheduledTick(deltaTime);
            float usedEnergy = energy + m_LFPG_Afk.m_DigestedEnergy - GetStatEnergy().Get();
            float usedWater = water + m_LFPG_Afk.m_DigestedWater - GetStatWater().Get();
            if (usedEnergy > 0)
                GetStatEnergy().Add(-usedEnergy * m_LFPG_Afk.m_ExtraFactor);
            if (usedWater > 0)
                GetStatWater().Add(-usedWater * m_LFPG_Afk.m_ExtraFactor);
        }
        else
        {
            super.OnScheduledTick(deltaTime);
        }

        m_LFPG_AfkElapsed = m_LFPG_AfkElapsed + deltaTime;
        if (m_LFPG_AfkElapsed < LFPG_AFK_CHECK_SEC)
            return;
        float elapsed = m_LFPG_AfkElapsed;
        m_LFPG_AfkElapsed = 0;
        if (IsPlayerSelected() && IsAlive())
            LFPG_AfkGuard.Check(this, elapsed);
    }

    // Vanilla stores the ladder's exit point for a character saved on a ladder
    // and moves the character there on load, which would undo a logout
    // expulsion. That exit is next to the ladder, so a saved position further
    // away was set on purpose and is kept.
    override bool OnStoreLoad(ParamsReadContext ctx, int version)
    {
        vector savedPos = GetPosition();
        if (!super.OnStoreLoad(ctx, version))
            return false;
        if (savedPos[0] == 0.0 && savedPos[2] == 0.0)
            return true;
        vector loadedPos = GetPosition();
        float dx = loadedPos[0] - savedPos[0];
        float dz = loadedPos[2] - savedPos[2];
        if ((dx * dx) + (dz * dz) > 25.0)
            SetPosition(savedPos);
        return true;
    }

    override void EEInit()
    {
        super.EEInit();
        LFPG_QueuePlayerSync();
    }

    override void OnReconnect()
    {
        super.OnReconnect();
        LFPG_QueuePlayerSync();
    }

    protected void LFPG_QueuePlayerSync()
    {
        // FIX M-2: delay configurable
        int delayMs = 2000;
        LFPG_GroupManager mgrInit = LFPG_GroupManager.Get();
        if (mgrInit)
        {
            LFPG_TerritoryConfig cfgInit = mgrInit.GetConfig();
            if (cfgInit && cfgInit.m_PlayerSyncDelayMs > 0)
                delayMs = cfgInit.m_PlayerSyncDelayMs;
        }
        // Retire outdated callbacks for this player only. Removing the global
        // callback from the queue would affect other players joining as well.
        m_LFPG_SyncGeneration = m_LFPG_SyncGeneration + 1;
        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(LFPG_DelayedPlayerSync, delayMs, false, this, m_LFPG_SyncGeneration);
    }
    #endif

    // RPCs via PlayerBase: permite enviar/recibir sin depender de la flag entity
    // Server: rutea C2S RPCs (Leave, Kick, Transfer, RequestData) al GroupManager
    // Client: rutea S2C RPCs (LightweightSync, GroupDissolved) al ClientGroupCache
    override void OnRPC(PlayerIdentity sender, int rpc_type, ParamsReadContext ctx)
    {
        super.OnRPC(sender, rpc_type, ctx);

        // Solo RPCs de nuestro rango
        if (rpc_type < 74521600 || rpc_type > 74521699)
            return;

        // SERVER: C2S RPCs enviados via PlayerBase (UI: leave, kick, transfer, requestdata)
        #ifdef SERVER
        if (sender)
        {
            LFPG_GroupManager mgr = LFPG_GroupManager.Get();
            if (mgr)
            {
                mgr.HandleRPC(sender, rpc_type, ctx, null);
            }
        }
        #endif

        // CLIENT: S2C RPCs enviados via PlayerBase (reconnect sync, dissolve)
        if (!GetGame().IsDedicatedServer())
        {
            LFPG_ClientGroupCache.HandleClientRPC(rpc_type, ctx, null);
        }
    }
};

// Funcion global para el CallLater (no se puede pasar metodo de modded class)
#ifdef SERVER
void LFPG_DelayedPlayerSync(PlayerBase player, int generation)
{
    if (!player)
        return;
    if (generation != player.m_LFPG_SyncGeneration)
        return;

    PlayerIdentity identity = player.GetIdentity();
    if (!identity)
        return;

    string playerUID = identity.GetPlainId();

    LFPG_GroupManager mgr = LFPG_GroupManager.Get();
    if (!mgr)
        return;

    // A configured 500 ms sync can precede the one-second storage audit.
    // Retry through the same identity, generation and disconnect checks.
    if (!mgr.IsBootAuditDone())
    {
        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(LFPG_DelayedPlayerSync, 1000, false, player, generation);
        return;
    }
    mgr.OnPlayerJoined(playerUID, player);
}
#endif
