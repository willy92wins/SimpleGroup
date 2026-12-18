// Server-side distance for flag actions. CCTCursor trusts the client cursor hit.
class LFPG_ActionGuards
{
    static const float FLAG_ACTION_MAX_DISTANCE = 5.0;

    // T1 kit recipe (LFPG_CraftFlagKitT1): 1 LongWoodenStick + 1 Rag.
    // Also returned when a T1 flag is dismantled.
    static const string T1_KIT_STICK_CLASS = "LongWoodenStick";
    static const int T1_KIT_STICK_COUNT = 1;
    static const string T1_KIT_RAG_CLASS = "Rag";
    static const int T1_KIT_RAG_COUNT = 1;

    // T1 -> T2 upgrade recipe: 1 WoodenLog + 3 WoodenPlank + 10 Nail.
    // The slots are the ones configured on LFPG_Flag_T1 (config.cpp:242-247).
    static const string T2_RECIPE_LOG_CLASS = "WoodenLog";
    static const string T2_RECIPE_LOG_SLOT = "LFPG_FlagLog";
    static const int T2_RECIPE_LOG_COUNT = 1;
    static const string T2_RECIPE_PLANKS_CLASS = "WoodenPlank";
    static const string T2_RECIPE_PLANKS_SLOT = "LFPG_FlagPlanks";
    static const int T2_RECIPE_PLANKS_COUNT = 3;
    static const string T2_RECIPE_NAILS_CLASS = "Nail";
    static const string T2_RECIPE_NAILS_SLOT = "LFPG_FlagNailsT2";
    static const int T2_RECIPE_NAILS_COUNT = 10;

    static bool IsPlayerNearTarget(PlayerBase player, Object targetObj)
    {
        if (!player)
            return false;
        if (!targetObj)
            return false;

        vector playerPos = player.GetPosition();
        vector targetPos = targetObj.GetPosition();
        float maxDist = FLAG_ACTION_MAX_DISTANCE;
        float maxDistSq = maxDist * maxDist;
        float distSq = vector.DistanceSq(playerPos, targetPos);
        if (distSq > maxDistSq)
            return false;

        return true;
    }

    // The player belongs to the flag's group: the client reads its group cache (as the invite
    // action does), the server the group manager. Upgrades are offered only to members, so a
    // player of another group holding the upgrade tool keeps Raise/Lower on a stocked flag.
    static bool IsPlayerInFlagGroup(PlayerBase player, LFPG_FlagBase flag)
    {
        if (!player || !flag)
            return false;

        if (!GetGame().IsDedicatedServer())
        {
            if (!LFPG_ClientGroupCache.HasGroup())
                return false;
            return LFPG_ClientGroupCache.IsFlagAtPosition(flag.GetPosition());
        }

        PlayerIdentity identity = player.GetIdentity();
        if (!identity)
            return false;

        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (!mgr)
            return false;

        string groupID = mgr.GetPlayerGroupID(identity.GetPlainId());
        if (groupID == "")
            return false;
        if (groupID != flag.GetGroupID())
            return false;

        // Only the group's registered flag can be upgraded (UpgradeFlag), so a duplicate keeps Raise/Lower.
        return mgr.IsOwnedRegisteredFlag(flag);
    }

    // Upgrades and Raise/Lower share these checks on both sides.
    // CfgSlots limits each material stack to the amount consumed by the upgrade.
    static bool HasUpgradeQuantity(LFPG_FlagBase flag, string slotName, int required)
    {
        ItemBase material = ItemBase.Cast(flag.FindAttachmentBySlotName(slotName));
        if (!material)
            return false;

        return material.GetQuantity() >= required;
    }

    static bool HasT2UpgradeMaterials(LFPG_FlagBase flag)
    {
        if (!flag)
            return false;
        if (!HasUpgradeQuantity(flag, T2_RECIPE_LOG_SLOT, T2_RECIPE_LOG_COUNT))
            return false;
        if (!HasUpgradeQuantity(flag, T2_RECIPE_PLANKS_SLOT, T2_RECIPE_PLANKS_COUNT))
            return false;
        return HasUpgradeQuantity(flag, T2_RECIPE_NAILS_SLOT, T2_RECIPE_NAILS_COUNT);
    }

    static bool HasT3UpgradeMaterials(LFPG_FlagBase flag)
    {
        if (!flag)
            return false;
        if (!HasUpgradeQuantity(flag, "LFPG_FlagLogsT3", 3))
            return false;
        if (!flag.FindAttachmentBySlotName("LFPG_FlagRope"))
            return false;
        if (!HasUpgradeQuantity(flag, "LFPG_FlagNails", 60))
            return false;
        if (!HasUpgradeQuantity(flag, "LFPG_FlagStones", 10))
            return false;
        if (!HasUpgradeQuantity(flag, "LFPG_FlagPlatePieces", 4))
            return false;

        string slotBanner = "Material_FPole_Flag";
        EntityAI banner = flag.FindAttachmentBySlotName(slotBanner);
        if (!banner || banner.IsRuined())
            return false;

        return true;
    }
};
