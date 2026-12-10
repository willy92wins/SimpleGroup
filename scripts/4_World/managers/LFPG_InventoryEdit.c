// ============================================================================
// LFPG_InventoryEdit.c - 4_World/managers
// Inventory edits of the admin channel (SPEC-V2 §1.2, §1.3, §1.5).
//
// Items are addressed inside ONE player's inventory, never by a global
// lookup: by network id (net, same session only) or by path from the player,
// the same path the snapshot writes ({"hands":true} first, then
// {"slot":"<name>"} and {"cargo":[row,col]} steps).
// ============================================================================

// Deeper than the snapshot (6) on purpose: an item the snapshot shows is
// always reachable; this only stops a malformed hierarchy.
const int LFPG_EDIT_MAX_DEPTH = 16;

class LFPG_InventoryEdit
{
    // ------------------------------------------------------------------
    // Argument checks (no game state)
    // ------------------------------------------------------------------

    static bool HasNet(array<int> net)
    {
        return net && net.Count() > 0;
    }

    static bool IsValidNet(array<int> net)
    {
        return net && net.Count() == 2;
    }

    static bool HasPath(array<ref LFPG_PathStep> path)
    {
        return path && path.Count() > 0;
    }

    // Each step is exactly one of hands / slot / cargo; hands only first.
    static bool IsValidPath(array<ref LFPG_PathStep> path, bool allowHands)
    {
        if (!HasPath(path))
            return false;
        int count = path.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_PathStep step = path[i];
            if (!step)
                return false;
            int kinds = 0;
            if (step.hands)
                kinds = kinds + 1;
            if (step.slot != "")
                kinds = kinds + 1;
            if (step.cargo && step.cargo.Count() > 0)
                kinds = kinds + 1;
            if (kinds != 1)
                return false;
            if (step.hands && (i != 0 || !allowHands))
                return false;
            if (step.cargo && step.cargo.Count() > 0)
            {
                if (step.cargo.Count() != 2)
                    return false;
                if (step.cargo[0] < 0 || step.cargo[1] < 0)
                    return false;
            }
        }
        return true;
    }

    // Class names only: letters, digits and underscore. A space would walk
    // into config subclasses ("CfgVehicles X Y").
    static bool IsValidClassName(string type)
    {
        int len = type.Length();
        if (len < 1 || len > 128)
            return false;
        string allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
        int i;
        for (i = 0; i < len; i = i + 1)
        {
            if (allowed.IndexOf(type.Get(i)) < 0)
                return false;
        }
        return true;
    }

    // §1.3: the class exists and is an inventory item. CfgWeapons counts too
    // (weapons live there, not in CfgVehicles). scope 0 is an abstract base.
    static bool IsInventoryClass(string type)
    {
        if (!IsValidClassName(type))
            return false;
        string root = "";
        if (GetGame().ConfigIsExisting("CfgVehicles " + type))
            root = "CfgVehicles";
        else if (GetGame().ConfigIsExisting("CfgWeapons " + type))
            root = "CfgWeapons";
        else if (GetGame().ConfigIsExisting("CfgMagazines " + type))
            root = "CfgMagazines";
        else
            return false;
        if (GetGame().ConfigGetInt(root + " " + type + " scope") < 1)
            return false;
        if (root == "CfgVehicles")
            return GetGame().IsKindOf(type, "Inventory_Base");
        return true;
    }

    // ------------------------------------------------------------------
    // Lookup inside the player's inventory
    // ------------------------------------------------------------------

    static EntityAI FindByNet(PlayerBase player, array<int> net)
    {
        if (!player || !IsValidNet(net))
            return null;
        EntityAI found = FindByNetIn(player.GetHumanInventory().GetEntityInHands(), net[0], net[1], 1);
        if (found)
            return found;
        GameInventory inv = player.GetInventory();
        int attCount = inv.AttachmentCount();
        int a;
        for (a = 0; a < attCount; a = a + 1)
        {
            found = FindByNetIn(inv.GetAttachmentFromIndex(a), net[0], net[1], 1);
            if (found)
                return found;
        }
        return null;
    }

    protected static EntityAI FindByNetIn(EntityAI item, int low, int high, int depth)
    {
        if (!item || item.IsSetForDeletion())
            return null;
        int itemLow;
        int itemHigh;
        item.GetNetworkID(itemLow, itemHigh);
        if (itemLow == low && itemHigh == high)
            return item;
        if (depth >= LFPG_EDIT_MAX_DEPTH)
            return null;
        EntityAI found = null;
        GameInventory inv = item.GetInventory();
        CargoBase cargo = inv.GetCargo();
        if (cargo)
        {
            int cargoCount = cargo.GetItemCount();
            int c;
            for (c = 0; c < cargoCount; c = c + 1)
            {
                found = FindByNetIn(cargo.GetItem(c), low, high, depth + 1);
                if (found)
                    return found;
            }
        }
        int attCount = inv.AttachmentCount();
        int a;
        for (a = 0; a < attCount; a = a + 1)
        {
            found = FindByNetIn(inv.GetAttachmentFromIndex(a), low, high, depth + 1);
            if (found)
                return found;
        }
        return null;
    }

    // Path as written by the snapshot. null when any step does not exist.
    static EntityAI ResolvePath(PlayerBase player, array<ref LFPG_PathStep> path)
    {
        if (!player || !IsValidPath(path, true))
            return null;
        EntityAI current = player;
        int count = path.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_PathStep step = path[i];
            if (step.hands)
                current = player.GetHumanInventory().GetEntityInHands();
            else if (step.slot != "")
                current = FindAttachmentBySlot(current, step.slot);
            else
                current = FindInCargo(current, step.cargo[0], step.cargo[1]);
            if (!current || current.IsSetForDeletion())
                return null;
        }
        if (current == player)
            return null;
        return current;
    }

    // Same slot naming as the snapshot (LFPG_InventorySnapshot.SlotNameOf).
    protected static EntityAI FindAttachmentBySlot(EntityAI parent, string slotName)
    {
        GameInventory inv = parent.GetInventory();
        int attCount = inv.AttachmentCount();
        int a;
        for (a = 0; a < attCount; a = a + 1)
        {
            EntityAI att = inv.GetAttachmentFromIndex(a);
            if (!att)
                continue;
            if (LFPG_InventorySnapshot.SlotNameOf(parent, att) == slotName)
                return att;
        }
        return null;
    }

    protected static EntityAI FindInCargo(EntityAI parent, int row, int col)
    {
        CargoBase cargo = parent.GetInventory().GetCargo();
        if (!cargo)
            return null;
        int cargoCount = cargo.GetItemCount();
        int c;
        for (c = 0; c < cargoCount; c = c + 1)
        {
            // The bool GetItemRowCol returns is undocumented (cargo.c:42-46)
            // and was false for valid items in DayZDiag 1.30; the snapshot
            // ignores it too, so the row/col compared here are the same.
            int itemRow = -1;
            int itemCol = -1;
            cargo.GetItemRowCol(c, itemRow, itemCol);
            if (itemRow == row && itemCol == col)
                return cargo.GetItem(c);
        }
        return null;
    }

    // ------------------------------------------------------------------
    // Edits. Arguments are already checked by the queue.
    // ------------------------------------------------------------------

    // §1.2. On ok, removed is the deleted item (the snapshot skips it).
    static string ApplyRemove(PlayerBase player, LFPG_AdminArgs args, out string detail, out EntityAI removed)
    {
        removed = null;
        EntityAI item = null;
        if (HasNet(args.net))
            item = FindByNet(player, args.net);
        else
            item = ResolvePath(player, args.path);
        if (!item)
        {
            detail = "item is not in the player's inventory";
            return "not_found";
        }
        // Exact class on purpose (§1.2): the panel sends what the snapshot showed.
        string itemType = item.GetType();
        if (itemType != args.type)
        {
            detail = "item is " + itemType + ", order says " + args.type;
            return "type_mismatch";
        }
        // Synced delete of an item held by a living player, with its contents.
        item.DeleteSafe();
        removed = item;
        detail = "removed " + args.type;
        return "ok";
    }

    // §1.3. One item, into the player's inventory or into a container of it.
    static string ApplyAdd(PlayerBase player, LFPG_AdminArgs args, out string detail)
    {
        if (!IsInventoryClass(args.type))
        {
            detail = "unknown or non-inventory class " + args.type;
            return "bad_class";
        }
        EntityAI parent = null;
        if (HasNet(args.parent_net))
        {
            parent = FindByNet(player, args.parent_net);
            if (!parent)
            {
                detail = "container is not in the player's inventory";
                return "not_found";
            }
        }
        else if (HasPath(args.parent_path))
        {
            parent = ResolvePath(player, args.parent_path);
            if (!parent)
            {
                detail = "container is not in the player's inventory";
                return "not_found";
            }
        }

        EntityAI created = null;
        if (parent)
            created = parent.GetInventory().CreateInInventory(args.type);
        else
            created = player.GetInventory().CreateInInventory(args.type);
        if (!created)
        {
            detail = "no room for " + args.type;
            return "no_space";
        }
        if (!InventoryItem.Cast(created))
        {
            created.DeleteSafe();
            detail = args.type + " is not an inventory item";
            return "bad_class";
        }

        if (args.quantity > 0)
        {
            Magazine mag = Magazine.Cast(created);
            ItemBase ib = ItemBase.Cast(created);
            if (mag)
            {
                if (args.quantity > mag.GetAmmoMax())
                {
                    created.DeleteSafe();
                    detail = "quantity over the capacity " + mag.GetAmmoMax().ToString();
                    return "bad_request";
                }
                mag.ServerSetAmmoCount(args.quantity);
            }
            else if (ib && ib.HasQuantity())
            {
                if (args.quantity > ib.GetQuantityMax())
                {
                    created.DeleteSafe();
                    detail = "quantity over the maximum " + ib.GetQuantityMax().ToString();
                    return "bad_request";
                }
                ib.SetQuantity(args.quantity);
            }
            else
            {
                created.DeleteSafe();
                detail = args.type + " has no quantity";
                return "bad_request";
            }
        }
        detail = "added " + args.type;
        return "ok";
    }
};
