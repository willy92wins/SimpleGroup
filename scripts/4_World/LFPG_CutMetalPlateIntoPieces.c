// ============================================================================
// LFPG_CutMetalPlateIntoPieces - a hacksaw cuts one sheet of a MetalPlate stack
// into six LFPG_MetalPlatePieces (the sheet cut in half and each half in thirds).
// Ingredient layout and hacksaw animation follow vanilla SawOffMosin /
// CraftWoodenPlank. Registered in LFPG_ModdedRecipes.c.
// ============================================================================
class LFPG_CutMetalPlateIntoPieces extends RecipeBase
{
    override void Init()
    {
        m_Name = "#STR_LFPG_CRAFT_METALPLATE_PIECES";
        m_IsInstaRecipe = false;
        m_AnimationLength = 2;

        // conditions
        m_MinDamageIngredient[0] = -1;
        m_MaxDamageIngredient[0] = 3;
        m_MinQuantityIngredient[0] = 1;
        m_MaxQuantityIngredient[0] = -1;

        m_MinDamageIngredient[1] = -1;
        m_MaxDamageIngredient[1] = 3;
        m_MinQuantityIngredient[1] = -1;
        m_MaxQuantityIngredient[1] = -1;

        // ingredient 1: one sheet of the stack is used up
        InsertIngredient(0, "MetalPlate");
        m_IngredientAddHealth[0] = 0;
        m_IngredientSetHealth[0] = -1;
        m_IngredientAddQuantity[0] = -1;
        m_IngredientDestroy[0] = false;

        // ingredient 2: the saw wears like on SawOffMosin
        InsertIngredient(1, "Hacksaw", DayZPlayerConstants.CMD_ACTIONFB_SPLITTING_FIREWOOD, true);
        m_IngredientAddHealth[1] = -10;
        m_IngredientSetHealth[1] = -1;
        m_IngredientAddQuantity[1] = 0;
        m_IngredientDestroy[1] = false;

        // result 1: six pieces with the health of the sheet
        AddResult("LFPG_MetalPlatePieces");
        m_ResultSetFullQuantity[0] = false;
        m_ResultSetQuantity[0] = 6;
        m_ResultSetHealth[0] = -1;
        m_ResultInheritsHealth[0] = 0;
        m_ResultInheritsColor[0] = -1;
        m_ResultToInventory[0] = -1;
        m_ResultReplacesIngredient[0] = -1;
    }

    override bool CanDo(ItemBase ingredients[], PlayerBase player)
    {
        return true;
    }
}
