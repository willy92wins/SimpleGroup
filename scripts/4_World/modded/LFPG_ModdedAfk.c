// ============================================================================
// LFPG_ModdedAfk.c - 4_World/modded
// Server hooks that feed LFPG_AfkGuard. The penalty itself is applied in
// LFPG_ModdedPlayerBase (OnScheduledTick).
// ============================================================================

#ifdef SERVER
modded class AnimatedActionBase
{
    override void End(ActionData action_data)
    {
        // Read before super, which clears the flag.
        if (action_data && action_data.m_WasActionStarted && action_data.m_Player && action_data.m_Player.m_LFPG_Afk)
        {
            string deed = ClassName();
            if (action_data.m_Target && action_data.m_Target.GetObject())
                deed = deed + "|" + action_data.m_Target.GetObject().ToString();
            if (action_data.m_MainItem)
                deed = deed + "|" + action_data.m_MainItem.ToString();
            action_data.m_Player.m_LFPG_Afk.OnDeed(deed);
        }
        super.End(action_data);
    }
};

modded class Weapon_Base
{
    override void EEFired(int muzzleType, int mode, string ammoType)
    {
        super.EEFired(muzzleType, mode, ammoType);
        PlayerBase shooter = PlayerBase.Cast(GetHierarchyRootPlayer());
        if (shooter && shooter.m_LFPG_Afk)
            shooter.m_LFPG_Afk.OnPlayed();
    }
};

modded class StomachMdfr
{
    override void OnTick(PlayerBase player, float deltaT)
    {
        if (!player.m_LFPG_Afk || !player.m_LFPG_Afk.m_Penalized)
        {
            super.OnTick(player, deltaT);
            return;
        }
        float energy = player.GetStatEnergy().Get();
        float water = player.GetStatWater().Get();
        super.OnTick(player, deltaT);
        player.m_LFPG_Afk.m_DigestedEnergy = player.GetStatEnergy().Get() - energy;
        player.m_LFPG_Afk.m_DigestedWater = player.GetStatWater().Get() - water;
    }
};
#endif
