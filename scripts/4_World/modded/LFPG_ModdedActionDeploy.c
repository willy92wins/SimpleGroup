// ============================================================================
// LFPG_ModdedActionDeploy.c - 4_World/modded
//
// Universal deploy-action gate para enforcement de territorio.
//
// Target: `ActionDeployObject` (base vanilla). Por herencia esto captura:
//   - ActionDeployObject           (vanilla, kits simples)
//   - ActionPlaceObject            (vanilla: ActionPlaceObject extends ActionDeployObject)
//   - LFPG_ActionPlaceGeneric      (LFPowerGrid: extends ActionPlaceObject)
//   - LFPG_ActionPlaceLogicGate    (LFPowerGrid: extends LFPG_ActionPlaceGeneric)
//   - Cualquier mod que herede por la misma rama
//
// Por que aqui y no en Hologram:
//   Vanilla ActionDeployObject.ActionCondition ya consulta Hologram.IsColliding(),
//   pero mods tipo "Build Everywhere" override SetIsColliding(false) → nuestra
//   marca de bloqueo se pierde. Aqui chequeamos LFPG DIRECTAMENTE, independiente
//   del estado de colision del hologram. Nadie puede bypasear esto sin modar
//   explicitamente el ActionCondition de vanilla.
//
// Capas:
//   1. ActionCondition (client)       → click no dispara la action si LFPG bloquea
//   2. ActionConditionContinue (srv)  → action aborta mid-progress si server ve estado invalido
//
// Resultado: nunca se llega a OnFinishProgressServer → nunca se llama
// item.OnPlacementComplete() → el CreateObjectEx del kit nunca ejecuta.
// No hace falta modar LFPG_KitBase ni ninguna clase mod-especifica.
//
// Reglas basadas en dos whitelists configurables (ver LFPG_TerritoryConfig v3+):
//   - Lista A (NoBaseRequired): placeable sin grupo/zona propia, pero bloqueado
//     en territorio ajeno. Default incluye LFPG_FlagKit_T1.
//   - Lista B (Unrestricted): placeable en cualquier parte, incluyendo ajeno.
//     Vacia por defecto.
// Prioridad: Lista B gana si el item esta en ambas.
// ============================================================================

