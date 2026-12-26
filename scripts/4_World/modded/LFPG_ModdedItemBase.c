// ============================================================================
// LFPG_ModdedItemBase.c - 4_World/modded
// Validacion server-side y conteo para items NO-BaseBuildingBase
//
// FIX D: OnPlacementComplete anti-cheat + conteo
// FIX E: EEItemLocationChanged restriccion de drops
// FIX G-1: Kits con IsBasebuildingKit no incrementan counter (evita leak)
// FIX C-3: Idempotencia via IsTracked/IsGardenTracked
// FIX G-2: Bloqueo de territorio ajeno
// FIX D-13: Skip cuando items caen de vehiculos destruidos
// FIX I-4: Guard explicito para oldLocType UNKNOWN (spawn inicial)
// FIX PLACEMENT:
//   - OnPlacementComplete server envia error especifico via LFPG_GetBlockReasonMsg
//   - Drop flow detecta territorio ajeno (nuevo) y envia error diferenciado
//     (no_group / outside_zone / other_territory / deploy_limit / garden_limit)
// ============================================================================

modded class ItemBase
{
    #ifdef SERVER
    // An item that changes owner, once per move whatever it carries inside.
    override void OnItemLocationChanged(EntityAI old_owner, EntityAI new_owner)
    {
        super.OnItemLocationChanged(old_owner, new_owner);
        PlayerBase before = LFPG_AfkGuard.OwnerOf(old_owner);
        PlayerBase after = LFPG_AfkGuard.OwnerOf(new_owner);
        if (before == after)
            return;
        if (before && before.m_LFPG_Afk)
            before.m_LFPG_Afk.OnDeed("item|" + ToString());
        if (after && after.m_LFPG_Afk)
            after.m_LFPG_Afk.OnDeed("item|" + ToString());
    }
    #endif

    // Set by OnPlacementComplete. The next hands-to-ground move is ignored once.
    protected bool m_LFPG_JustPlaced;
    // Server time of the last over-limit drop; the removal timer checks it is still this drop.
    int m_LFPG_UnprotectedDropMs;
    // True while the item is over the furniture limit. Clients hide the flag icon.
    protected bool m_LFPG_UnprotectedNet;
    // Lifetime max the item had before LFPG_StartUnprotected lowered it; 0 when unknown.
    protected float m_LFPG_LifeMaxBefore;

    void ItemBase()
    {
        m_LFPG_UnprotectedNet = false;
        string varUnprotected = "m_LFPG_UnprotectedNet";
        RegisterNetSyncVariableBool(varUnprotected);
    }

    bool LFPG_IsUnprotected()
    {
        return m_LFPG_UnprotectedNet;
    }

    // An item left over the limit before a restart keeps its due time.
    override void AfterStoreLoad()
    {
        super.AfterStoreLoad();

        #ifdef SERVER
        int left = LFPG_UnprotectedDrops.Claim(this);
        if (left < 0)
            return;
        LFPG_StartUnprotected(left);
        string loadMsg = "Unprotected drop restored: ";
        loadMsg = loadMsg + GetType();
        loadMsg = loadMsg + " seconds left=" + left.ToString();
        LFPG_Log.Info(loadMsg);
        #endif
    }

    // Helper: single furniture predicate shared with the recount.
    protected bool LFPG_IsFurniture()
    {
        return LFPG_CountsAsFurniture(this, false);
    }

    // Helper: determina si este item debe contar como plot (garden) en vez de mueble
    // Requiere: EnableGreenhouseAsPlot=true, EnablePlots=true, item en GreenhouseWhitelist
    protected bool LFPG_IsGreenhousePlot()
    {
        LFPG_GroupManager mgrGH = LFPG_GroupManager.Get();
        if (!mgrGH)
            return false;

        LFPG_TerritoryConfig cfgGH = mgrGH.GetConfig();
        if (!cfgGH)
            return false;

        return cfgGH.IsGreenhouse(this);
    }

    // Validacion server-side y conteo para items no-BBB
    override void OnPlacementComplete(Man player, vector position = "0 0 0", vector orientation = "0 0 0")
    {
        super.OnPlacementComplete(player, position, orientation);

        #ifdef SERVER
        if (IsInherited(BaseBuildingBase))
            return;
        if (IsInherited(GardenPlot))
            return;

        string flagBaseClass = "LFPG_FlagBase";
        if (IsKindOf(flagBaseClass))
            return;

        // v3+: items en Lista A o B gestionan su placement fuera de este flujo
        // (Lista A = reglas propias via CanBePlaced; Lista B = sin restriccion).
        // Early-return para no contar ni validar como mueble.
        LFPG_GroupManager mgrCfg = LFPG_GroupManager.Get();
        if (mgrCfg)
        {
            LFPG_TerritoryConfig cfgEarly = mgrCfg.GetConfig();
            if (cfgEarly && LFPG_IsFurniturePlacementExempt(this, cfgEarly.m_FurnitureExcludedTypes))
            {
                // Vanilla moves a placed hand item to ground after this callback.
                // Do not reinterpret that move as a list-A drop in foreign land.
                InventoryLocation exemptLoc = new InventoryLocation;
                if (GetInventory().GetCurrentInventoryLocation(exemptLoc) && exemptLoc.GetType() == InventoryLocationType.HANDS)
                    m_LFPG_JustPlaced = true;
                return;
            }
            if (cfgEarly && (cfgEarly.IsNoBaseRequired(this) || cfgEarly.IsUnrestricted(this)))
                return;
        }

        // Basebuilding kits do not count as furniture, and neither does the
        // construction they spawn (LFPG_IsConstruction): constructions are bound only
        // by the build radius, checked in LFPG_IsDeployBlockedServer.
        if (IsBasebuildingKit())
            return;

        // Placement counts a tent that is still packed. TryPitch runs after super.
        if (!LFPG_CountsAsFurniture(this, true))
            return;

        // ActionPlaceObject still holds the item in hands here and moves it to the
        // ground afterwards (after IsBeingPlaced() is cleared). Mark only that pending
        // move; a deployed tent is already on the ground and gets no mark.
        InventoryLocation placedLoc = new InventoryLocation;
        if (GetInventory().GetCurrentInventoryLocation(placedLoc) && placedLoc.GetType() == InventoryLocationType.HANDS)
            m_LFPG_JustPlaced = true;

        PlayerBase pb = PlayerBase.Cast(player);
        if (!pb)
            return;

        PlayerIdentity identity = pb.GetIdentity();
        if (!identity)
            return;

        string playerUID = identity.GetPlainId();
        LFPG_GroupManager mgr = LFPG_GroupManager.Get();
        if (!mgr)
            return;

        string groupID = mgr.GetPlayerGroupID(playerUID);

        if (groupID == "")
        {
            LFPG_Log.Error("Unauthorized ItemBase build by " + playerUID + " - no group. Deleting.");
            mgr.SendErrorToPlayer(identity, pb, LFPG_GetBlockReasonMsg(LFPG_BLOCK_NO_GROUP));
            mgr.RecordBuildBlocked(playerUID, groupID, "deploy", LFPG_BLOCK_NO_GROUP);
            GetGame().ObjectDelete(this);
            return;
        }

        if (!mgr.IsInBuildZone(playerUID, position))
        {
            LFPG_Log.Error("ItemBase build outside zone by " + playerUID + ". Deleting.");
            mgr.SendErrorToPlayer(identity, pb, LFPG_GetBlockReasonMsg(LFPG_BLOCK_OUTSIDE_ZONE));
            mgr.RecordBuildBlocked(playerUID, groupID, "deploy", LFPG_BLOCK_OUTSIDE_ZONE);
            GetGame().ObjectDelete(this);
            return;
        }

        // FIX G-2: Territorio ajeno
        if (mgr.IsPositionInOtherTerritory(position, groupID))
        {
            LFPG_Log.Error("ItemBase build in other territory by " + playerUID + ". Deleting.");
            mgr.SendErrorToPlayer(identity, pb, LFPG_GetBlockReasonMsg(LFPG_BLOCK_OTHER_TERRITORY));
            mgr.RecordBuildBlocked(playerUID, groupID, "deploy", LFPG_BLOCK_OTHER_TERRITORY);
            GetGame().ObjectDelete(this);
            return;
        }

        // Greenhouse routing: si el item esta en la whitelist, contar como garden/plot
        bool isGreenhouse = LFPG_IsGreenhousePlot();

        if (isGreenhouse)
        {
            if (!mgr.CanPlaceGarden(groupID))
            {
                LFPG_Log.Error("Garden/greenhouse limit reached for group " + groupID);
                mgr.SendErrorToPlayer(identity, pb, LFPG_GetBlockReasonMsg(LFPG_BLOCK_GARDEN_LIMIT));
                mgr.RecordBuildBlocked(playerUID, groupID, "deploy", LFPG_BLOCK_GARDEN_LIMIT);
                GetGame().ObjectDelete(this);
                return;
            }

            // FIX C-3: Idempotencia
            if (LFPG_DeployTracker.IsGardenTracked(this))
                return;

            string ghMsg = "Greenhouse counted as plot: ";
            ghMsg = ghMsg + GetType();
            ghMsg = ghMsg + " for group ";
            ghMsg = ghMsg + groupID;
            LFPG_Log.Debug(ghMsg);
            mgr.IncrementGardenCount(groupID);
            LFPG_DeployTracker.TrackGarden(this, groupID);
        }
        else
        {
            // Furniture limit reached: the placement stays, like a drop over the limit.
            if (!mgr.CanDeploy(groupID))
            {
                if (LFPG_DeployTracker.IsTracked(this))
                    return;
                LFPG_LeaveUnprotected(pb);
                mgr.SendErrorToPlayer(identity, pb, "#STR_LFPG_DROP_UNPROTECTED");
                string placeUnprotLog = "Placement over furniture limit left unprotected for ";
                placeUnprotLog = placeUnprotLog + playerUID;
                placeUnprotLog = placeUnprotLog + " (";
                placeUnprotLog = placeUnprotLog + GetType();
                placeUnprotLog = placeUnprotLog + ")";
                LFPG_Log.Info(placeUnprotLog);
                return;
            }

            // FIX C-3: Idempotencia
            if (LFPG_DeployTracker.IsTracked(this))
                return;

            string deployMsg = "Deploy counted: ";
            deployMsg = deployMsg + GetType();
            deployMsg = deployMsg + " for group ";
            deployMsg = deployMsg + groupID;
            LFPG_Log.Debug(deployMsg);
            mgr.IncrementDeployCount(groupID);
            LFPG_DeployTracker.Track(this, groupID);
        }
        #endif
    }

    // Decrementar via tracker map.
    // Si el item fue recogido, EEItemLocationChanged ya hizo Untrack.
    // Aqui Untrack retorna "" -> no double-decrement. Sin allocaciones.
    override void EEDelete(EntityAI parent)
    {
        #ifdef SERVER
        // BBB/Garden tienen sus propios EEDelete handlers
        if (!IsInherited(BaseBuildingBase) && !IsInherited(GardenPlot))
        {
            // Intentar garden tracker primero (greenhouses), luego deploy tracker
            string gardenGroup = LFPG_DeployTracker.UntrackGarden(this);
            if (gardenGroup != "")
            {
                LFPG_GroupManager mgrG = LFPG_GroupManager.Get();
                if (mgrG)
                {
                    mgrG.DecrementGardenCount(gardenGroup);
                }
            }
            else
            {
                string trackedGroup = LFPG_DeployTracker.Untrack(this);
                if (trackedGroup != "")
                {
                    LFPG_GroupManager mgr = LFPG_GroupManager.Get();
                    if (mgr)
                    {
                        mgr.DecrementDeployCount(trackedGroup);
                    }
                }
            }
        }
        #endif

        super.EEDelete(parent);
    }

    // FIX E: Conteo y restriccion de drops de muebles deployables
    // Separa CONTEO (siempre activo) de RESTRICCION (configurable)
    // Dispara con G key, drag-to-vicinity, y cualquier movimiento a suelo
    override void EEItemLocationChanged(notnull InventoryLocation oldLoc, notnull InventoryLocation newLoc)
    {
        super.EEItemLocationChanged(oldLoc, newLoc);

        #ifdef SERVER
        int oldLocType = oldLoc.GetType();
        int newLocType = newLoc.GetType();

        // FIX I-4: Spawn inicial (oldType=UNKNOWN) no es ni pickup ni drop
        if (oldLocType == InventoryLocationType.UNKNOWN)
            return;

        // === PICKUP FROM GROUND: decrementar counter ===
        // Cuando un mueble es recogido del suelo (F, proximidad, drag),
        // oldLoc es GROUND y newLoc es CARGO/HANDS/ATTACHMENT.
        if (oldLocType == InventoryLocationType.GROUND && newLocType != InventoryLocationType.GROUND)
        {
            // Leaving the ground ends any placement: a stale mark must never skip a later drop.
            m_LFPG_JustPlaced = false;
            // It also ends an over-limit drop: its removal timer must not hit a later placement.
            if (m_LFPG_UnprotectedDropMs != 0)
            {
                m_LFPG_UnprotectedDropMs = 0;
                LFPG_UnprotectedDrops.Remove(this);
                LFPG_SetUnprotectedNet(false);
                LFPG_RestoreLifetimeAfterUnprotected();
            }

            // BBB/Garden tienen sus propios handlers (y no se pueden "recoger")
            if (!IsInherited(BaseBuildingBase) && !IsInherited(GardenPlot))
            {
                // Tracker es fuente de verdad. Intentar garden primero, luego deploy.
                string pickupGardenID = LFPG_DeployTracker.UntrackGarden(this);
                if (pickupGardenID != "")
                {
                    LFPG_GroupManager mgrPG = LFPG_GroupManager.Get();
                    if (mgrPG)
                    {
                        string pickupGMsg = "Pickup garden decremented: ";
                        pickupGMsg = pickupGMsg + GetType();
                        pickupGMsg = pickupGMsg + " from group ";
                        pickupGMsg = pickupGMsg + pickupGardenID;
                        LFPG_Log.Debug(pickupGMsg);
                        mgrPG.DecrementGardenCount(pickupGardenID);
                    }
                }
                else
                {
                    string pickupGroupID = LFPG_DeployTracker.Untrack(this);
                    if (pickupGroupID != "")
                    {
                        LFPG_GroupManager mgrPickup = LFPG_GroupManager.Get();
                        if (mgrPickup)
                        {
                            string pickupMsg = "Pickup decremented: ";
                            pickupMsg = pickupMsg + GetType();
                            pickupMsg = pickupMsg + " from group ";
                            pickupMsg = pickupMsg + pickupGroupID;
                            LFPG_Log.Debug(pickupMsg);
                            mgrPickup.DecrementDeployCount(pickupGroupID);
                        }
                    }
                }
            }
            return;
        }

        // === DROP TO GROUND: logica existente ===
        if (newLocType != InventoryLocationType.GROUND)
            return;

        // Solo desde inventario/manos del jugador
        bool fromPlayer = (oldLocType == InventoryLocationType.CARGO || oldLocType == InventoryLocationType.HANDS || oldLocType == InventoryLocationType.ATTACHMENT || oldLocType == InventoryLocationType.PROXYCARGO);
        if (!fromPlayer)
            return;

        // Placement already counted this item. Ignore the following hands-to-ground move once.
        if (oldLocType == InventoryLocationType.HANDS && m_LFPG_JustPlaced)
        {
            m_LFPG_JustPlaced = false;
            return;
        }

        // Si viene del hologram, OnPlacementComplete ya lo maneja
        if (IsBeingPlaced())
            return;

        // BBB tiene su propio handler
        if (IsInherited(BaseBuildingBase))
            return;

        // Flag base nunca llega aqui (IsTakeable-gated) - exclusion defensiva
        string flagBaseDrop = "LFPG_FlagBase";
        if (IsKindOf(flagBaseDrop))
            return;

        // v3+: lookup de listas (una sola consulta al config)
        LFPG_GroupManager mgrLists = LFPG_GroupManager.Get();
        bool isUnrestrictedDrop = false;
        bool isNoBaseReqDrop = false;
        bool isListedNoDrop = false;
        if (mgrLists)
        {
            LFPG_TerritoryConfig cfgLists = mgrLists.GetConfig();
            if (cfgLists)
            {
                isUnrestrictedDrop = cfgLists.IsUnrestricted(this);
                isNoBaseReqDrop = cfgLists.IsNoBaseRequired(this);
                isListedNoDrop = cfgLists.IsNoDropInForeignTerritory(this);
            }
        }

        // Hierarchy root of the previous location. A vehicle root is not a player.
        EntityAI oldParent = oldLoc.GetParent();
        PlayerBase pb = null;
        EntityAI hierRoot = null;
        if (oldParent)
        {
            hierRoot = oldParent.GetHierarchyRoot();
            if (hierRoot)
                pb = PlayerBase.Cast(hierRoot);
            if (!pb)
                pb = PlayerBase.Cast(oldParent);
        }

        vector dropPos = newLoc.GetPos();

        // Listed items are blocked in a foreign territory before the furniture exit.
        // Applies to groupless players and does not use m_EnforceContainerDropRestrictions.
        if (isListedNoDrop && pb)
        {
            PlayerIdentity listedIdentity = pb.GetIdentity();
            if (listedIdentity)
            {
                LFPG_GroupManager mgrListed = mgrLists;
                if (!mgrListed)
                    mgrListed = LFPG_GroupManager.Get();
                if (mgrListed)
                {
                    string listedUID = listedIdentity.GetPlainId();
                    string listedGroup = mgrListed.GetPlayerGroupID(listedUID);
                    string foreignOwner = mgrListed.GetForeignOwnerAt(dropPos, listedGroup);
                    if (foreignOwner != "")
                    {
                        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(LFPG_ReturnBlockedDrop, 250, false, this, pb);
                        mgrListed.SendErrorToPlayer(listedIdentity, pb, "#STR_LFPG_ERR_DROP_RESTRICTED");
                        string listedLog = "Listed drop blocked for ";
                        listedLog = listedLog + listedUID;
                        listedLog = listedLog + " (";
                        listedLog = listedLog + GetType();
                        listedLog = listedLog + ") foreign=";
                        listedLog = listedLog + foreignOwner;
                        LFPG_Log.Info(listedLog);
                        return;
                    }
                }
            }
        }

        // Lista B is skipped only after the blacklist. A listed item still blocks.
        if (isUnrestrictedDrop)
            return;

        // Solo muebles deployables o items en lista A (no-base-required)
        if (!LFPG_IsFurniture() && !isNoBaseReqDrop)
            return;

        // --- A partir de aqui: es un mueble soltado al suelo por un jugador (o aparente) ---

        LFPG_GroupManager mgr = mgrLists;
        if (!mgr)
            mgr = LFPG_GroupManager.Get();
        if (!mgr)
            return;

        // FIX D-13: Item caido de vehiculo (coche destruido con cargo).
        if (!pb && hierRoot && (hierRoot.IsInherited(Transport) || hierRoot.IsInherited(CarScript)))
            return;

        if (!pb)
            return;

        PlayerIdentity identity = pb.GetIdentity();
        if (!identity)
            return;

        string playerUID = identity.GetPlainId();
        string groupID = mgr.GetPlayerGroupID(playerUID);

        // Determinar estado del drop respecto a territorios
        bool inOwnTerritory = false;
        bool inOtherTerritory = false;
        if (groupID != "")
        {
            inOwnTerritory = mgr.IsInBuildZone(playerUID, dropPos);
            // FIX PLACEMENT: tambien bloquear si cae en territorio ajeno, incluso si
            // se solapa con el propio (consistencia con OnPlacementComplete).
            inOtherTerritory = mgr.IsPositionInOtherTerritory(dropPos, groupID);
        }

        bool dropIsGreenhouse = LFPG_IsGreenhousePlot();

        // Own-zone drops are allowed or refused once, then counted only if allowed.
        // Wilderness stays allowed and is not counted.
        bool canCount = inOwnTerritory && !inOtherTerritory && !isNoBaseReqDrop;

        LFPG_TerritoryConfig config = mgr.GetConfig();
        bool enforceRestrictions = false;
        if (config)
        {
            enforceRestrictions = config.m_EnforceContainerDropRestrictions;
        }

        int blockReason = LFPG_BLOCK_NONE;
        if (enforceRestrictions)
        {
            if (isNoBaseReqDrop)
            {
                // Lista A: SOLO bloquear en territorio ajeno. Wilderness/sin grupo OK.
                bool nbrInOther = false;
                if (groupID != "")
                    nbrInOther = inOtherTerritory;
                else
                    nbrInOther = mgr.IsPositionInTerritory(dropPos);

                if (nbrInOther)
                    blockReason = LFPG_BLOCK_OTHER_TERRITORY;
            }
            else if (inOtherTerritory)
            {
                blockReason = LFPG_BLOCK_OTHER_TERRITORY;
            }
            else if (inOwnTerritory)
            {
                if (dropIsGreenhouse && !mgr.CanPlaceGarden(groupID))
                    blockReason = LFPG_BLOCK_GARDEN_LIMIT;
            }
        }

        // Furniture limit reached in the own zone: the drop stays, but the item is not
        // counted, the flag does not protect it and it is removed after a while.
        if (enforceRestrictions && blockReason == LFPG_BLOCK_NONE && inOwnTerritory && !inOtherTerritory && !isNoBaseReqDrop && !dropIsGreenhouse && !mgr.CanDeploy(groupID))
        {
            LFPG_LeaveUnprotected(pb);
            mgr.SendErrorToPlayer(identity, pb, "#STR_LFPG_DROP_UNPROTECTED");

            string unprotLog = "Drop over furniture limit left unprotected for ";
            unprotLog = unprotLog + playerUID;
            unprotLog = unprotLog + " (";
            unprotLog = unprotLog + GetType();
            unprotLog = unprotLog + ")";
            LFPG_Log.Info(unprotLog);
            return;
        }

        if (blockReason != LFPG_BLOCK_NONE)
        {
            GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(LFPG_ReturnBlockedDrop, 250, false, this, pb);
            string errKey = LFPG_GetBlockReasonMsg(blockReason);
            if (errKey == "")
                errKey = "#STR_LFPG_ERR_DROP_RESTRICTED";
            mgr.SendErrorToPlayer(identity, pb, errKey);
            mgr.RecordBuildBlocked(playerUID, groupID, "drop", blockReason);

            string dropLog = "Drop blocked for ";
            dropLog = dropLog + playerUID;
            dropLog = dropLog + " (";
            dropLog = dropLog + GetType();
            dropLog = dropLog + ") reason=";
            dropLog = dropLog + blockReason.ToString();
            LFPG_Log.Info(dropLog);
            return;
        }

        if (canCount)
        {
            if (dropIsGreenhouse && mgr.CanPlaceGarden(groupID))
            {
                // FIX C-3: Idempotencia
                if (!LFPG_DeployTracker.IsGardenTracked(this))
                {
                    string dropGHMsg = "Drop greenhouse counted as plot: ";
                    dropGHMsg = dropGHMsg + GetType();
                    dropGHMsg = dropGHMsg + " for group ";
                    dropGHMsg = dropGHMsg + groupID;
                    LFPG_Log.Debug(dropGHMsg);
                    mgr.IncrementGardenCount(groupID);
                    LFPG_DeployTracker.TrackGarden(this, groupID);
                }
            }
            else if (!dropIsGreenhouse && mgr.CanDeploy(groupID))
            {
                // FIX C-3: Idempotencia
                if (!LFPG_DeployTracker.IsTracked(this))
                {
                    string dropCountMsg = "Drop counted: ";
                    dropCountMsg = dropCountMsg + GetType();
                    dropCountMsg = dropCountMsg + " for group ";
                    dropCountMsg = dropCountMsg + groupID;
                    LFPG_Log.Debug(dropCountMsg);
                    mgr.IncrementDeployCount(groupID);
                    LFPG_DeployTracker.Track(this, groupID);
                }
            }
        }
        #endif
    }

    // Short lifetime (kept through a restart) plus a timer, because the economy does
    // not remove an item while a player stays near it. A lifetime max below the
    // refresh threshold keeps the flag refresh from restoring it.
    // The due time is also written to LFPG_UnprotectedDrops, so a restart resumes it.
    protected void LFPG_LeaveUnprotected(PlayerBase player)
    {
        LFPG_StartUnprotected(LFPG_UNPROTECTED_DROP_SECONDS);
        LFPG_UnprotectedDrops.Add(this, LFPG_UNPROTECTED_DROP_SECONDS);
    }

    protected void LFPG_StartUnprotected(int seconds)
    {
        float lifetime = seconds;
        // Keep the max it had: while unprotected the max stays far below the
        // refresh threshold, and a pick-up has to give the normal one back.
        if (m_LFPG_UnprotectedDropMs == 0)
        {
            float maxBefore = GetLifetimeMax();
            if (maxBefore > lifetime)
                m_LFPG_LifeMaxBefore = maxBefore;
        }
        SetLifetimeMax(lifetime);
        SetLifetime(lifetime);

        int stamp = GetGame().GetTime();
        if (stamp == 0)
            stamp = 1;
        m_LFPG_UnprotectedDropMs = stamp;
        LFPG_SetUnprotectedNet(true);
        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(LFPG_RemoveUnprotectedDrop, seconds * 1000, false, this, stamp);
    }

    // The item is not an over-limit drop any more: it gets back the lifetime max
    // LFPG_StartUnprotected took away, so the flag refresh can keep it alive if it
    // is counted inside the base again (RefreshBaseAroundFlag skips any item whose
    // max is below m_MinRefreshLifetime).
    protected void LFPG_RestoreLifetimeAfterUnprotected()
    {
        float maxBefore = m_LFPG_LifeMaxBefore;
        m_LFPG_LifeMaxBefore = 0.0;
        // After a restart the max on record may already be the lowered one, so the
        // item type's own lifetime wins when it is longer.
        CEItemProfile profile = GetEconomyProfile();
        if (profile && profile.GetLifetime() > maxBefore)
            maxBefore = profile.GetLifetime();
        if (maxBefore <= 0.0)
            return;
        SetLifetimeMax(maxBefore);
        SetLifetime(maxBefore);
    }

    protected void LFPG_SetUnprotectedNet(bool state)
    {
        if (m_LFPG_UnprotectedNet == state)
            return;
        m_LFPG_UnprotectedNet = state;
        SetSynchDirty();
    }

    // Reject a swap that would leave a listed item on the ground in a foreign territory.
    override bool CanSwapEntities(EntityAI otherItem, InventoryLocation otherDestination, InventoryLocation destination)
    {
        if (!super.CanSwapEntities(otherItem, otherDestination, destination))
            return false;

        if (!GetGame().IsDedicatedServer())
            return true;

        if (!destination)
            return true;
        if (destination.GetType() != InventoryLocationType.GROUND)
            return true;

        LFPG_GroupManager mgrSwap = LFPG_GroupManager.Get();
        if (!mgrSwap)
            return true;
        LFPG_TerritoryConfig cfgSwap = mgrSwap.GetConfig();
        if (!cfgSwap)
            return true;
        if (!cfgSwap.IsNoDropInForeignTerritory(this))
            return true;

        Man swapRoot = GetHierarchyRootPlayer();
        PlayerBase swapPlayer = PlayerBase.Cast(swapRoot);
        if (!swapPlayer)
            return true;

        if (LFPG_IsListedDropBlocked(this, swapPlayer, destination.GetPos()))
            return false;
        return true;
    }
};

