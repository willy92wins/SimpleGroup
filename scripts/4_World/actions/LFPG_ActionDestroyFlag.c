// ============================================================================
// LFPG_ActionDestroyFlag.c - 4_World/actions
// Accion: cualquier jugador desmonta la bandera T1/T2 con hachuela -> disuelve grupo
// y suelta al suelo la tela, todo lo que hubiera en sus huecos y los
// materiales de la receta (T1: kit; T2: kit + mejora T1->T2).
// La T3 no se puede desmontar con hachuela (ni cliente ni servidor).
// Se activa manteniendo pulsado el clic izquierdo con la hachuela en las manos
// (ContinuousDefaultActionInput), con la animacion vanilla de desmontar.
// FIX 3: Client usa Cache
// ============================================================================

class LFPG_ActionDestroyFlagCB extends ActionContinuousBaseCB
{
    override void CreateActionComponent()
    {
        m_ActionData.m_ActionComponent = new CAContinuousTime(5.0);
    }
};

class LFPG_ActionDestroyFlag extends ActionContinuousBase
{
    void LFPG_ActionDestroyFlag()
    {
        m_CallbackClass = LFPG_ActionDestroyFlagCB;
        // Same full-body dismantle animation vanilla uses for an axe in
        // ActionDismantlePart (actiondismantlepart.c:28-30,136-144).
        m_CommandUID = DayZPlayerConstants.CMD_ACTIONFB_DISASSEMBLE;
        m_FullBody = true;
        m_StanceMask = DayZPlayerConstants.STANCEMASK_ERECT;
        string text = "#STR_LFPG_ACTION_DESTROY_FLAG";
        m_Text = text;
    }

    override void CreateConditionComponents()
    {
        m_ConditionItem = new CCINonRuined;
        m_ConditionTarget = new CCTCursor(5.0);
    }

    override bool UseMainItem()
    {
        return true;
    }

    override typename GetInputType()
    {
        // Left click with the hatchet in hands, holding it down, like the
        // vanilla ActionDismantlePart and the LFPG flag upgrades.
        return ContinuousDefaultActionInput;
    }

    // Vanilla ActionDismantlePart disables leaning and freelook for the
    // dismantle animation (actiondismantlepart.c:64-72).
    override bool CanBeUsedLeaning()
    {
        return false;
    }

    override bool CanBeUsedInFreelook()
    {
        return false;
    }

    override bool HasTarget()
    {
        return true;
    }

    override bool HasProgress()
    {
        return true;
    }

    override bool MainItemAlwaysInHands()
    {
        return true;
    }


    override bool ActionCondition(PlayerBase player, ActionTarget target, ItemBase item)
    {
        if (!player || !target)
            return false;

        Object targetObj = target.GetObject();
        if (!targetObj)
            return false;

        LFPG_FlagBase flag = LFPG_FlagBase.Cast(targetObj);
        if (!flag)
            return false;

        // T3 is no longer destroyed with a hatchet: only T1 and T2 can be dismantled.
        // Checked before the client/server split so the action is not offered on a T3
        // on either side, and OnFinishProgressServer re-runs this guard on the server.
        if (flag.GetTier() > 2)
            return false;

        // Necesita Hatchet/Axe en manos (ambos lados) — FIX M-14 via ToolMatcher
        EntityAI itemInHands = player.GetHumanInventory().GetEntityInHands();
        if (!itemInHands)
            return false;
        if (itemInHands != item || item.IsRuined())
            return false;

        if (!LFPG_IsHatchet(itemInHands))
            return false;

        // Any player with a hatchet can dismantle a T1 or T2, whoever placed it and
        // whatever group it belongs to (owner decision 2026-12-19).
        if (!GetGame().IsDedicatedServer())
            return true;

        // Server-side
        if (!LFPG_ActionGuards.IsPlayerNearTarget(player, targetObj))
            return false;

        if (!player.GetIdentity())
            return false;

        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (!mgr || !mgr.CanMutateGroups())
            return false;

        return true;
    }

