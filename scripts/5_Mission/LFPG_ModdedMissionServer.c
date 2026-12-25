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

    // A stored character that wakes up in another group's base is moved out before
    // the player controls it. New characters come through OnClientNewEvent.
    override void OnClientReadyEvent(PlayerIdentity identity, PlayerBase player)
    {
        bool expelled = false;
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (mgr && identity && player && player.IsAlive())
            expelled = mgr.ExpelOnLogin(player, identity.GetPlainId());
        super.OnClientReadyEvent(identity, player);
        if (expelled)
            mgr.WarnExpelled(player);
    }

    override void OnClientDisconnectedEvent(PlayerIdentity identity, PlayerBase player, int logoutTime, bool authFailed)
    {
        if (identity && player)
            player.m_LFPG_LogoutUID = identity.GetPlainId();
        super.OnClientDisconnectedEvent(identity, player, logoutTime, authFailed);
    }

    // The logout can no longer be cancelled here and super saves the character.
    override void PlayerDisconnected(PlayerBase player, PlayerIdentity identity, string uid)
    {
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        // A character that vanilla kills for logging out (unconscious or
        // restrained) stays where it is, with its gear.
        if (mgr && player && player.IsAlive() && !ShouldPlayerBeKilled(player))
        {
            string plainID = player.m_LFPG_LogoutUID;
            if (plainID == "" && player.GetIdentity())
                plainID = player.GetIdentity().GetPlainId();
            mgr.ExpelOnLogout(player, plainID);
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

        // Changes still inside the save window. Not tied to the manager.
        LFPG_UnprotectedDrops.FlushIfDirty();

        LFPG_GroupManager.Destroy();

        super.OnMissionFinish();
    }
};
