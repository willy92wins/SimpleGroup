// ============================================================================
// LFPG_ModdedActionTargetsCursor.c - 5_Mission
// Persistence icon on what a group flag protects.
//
// Vanilla shows "item_flag_icon" next to the target name inside the range of a
// vanilla territory flag. A vehicle that holds a protected slot of a raised
// group flag shows it as well, also while the cursor is on one of its parts.
// So does what stands in the own base, except an item over the furniture limit.
// ============================================================================

modded class ActionTargetsCursor
{
    override protected void CheckRefresherFlagVisibilityEx(ActionTarget target)
    {
        super.CheckRefresherFlagVisibilityEx(target);

        if (!target)
            return;
        EntityAI entity = EntityAI.Cast(target.GetObject());
        if (!entity)
            entity = EntityAI.Cast(target.GetParent());
        if (!entity)
            return;

        Widget flagIcon = m_Root.FindAnyWidget("item_flag_icon");
        if (!flagIcon)
            return;

        Transport vehicle = Transport.Cast(entity.GetHierarchyRoot());
        if (vehicle)
        {
            if (LFPG_VehicleState.IsProtected(vehicle) && !vehicle.IsRuined())
                flagIcon.Show(true);
            return;
        }

        ItemBase item = ItemBase.Cast(entity);
        if (item && item.LFPG_IsUnprotected())
        {
            flagIcon.Show(false);
            return;
        }

        if (LFPG_ClientGroupCache.ShowsBaseFlagIcon(entity))
            flagIcon.Show(true);
    }
};
