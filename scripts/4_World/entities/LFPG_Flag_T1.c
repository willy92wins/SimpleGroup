// ============================================================================
// LFPG_Flag_T1.c - 4_World/entities
// Tier 1: Palo + trapo, estructura basica
// Attachment slots: 1 WoodenLog + 3 WoodenPlank + 10 Nail (para upgrade a T2)
// Todo lo demas se hereda de LFPG_FlagBase. Las acciones de mejora se registran
// en el jugador (LFPG_ModdedPlayerBase.c) y miran la herramienta en manos.
// ============================================================================

class LFPG_Flag_T1 extends LFPG_FlagBase
{
    override int GetTier()
    {
        return 1;
    }
};