// Deferred server return. CallLater cannot target a modded-class method.
// Hands when empty, otherwise any inventory location. Never deletes the item.
void LFPG_ReturnBlockedDrop(EntityAI item, PlayerBase player)
{
    if (!item)
        return;
    if (!player)
        return;
    if (!player.IsAlive())
        return;

    GameInventory itemInv = item.GetInventory();
    if (!itemInv)
        return;

    InventoryLocation currentLoc = new InventoryLocation;
    bool hasLoc = itemInv.GetCurrentInventoryLocation(currentLoc);
    if (!hasLoc)
        return;
    if (currentLoc.GetType() != InventoryLocationType.GROUND)
        return;

    EntityAI handsItem = player.GetEntityInHands();
    if (!handsItem)
        player.ServerTakeEntityToHands(item);
    else
        player.ServerTakeEntityToInventory(FindInventoryLocationType.ANY, item);

    // The move is queued. Log only if it is still on the ground a second later.
    GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(LFPG_LogDropReturnIfStillGround, 1000, false, item);
}

// Removes an over-limit drop if it is still where that drop left it. A pick-up and a
// later drop change the stamp, and an item counted since then is the base's again.
void LFPG_RemoveUnprotectedDrop(ItemBase item, int stamp)
{
    if (!item)
        return;
    if (item.m_LFPG_UnprotectedDropMs != stamp)
        return;
    if (LFPG_DeployTracker.IsTracked(item))
        return;

    GameInventory dropInv = item.GetInventory();
    if (!dropInv)
        return;
    InventoryLocation dropLoc = new InventoryLocation;
    if (!dropInv.GetCurrentInventoryLocation(dropLoc))
        return;
    if (dropLoc.GetType() != InventoryLocationType.GROUND)
        return;

    string removeMsg = "Unprotected drop removed: ";
    removeMsg = removeMsg + item.GetType();
    LFPG_Log.Info(removeMsg);
    LFPG_UnprotectedDrops.Remove(item);
    GetGame().ObjectDelete(item);
}

void LFPG_LogDropReturnIfStillGround(EntityAI item)
{
    if (!item)
        return;

    GameInventory laterInv = item.GetInventory();
    if (!laterInv)
        return;

    InventoryLocation laterLoc = new InventoryLocation;
    bool laterHasLoc = laterInv.GetCurrentInventoryLocation(laterLoc);
    if (!laterHasLoc)
        return;
    if (laterLoc.GetType() != InventoryLocationType.GROUND)
        return;

    string leftMsg = "Could not return dropped item ";
    leftMsg = leftMsg + item.GetType();
    leftMsg = leftMsg + "; left on the ground.";
    LFPG_Log.Error(leftMsg);
}
