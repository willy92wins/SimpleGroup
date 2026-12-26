// ============================================================================
// LFPG_AfkGuard.c - 4_World/managers
// Players who stop playing use food and water faster (config m_Afk*).
//
// Only the server decides, and never from key presses or camera movement: a
// script can fake those. What counts as playing is something new:
//   - reaching a place that is not one of the last ones visited;
//   - finishing an action, or moving an item in or out of the inventory, that
//     is not one of the last ones done;
//   - firing a weapon.
// Jumping, circling, opening and closing a door or dropping and picking up the
// same item repeat what is already remembered, so they do not count.
// ============================================================================

#ifdef SERVER
const float LFPG_AFK_CHECK_SEC = 10.0;
const float LFPG_AFK_SPOT_METERS = 25.0;
const int LFPG_AFK_SPOTS = 10;
const int LFPG_AFK_DEEDS = 20;
// While penalized, each sign of playing is good for this long.
const float LFPG_AFK_CREDIT_SEC = 60.0;

class LFPG_AfkState
{
    float m_IdleSec;
    float m_PlayedSec;
    bool m_Penalized;
    float m_ExtraFactor;
    // Digested during the current tick, so that eating does not hide the use.
    float m_DigestedEnergy;
    float m_DigestedWater;
    ref array<vector> m_Spots;
    ref array<string> m_Deeds;

    void LFPG_AfkState()
    {
        m_Spots = new array<vector>;
        m_Deeds = new array<string>;
    }

    void OnPlayed()
    {
        m_IdleSec = 0;
    }

    void OnDeed(string deed)
    {
        if (m_Deeds.Find(deed) >= 0)
            return;
        if (m_Deeds.Count() >= LFPG_AFK_DEEDS)
            m_Deeds.RemoveOrdered(0);
        m_Deeds.Insert(deed);
        m_IdleSec = 0;
    }

    void OnPosition(vector pos)
    {
        float limitSq = LFPG_AFK_SPOT_METERS * LFPG_AFK_SPOT_METERS;
        int i;
        for (i = 0; i < m_Spots.Count(); i = i + 1)
        {
            vector spot = m_Spots.Get(i);
            float dx = pos[0] - spot[0];
            float dz = pos[2] - spot[2];
            if ((dx * dx) + (dz * dz) < limitSq)
                return;
        }
        if (m_Spots.Count() >= LFPG_AFK_SPOTS)
            m_Spots.RemoveOrdered(0);
        m_Spots.Insert(pos);
        m_IdleSec = 0;
    }
};

class LFPG_AfkGuard
{
    // By player id, so that reconnecting does not clear the penalty.
    protected static ref map<string, ref LFPG_AfkState> s_States;

    // Every LFPG_AFK_CHECK_SEC for each living player.
    static void Check(PlayerBase player, float elapsed)
    {
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (!mgr)
            return;
        LFPG_TerritoryConfig config = mgr.GetConfig();
        if (!config || config.m_AfkMinutes <= 0 || config.m_AfkConsumptionMultiplier <= 1.0)
            return;
        PlayerIdentity identity = player.GetIdentity();
        if (!identity)
            return;

        LFPG_AfkState state = player.m_LFPG_Afk;
        if (!state)
        {
            string uid = identity.GetPlainId();
            if (uid == "")
                return;
            if (!s_States)
                s_States = new map<string, ref LFPG_AfkState>;
            if (!s_States.Find(uid, state))
            {
                state = new LFPG_AfkState();
                s_States.Set(uid, state);
            }
            player.m_LFPG_Afk = state;
        }

        // Someone who cannot act is not away: their time stands still.
        if (player.IsUnconscious() || player.IsRestrained())
            return;

        state.m_IdleSec = state.m_IdleSec + elapsed;
        state.OnPosition(player.GetWorldPosition());

        if (!state.m_Penalized)
        {
            if (state.m_IdleSec < config.m_AfkMinutes * 60.0)
                return;
            state.m_Penalized = true;
            state.m_PlayedSec = 0;
            state.m_ExtraFactor = config.m_AfkConsumptionMultiplier - 1.0;
            LFPG_Log.Info("AFK: " + identity.GetPlainId() + " penalized, food and water x" + config.m_AfkConsumptionMultiplier.ToString());
            mgr.SendErrorToPlayer(identity, player, "#STR_LFPG_AFK_ON");
            return;
        }

        if (state.m_IdleSec < LFPG_AFK_CREDIT_SEC)
            state.m_PlayedSec = state.m_PlayedSec + elapsed;
        else
            state.m_PlayedSec = Math.Max(0, state.m_PlayedSec - elapsed);
        if (state.m_PlayedSec < config.m_AfkRecoverMinutes * 60.0)
            return;
        state.m_Penalized = false;
        LFPG_Log.Info("AFK: " + identity.GetPlainId() + " is playing again, penalty removed");
        mgr.SendErrorToPlayer(identity, player, "#STR_LFPG_AFK_OFF");
    }

    static PlayerBase OwnerOf(EntityAI owner)
    {
        if (!owner)
            return null;
        PlayerBase player = PlayerBase.Cast(owner);
        if (player)
            return player;
        return PlayerBase.Cast(owner.GetHierarchyRootPlayer());
    }
};
#endif