    override void OnFinishProgressServer(ActionData action_data)
    {
        if (!action_data || !action_data.m_Target || !action_data.m_MainItem)
            return;
        if (action_data.m_MainItem.IsRuined())
            return;
        if (!ActionCondition(action_data.m_Player, action_data.m_Target, action_data.m_MainItem))
            return;

        super.OnFinishProgressServer(action_data);

        LFPG_FlagBase flag = LFPG_FlagBase.Cast(action_data.m_Target.GetObject());
        if (!flag)
            return;
        if (flag.GetTier() > 2)
            return;

        PlayerBase player = action_data.m_Player;
        if (!player)
            return;

        PlayerIdentity identity = player.GetIdentity();
        if (!identity)
            return;

        string playerUID = identity.GetPlainId();
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (!mgr)
            return;

        // The flag's own group dissolves, whoever dismantles it. Dismantling a duplicate
        // or an unregistered flag must never dissolve the real flag's group.
        string groupID = flag.GetGroupID();
        if (groupID != "" && mgr.GetGroupFlag(groupID) == flag)
        {
            int reason = LFPG_DISSOLVE_FLAG_DELETED;
            LFPG_GroupData group = mgr.GetGroupByPlayer(playerUID);
            if (group && group.m_GroupID == groupID && group.IsLeader(playerUID))
                reason = LFPG_DISSOLVE_LEADER_DESTROY;
            // Anybody can dismantle it: without the player, the group history could
            // only say that the flag expired or was destroyed.
            mgr.DissolveGroup(groupID, reason, playerUID);
        }
        else
        {
            mgr.ReleaseUnregisteredFlag(flag);
        }

        int tier = flag.GetTier();

        // Everything in any slot goes to the ground instead of with the pole: the vanilla
        // flag (Material_FPole_Flag) and any upgrade material still attached. The T3 locks
        // that slot while the flag is raised, so every slot is unlocked before its drop.
        DropFlagAttachments(flag, groupID);

        // The materials spent on the flag come back next to it: the T1 kit (also present
        // on a T2) and, on the T2, the T1 -> T2 upgrade materials. They are created once,
        // server side, after the leader/group guards above passed, and the flag is deleted
        // in this same call.
        // The Rag is the cloth that always falls on both tiers: T1 draws its rag as a mesh of
        // the model (docs/T1-MODELS.md:46) and consumes one Rag in its kit recipe, and the T2
        // keeps that same Rag. A vanilla Flag_Base in Material_FPole_Flag only exists when the
        // player attached one (T1 has no such slot, config.cpp:242-247; the T2 slot,
        // config.cpp:282, is empty until then), so it falls whenever attached via the loop above.
        vector dropBase = flag.GetPosition();
        int dropIndex = 0;
        DropMaterial(LFPG_ActionGuards.T1_KIT_STICK_CLASS, LFPG_ActionGuards.T1_KIT_STICK_COUNT, false, dropBase, dropIndex, groupID);
        dropIndex = dropIndex + 1;
        DropMaterial(LFPG_ActionGuards.T1_KIT_RAG_CLASS, LFPG_ActionGuards.T1_KIT_RAG_COUNT, false, dropBase, dropIndex, groupID);
        dropIndex = dropIndex + 1;
        if (tier == 2)
        {
            // WoodenPlank (varStackMax=10) and Nail (varQuantityMax=99) are stackable: one
            // object carries the whole amount through SetQuantity.
            DropMaterial(LFPG_ActionGuards.T2_RECIPE_LOG_CLASS, LFPG_ActionGuards.T2_RECIPE_LOG_COUNT, false, dropBase, dropIndex, groupID);
            dropIndex = dropIndex + 1;
            DropMaterial(LFPG_ActionGuards.T2_RECIPE_PLANKS_CLASS, LFPG_ActionGuards.T2_RECIPE_PLANKS_COUNT, true, dropBase, dropIndex, groupID);
            dropIndex = dropIndex + 1;
            DropMaterial(LFPG_ActionGuards.T2_RECIPE_NAILS_CLASS, LFPG_ActionGuards.T2_RECIPE_NAILS_COUNT, true, dropBase, dropIndex, groupID);
            dropIndex = dropIndex + 1;
        }

        flag.SetSkipDissolveOnDelete();
        GetGame().ObjectDelete(flag);
    }

