// ============================================================================
// LFPG_Flag_T3.c - 4_World/entities
// Tier 3: Fortaleza — tier maximo, sin sistema de energia.
//
// Un T2 mejora a esta clase salvo que el config del servidor tenga
// m_BatteryFlag = 1; entonces mejora a LFPG_Flag_T3_Electric, que hereda de
// esta y le anade bateria, LFPowerGrid y su modelo con caja y cables.
//
// PERSISTENCIA: los dos enteros de identidad de dispositivo (v2+) se escriben y
// leen aqui para las dos clases, asi el formato del T3 no cambia.
// ============================================================================

class LFPG_Flag_T3 extends LFPG_FlagBase
{
    // ========================================================================
    // DEVICE IDENTITY (declarados siempre para persistencia estable; solo
    // LFPG_Flag_T3_Electric los usa, con LFPowerGrid cargado)
    // ========================================================================
    // FIX M-3: protected (antes eran publicos)
    protected int m_DeviceIdLow;
    protected int m_DeviceIdHigh;
    protected string m_DeviceId;

    // ========================================================================
    // CONSTRUCTOR
    // ========================================================================
    void LFPG_Flag_T3()
    {
        m_DeviceIdLow = 0;
        m_DeviceIdHigh = 0;
        m_DeviceId = "";
    }

    // ========================================================================
    // TIER
    // ========================================================================
    override int GetTier()
    {
        return 3;
    }

    // ========================================================================
    // VANILLA FLAG — slot Material_FPole_Flag, drawn by the DZ_Flag proxy on flag_mast
    // ========================================================================
    // As on the vanilla TerritoryFlag, the flag can be put on or taken off only while the flag
    // is fully lowered. UpdateAnimationPhase runs on the server after every raise-progress write
    // (storage load and upgrade swap included) and on the client from OnVariablesSynchronized,
    // so both sides lock the slot from the same progress.
    override protected void UpdateAnimationPhase(float raiseProgress)
    {
        super.UpdateAnimationPhase(raiseProgress);

        string slotName = "Material_FPole_Flag";
        int slotId = InventorySlots.GetSlotIdFromString(slotName);
        GetInventory().SetSlotLock(slotId, raiseProgress > 0.0);
    }

    // ========================================================================
    // PERSISTENCE
    // ========================================================================
    override void OnStoreSave(ParamsWriteContext ctx)
    {
        super.OnStoreSave(ctx);

        // v2: device identity para LFPowerGrid (siempre escrito para formato estable)
        ctx.Write(m_DeviceIdLow);
        ctx.Write(m_DeviceIdHigh);
    }

    override bool OnStoreLoad(ParamsReadContext ctx, int version)
    {
        if (!super.OnStoreLoad(ctx, version))
            return false;

        // v2+: leer device identity (SIMETRICO con OnStoreSave que siempre escribe)
        // Si storage version indica v2+, AMBOS ints deben existir o el stream esta corrupto.
        // Previamente se toleraba lectura parcial -> CORRUPCION del stream para la siguiente entity.
        if (m_LoadedStorageVersion >= 2)
        {
            int devLow = 0;
            if (!ctx.Read(devLow))
            {
                LFPG_Log.Error("T3 storage load: failed to read m_DeviceIdLow");
                return false;
            }
            int devHigh = 0;
            if (!ctx.Read(devHigh))
            {
                LFPG_Log.Error("T3 storage load: failed to read m_DeviceIdHigh");
                return false;
            }
            m_DeviceIdLow = devLow;
            m_DeviceIdHigh = devHigh;
        }

        return true;
    }
};
