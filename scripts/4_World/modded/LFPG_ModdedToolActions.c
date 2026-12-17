// ============================================================================
// LFPG_ModdedToolActions.c - 4_World/modded
// Flag upgrades are offered by the tool in hands, not by the flag. They use
// ContinuousDefaultActionInput (left click), like vanilla ActionBuildPart
// (actionbuildpart.c; ActionContinuousBase.GetInputType at
// actioncontinuousbase.c:179-182), and vanilla registers ActionBuildPart in the
// tools' SetActions (sledgehammer.c:10, pickaxe.c:18).
// ============================================================================

modded class SledgeHammer
{
    override void SetActions()
    {
        super.SetActions();
        AddAction(LFPG_ActionUpgradeT2);
        AddAction(LFPG_ActionUpgradeT3);
    }
};

modded class Pickaxe
{
    override void SetActions()
    {
        super.SetActions();
        AddAction(LFPG_ActionUpgradeT2);
        AddAction(LFPG_ActionUpgradeT3);
    }
};