    // Unlocks every attachment slot of the flag and drops whatever is in it next to the
    // flag: the vanilla flag (Material_FPole_Flag) when one is attached, and any upgrade
    // material still stored in a slot. A failed drop is logged and the remaining slots are
    // still processed.
    protected void DropFlagAttachments(LFPG_FlagBase flag, string groupID)
    {
        if (!flag)
            return;
        GameInventory inv = flag.GetInventory();
        if (!inv)
            return;

        int slotCount = inv.GetAttachmentSlotsCount();
        for (int i = 0; i < slotCount; i++)
        {
            int slotId = inv.GetAttachmentSlotId(i);
            EntityAI attachment = inv.FindAttachment(slotId);
            if (!attachment)
                continue;

            // Same unlock the banner drop did for the T3 (LFPG_Flag_T3.c:53-55).
            inv.SetSlotLock(slotId, false);
            if (!inv.DropEntity(InventoryMode.SERVER, flag, attachment))
            {
                string dropErr = "DismantleFlag: could not drop ";
                dropErr = dropErr + attachment.GetType();
                dropErr = dropErr + " from slot ";
                dropErr = dropErr + InventorySlots.GetSlotName(slotId);
                dropErr = dropErr + ", group=";
                dropErr = dropErr + groupID;
                LFPG_Log.Error(dropErr);
            }
        }
    }

    // Creates the amount of one recipe material on the ground next to the flag, following
    // the vanilla construction drop (constructionbase.c:1484-1496): ECE_PLACE_ON_SURFACE at
    // a ring offset, then SetQuantity and PlaceOnSurface. Stackable classes carry the whole
    // count in one object; any other class gets one object per unit. A failed creation is
    // logged and does not stop the remaining objects/materials.
    protected void DropMaterial(string className, int count, bool stackable, vector basePos, int dropIndex, string groupID)
    {
        if (count <= 0)
            return;

        float radius = 0.45;
        float angle = dropIndex * 45.0 * Math.DEG2RAD;
        vector pos;

        if (stackable)
        {
            pos = basePos + Vector(Math.Cos(angle) * radius, 0, Math.Sin(angle) * radius);
            ItemBase stack = ItemBase.Cast(GetGame().CreateObjectEx(className, pos, ECE_PLACE_ON_SURFACE));
            if (!stack)
            {
                LogMaterialDropError(className, groupID);
                return;
            }
            stack.SetQuantity(count);
            stack.PlaceOnSurface();
            return;
        }

        for (int i = 0; i < count; i++)
        {
            pos = basePos + Vector(Math.Cos(angle) * (radius + 0.35 * i), 0, Math.Sin(angle) * (radius + 0.35 * i));
            ItemBase unit = ItemBase.Cast(GetGame().CreateObjectEx(className, pos, ECE_PLACE_ON_SURFACE));
            if (!unit)
            {
                LogMaterialDropError(className, groupID);
                continue;
            }
            // Rag spawns with a full stack of 6 (P:/DZ/gear/consumables/config.cpp:517-519):
            // one unit has to be set explicitly.
            if (unit.HasQuantity())
                unit.SetQuantity(1);
            unit.PlaceOnSurface();
        }
    }

    protected void LogMaterialDropError(string className, string groupID)
    {
        string err = "DismantleFlag: could not create ";
        err = err + className;
        err = err + ", group=";
        err = err + groupID;
        LFPG_Log.Error(err);
    }
};