modded class ActionDeployObject
{
    override void OnFinishProgressServer(ActionData action_data)
    {
        if (!action_data || !action_data.m_Player || !action_data.m_MainItem)
            return;
        LFPG_FlagKit_T1 flagKit = LFPG_FlagKit_T1.Cast(action_data.m_MainItem);
        PlaceObjectActionData placement = PlaceObjectActionData.Cast(action_data);
        if (flagKit)
        {
            if (!placement)
                return;
            if (!flagKit.CanBePlaced(action_data.m_Player, placement.m_Position))
            {
                placement.m_AlreadyPlaced = false;
                LFPG_GroupManager kitMgr = LFPG_GroupManager.Get();
                if (kitMgr)
                {
                    if (!kitMgr.CanMutateGroups())
                        kitMgr.SendGroupsUnavailable(action_data.m_Player);
                    else
                    {
                        PlayerIdentity kitIdentity = action_data.m_Player.GetIdentity();
                        kitMgr.SendErrorToPlayer(kitIdentity, action_data.m_Player, "#STR_LFPG_ERR_TERRITORY_BLOCKED");
                        if (kitIdentity)
                        {
                            string kitUID = kitIdentity.GetPlainId();
                            kitMgr.RecordBuildBlocked(kitUID, kitMgr.GetPlayerGroupID(kitUID), "flag", LFPG_BLOCK_NONE);
                        }
                    }
                }
                return;
            }
        }
        super.OnFinishProgressServer(action_data);
        // Vanilla marks placement complete BEFORE OnPlacementComplete and deletes
        // basebuilding kits in OnEndServer. A failed spawn must retain the kit.
        if (flagKit && !flagKit.DidPlaceSuccessfully())
            placement.m_AlreadyPlaced = false;
    }

    // ------------------------------------------------------------------------
    // CLIENT: click no dispara la action si LFPG bloquea
    // ------------------------------------------------------------------------
    override bool ActionCondition(PlayerBase player, ActionTarget target, ItemBase item)
    {
        if (!g_Game.IsDedicatedServer())
        {
            if (player && player.IsPlacingLocal() && item)
            {
                Hologram holoLocal = player.GetHologramLocal();
                if (holoLocal)
                {
                    vector pos = holoLocal.GetProjectionPosition();
                    // An unplaced projection sits at the origin: leave it to vanilla.
                    if (pos != vector.Zero && LFPG_IsDeployBlockedClient(item, pos))
                    {
                        // Same throttle as the hologram when both see the denial.
                        if (LFPG_FlagKit_T1.Cast(item) && LFPG_ClientGroupCache.IsNoBaseRequiredCached(item))
                            LFPG_ClientGroupCache.NotifyPlacementBlocked(LFPG_BLOCK_OTHER_TERRITORY);
                        return false;
                    }
                }
            }
        }
        return super.ActionCondition(player, target, item);
    }

    // ------------------------------------------------------------------------
    // SERVER: action aborta mid-progress si LFPG bloquea
    // Anti-cheat: aunque el cliente bypasee ActionCondition, server re-valida.
    // ------------------------------------------------------------------------
    override bool ActionConditionContinue(ActionData action_data)
    {
        // SG-19 (#20): digging a garden is an ActionDeployObject whose main item is
        // the tool, not the plot. The plot has its own gate (garden limit, own and
        // foreign territory) in LFPG_ModdedGardenPlot; the furniture gate here would
        // judge the shovel against the furniture limit.
        if (ActionDigGardenPlot.Cast(this))
            return super.ActionConditionContinue(action_data);

        if (g_Game.IsDedicatedServer())
        {
            if (action_data && action_data.m_Player && action_data.m_Player.IsPlacingServer() && action_data.m_MainItem)
            {
                LFPG_GroupManager kitMgr = LFPG_GroupManager.Get();
                LFPG_FlagKit_T1 flagKit = LFPG_FlagKit_T1.Cast(action_data.m_MainItem);
                if (flagKit && kitMgr && !kitMgr.CanMutateGroups())
                {
                    kitMgr.SendGroupsUnavailable(action_data.m_Player);
                    return false;
                }
                Hologram holoServer = action_data.m_Player.GetHologramServer();
                if (holoServer)
                {
                    vector pos = holoServer.GetProjectionPosition();
                    bool blocked = LFPG_IsDeployBlockedServer(action_data.m_Player, action_data.m_MainItem, pos);
                    if (!blocked)
                        blocked = !super.ActionConditionContinue(action_data);

                    // Both the deploy gate and vanilla CanBePlaced can cancel before
                    // OnFinishProgressServer. Only report an actual, reachable overlap.
                    if (blocked && flagKit && kitMgr && flagKit.LFPG_IsPlacementInReach(action_data.m_Player, pos))
                    {
                        if (kitMgr.IsPositionInTerritory(pos))
                            kitMgr.SendErrorToPlayer(action_data.m_Player.GetIdentity(), action_data.m_Player, LFPG_GetBlockReasonMsg(LFPG_BLOCK_OTHER_TERRITORY));
                    }
                    return !blocked;
                }
            }
        }
        return super.ActionConditionContinue(action_data);
    }
}

// ============================================================================
// Helpers de chequeo LFPG — fuera de la modded class para poder reusarlos
// si hace falta (Hologram, otros puntos futuros).
// ============================================================================

