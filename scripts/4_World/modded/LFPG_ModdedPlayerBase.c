// ============================================================================
// LFPG_ModdedPlayerBase.c - 4_World/modded
// A new player runs EEInit; a reconnect during logout reuses the entity
// and runs OnReconnect instead. Both need the delayed server snapshot.
// ============================================================================

modded class PlayerBase
{
    // Server only: identity data kept when the logout starts (the identity
    // can be gone when it finishes). Used by the admin disconnect snapshot.
    string m_LFPG_LogoutPlainId;
    string m_LFPG_LogoutName;
    // Server only: set when this character was loaded from the database
    // (OnClientReadyEvent / OnClientReconnectEvent). A character without it
    // is new (first spawn, respawn after death, wipe): queued admin edits
    // addressed by path to the old one end in not_found "character changed".
    bool m_LFPG_SavedCharacter;

    #ifdef SERVER
    int m_LFPG_SyncGeneration;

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

    mgr.OnPlayerJoined(playerUID, player);
}
#endif
