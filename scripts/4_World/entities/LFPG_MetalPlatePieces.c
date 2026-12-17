// ============================================================================
// LFPG_MetalPlatePieces - pile of pieces cut from a MetalPlate.
// Quantity is the number of pieces. The model carries one simpleHiddenSelection
// per piece (piece_01 at the bottom of the pile, piece_08 at the top), and the
// first <quantity> of them are shown. Integrated from MetalPlatePieces, class
// renamed to avoid clashing with the standalone mod.
// ============================================================================
class LFPG_MetalPlatePieces extends ItemBase
{
    protected int m_PieceSelectionCount = -1;

    override void EEInit()
    {
        super.EEInit();
        UpdatePiecesVisibility();
    }

    override void OnQuantityChanged(float delta)
    {
        super.OnQuantityChanged(delta);
        UpdatePiecesVisibility();
    }

    override void OnVariablesSynchronized()
    {
        super.OnVariablesSynchronized();
        UpdatePiecesVisibility();
    }

    override void AfterStoreLoad()
    {
        super.AfterStoreLoad();
        UpdatePiecesVisibility();
    }

    //! Simple hidden selection i (config order, 0-based) is visible while i < quantity.
    //! SetSimpleHiddenSelectionState indexes simpleHiddenSelections, not hiddenSelections (entityai.c:2877).
    protected void UpdatePiecesVisibility()
    {
        if (m_PieceSelectionCount < 0)
        {
            m_PieceSelectionCount = 0;
            if (ConfigIsExisting("simpleHiddenSelections"))
            {
                TStringArray selectionNames = new TStringArray;
                ConfigGetTextArray("simpleHiddenSelections", selectionNames);
                m_PieceSelectionCount = selectionNames.Count();
            }
        }

        int shown = (int)Math.Round(GetQuantity());
        for (int i = 0; i < m_PieceSelectionCount; i++)
        {
            SetSimpleHiddenSelectionState(i, i < shown);
        }
    }
}