// Devuelve true si la deploy debe bloquearse. Client-side: usa el cache.
bool LFPG_IsDeployBlockedClient(ItemBase item, vector pos)
{
    if (!item)
        return false;

    // The server is authoritative while its configurable exclusions are unknown.
    if (!LFPG_ClientGroupCache.s_PlacementRulesReceived)
        return false;
    if (LFPG_ClientGroupCache.IsFurniturePlacementExemptCached(item))
        return false;

    // Lista B: sin restriccion alguna (prioridad sobre lista A)
    if (LFPG_ClientGroupCache.IsUnrestrictedCached(item))
        return false;

    // Lista A: placement sin grupo/zona propia, pero bloqueado en ajena
    if (LFPG_ClientGroupCache.IsNoBaseRequiredCached(item))
    {
        // Solo bloquea si cae dentro de territorio ajeno
        if (LFPG_ClientGroupCache.HasGroup())
            return LFPG_ClientGroupCache.IsNearOtherTerritory(pos);
        // Sin grupo: comparar contra cualquier territorio (seria "ajeno" por defecto)
        return LFPG_ClientGroupCache.IsNearOtherTerritory(pos);
    }

    // Regla estandar: requiere grupo + zona propia + territorio ajeno no + limite OK
    if (!LFPG_ClientGroupCache.HasGroup())
        return true;

    // A construction kit may go anywhere in the territory and takes no slot.
    if (!LFPG_ClientGroupCache.IsInPlacementZone(pos, item))
        return true;

    if (LFPG_ClientGroupCache.IsNearOtherTerritory(pos))
        return true;

    // Over the furniture limit the placement goes ahead unprotected (OnPlacementComplete).
    return false;
}

// Devuelve true si la deploy debe bloquearse. Server-side: usa el GroupManager.
bool LFPG_IsDeployBlockedServer(PlayerBase player, ItemBase item, vector pos)
{
    if (!player || !item)
        return false;

    LFPG_GroupManager mgr = LFPG_GroupManager.Get();
    if (!mgr)
        return false;

    LFPG_TerritoryConfig cfg = mgr.GetConfig();
    if (!cfg)
        return false;

    // No-drop blacklist wins over list B and list A, including a type on both lists.
    if (LFPG_IsListedDropBlocked(item, player, pos))
        return true;

    if (LFPG_IsFurniturePlacementExempt(item, cfg.m_FurnitureExcludedTypes))
        return false;

    // Lista B: sin restriccion alguna (prioridad sobre lista A)
    if (cfg.IsUnrestricted(item))
        return false;

    PlayerIdentity identity = player.GetIdentity();
    if (!identity)
        return false;

    string playerUID = identity.GetPlainId();
    string groupID = mgr.GetPlayerGroupID(playerUID);

    // Lista A: placement sin grupo/zona propia, pero bloqueado en ajena
    if (cfg.IsNoBaseRequired(item))
    {
        if (groupID != "")
            return mgr.IsPositionInOtherTerritory(pos, groupID);
        // Sin grupo: cualquier territorio existente es ajeno
        return mgr.IsPositionInTerritory(pos);
    }

    // Regla estandar
    if (groupID == "")
        return true;

    // A construction kit may go anywhere in the territory and takes no slot.
    if (!mgr.IsInPlacementZone(playerUID, pos, item))
        return true;

    if (mgr.IsPositionInOtherTerritory(pos, groupID))
        return true;

    // Over the furniture limit the placement goes ahead unprotected (OnPlacementComplete).
    return false;
}

// Hunting traps do not use ActionDeployObject. ActionDeployBase places them at
// the player position plus direction times POSITION_OFFSET when the action has
// no hologram. Only the no-drop blacklist applies here.
modded class ActionDeployHuntingTrap
{
    override bool ActionConditionContinue(ActionData action_data)
    {
        if (g_Game.IsDedicatedServer())
        {
            if (action_data && action_data.m_Player && action_data.m_MainItem)
            {
                vector trapPos = action_data.m_Player.GetPosition();
                vector trapDir = action_data.m_Player.GetDirection();
                trapPos = trapPos + (trapDir * POSITION_OFFSET);
                if (LFPG_IsListedDropBlocked(action_data.m_MainItem, action_data.m_Player, trapPos))
                    return false;
            }
        }
        return super.ActionConditionContinue(action_data);
    }
}
