// ============================================================================
// LFPG_ModdedMissionServer.c - 5_Mission
// Init del GroupManager en el server
// ============================================================================

modded class MissionServer
{
    override void OnInit()
    {
        // FIX I-12: Crear singleton ANTES de super.OnInit para que cualquier
        // BBB/Item callback disparado durante la carga inicial tenga acceso al manager.
        LFPG_GroupManager.Create();

        super.OnInit();

        // Init despues de super (usa JsonFileLoader / config loading que necesitan estar listos)
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (mgr)
        {
            mgr.Init();
        }

        LFPG_Log.Info("MissionServer initialized.");
    }

    // SPEC-V2 §1.5: only a character loaded from the database is the one the
    // queued admin edits were addressed to (missionserver.c:619 ready, :653
    // reconnect during logout). Marked before super, so a mission or mod
    // that throws inside these events cannot hide it; a new character
    // (OnClientNewEvent, :569) stays unmarked even if that event throws.
    override void OnClientReadyEvent(PlayerIdentity identity, PlayerBase player)
    {
        if (player)
            player.m_LFPG_SavedCharacter = true;
        super.OnClientReadyEvent(identity, player);
    }

    override void OnClientReconnectEvent(PlayerIdentity identity, PlayerBase player)
    {
        if (player)
            player.m_LFPG_SavedCharacter = true;
        super.OnClientReconnectEvent(identity, player);
    }

    // Identity can already be gone when PlayerDisconnected runs, so its
    // Steam64 and name are kept on the player when the logout starts.
    override void OnClientDisconnectedEvent(PlayerIdentity identity, PlayerBase player, int logoutTime, bool authFailed)
    {
        if (identity && player)
        {
            player.m_LFPG_LogoutPlainId = identity.GetPlainId();
            player.m_LFPG_LogoutName = identity.GetName();
        }
        super.OnClientDisconnectedEvent(identity, player, logoutTime, authFailed);
    }

    // Logout finished: the character is still intact before super saves it.
    override void PlayerDisconnected(PlayerBase player, PlayerIdentity identity, string uid)
    {
        LFPG_GroupManager mgrDisc = LFPG_GroupManager.Get();
        if (mgrDisc && player)
        {
            string plainId = player.m_LFPG_LogoutPlainId;
            string discName = player.m_LFPG_LogoutName;
            PlayerIdentity discIdentity = player.GetIdentity();
            if (discIdentity)
            {
                plainId = discIdentity.GetPlainId();
                discName = discIdentity.GetName();
            }
            mgrDisc.OnPlayerDisconnecting(player, plainId, discName);
        }
        super.PlayerDisconnected(player, identity, uid);
    }

    override void OnMissionFinish()
    {
        // Guardar estado final antes de apagar
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (mgr)
        {
            // El orden importa: marcar el apagado ANTES del save. Si el engine
            // borra entidades durante el teardown, cada EEDelete intentaria
            // disolver su grupo y el save final escribiria un fichero vacio.
            mgr.SetShuttingDown();
            mgr.SaveGroupsIfDirty();
            // Vehicle keys were captured from live vehicles during the session;
            // nothing is resolved from entities here.
            mgr.SaveVehicleQueuesIfDirty();
            // Events buffered since the last poll, the final save's included.
            mgr.FlushEventsOnShutdown();
        }

        LFPG_GroupManager.Destroy();

        super.OnMissionFinish();
    }
};
