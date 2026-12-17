// ============================================================================
// LFPG_ModdedItemActionsWidget.c - 5_Mission
// Flag icon while placing an item in the own base.
//
// Vanilla shows "ia_item_flag_icon" while the hologram stands in the range of a
// vanilla territory flag. In the own base the icon follows the group flag: on
// when the placement will be protected, off when it would be over the limit.
// ============================================================================

modded class ItemActionsWidget
{
    override protected void CheckRefresherFlagVisibility()
    {
        super.CheckRefresherFlagVisibility();

        if (!m_Player)
            return;
        Hologram hologram = m_Player.GetHologramLocal();
        if (!hologram)
            return;
        EntityAI projected = hologram.GetProjectionEntity();
        if (!projected)
            return;
        if (!LFPG_ClientGroupCache.HasGroup())
            return;
        if (!LFPG_ClientGroupCache.IsInPlacementZone(projected.GetPosition(), projected))
            return;

        Widget flagIcon = m_Root.FindAnyWidget("ia_item_flag_icon");
        if (flagIcon)
            flagIcon.Show(LFPG_ClientGroupCache.ShowsPlacementFlagIcon(projected));
    }
};
