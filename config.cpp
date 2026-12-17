// ============================================================================
// SimpleGroup — config.cpp
// Sistema de Grupos / Territorio / Restriccion de Construccion
// Herencia: ItemBase (NO Flag_Base) — TechRef FINAL v2
//
// MODELOS:
//   T1 → SimpleGroup\data\T1\T1_Flagpole.p3d
//   T2 → SimpleGroup\data\T2\T2_Flagpole.p3d
//   T3 → SimpleGroup\data\T3\T3_Flagpole.p3d
//   T3 electrico → SimpleGroup\data\T3\T3_Electric_Flagpole.p3d (con slot bateria)
// ============================================================================

// ============================================================================
// CfgSlots — Slots custom para upgrades (patron LFPowerGrid)
// ============================================================================
class CfgSlots
{
    // T1 -> T2 upgrade slots
    class Slot_LFPG_FlagLog
    {
        name = "LFPG_FlagLog";
        displayName = "$STR_CfgVehicles_WoodenLog0";
        ghostIcon = "set:dayz_inventory image:woodenlog";
        stackMax = 1;
    };
    class Slot_LFPG_FlagPlanks
    {
        name = "LFPG_FlagPlanks";
        displayName = "$STR_CfgVehicles_WoodenPlank0";
        ghostIcon = "set:dayz_inventory image:planks";
        stackMax = 3;
    };
    class Slot_LFPG_FlagNailsT2
    {
        name = "LFPG_FlagNailsT2";
        displayName = "$STR_CfgVehicles_Nail0";
        ghostIcon = "set:dayz_inventory image:nails";
        stackMax = 10;
    };
    // T2 -> T3 upgrade slots
    class Slot_LFPG_FlagLogsT3
    {
        name = "LFPG_FlagLogsT3";
        displayName = "$STR_CfgVehicles_WoodenLog0";
        ghostIcon = "set:dayz_inventory image:woodenlog";
        stackMax = 3;
    };
    class Slot_LFPG_FlagRope
    {
        name = "LFPG_FlagRope";
        displayName = "$STR_CfgVehicles_Rope0";
        ghostIcon = "set:dayz_inventory image:rope";
        stackMax = 1;
    };
    class Slot_LFPG_FlagNails
    {
        name = "LFPG_FlagNails";
        displayName = "$STR_CfgVehicles_Nail0";
        ghostIcon = "set:dayz_inventory image:nails";
        stackMax = 60;
    };
    class Slot_LFPG_FlagStones
    {
        name = "LFPG_FlagStones";
        displayName = "$STR_CfgVehicles_Stone0";
        ghostIcon = "set:dayz_inventory image:stones";
        stackMax = 10;
    };
    class Slot_LFPG_FlagPlatePieces
    {
        name = "LFPG_FlagPlatePieces";
        displayName = "$STR_LFPG_METALPLATEPIECES";
        ghostIcon = "set:dayz_inventory image:cat_common_cargo";
        stackMax = 4;
    };
    // Electric T3 power slot (drawn by ProxyLFPG_FlagBattery, CfgNonAIVehicles below)
    class Slot_LFPG_FlagBattery
    {
        name = "LFPG_FlagBattery";
        displayName = "$STR_CfgVehicles_CarBattery0";
        ghostIcon = "carbattery";
        stackMax = 1;
    };
};

class CfgPatches
{
    class SimpleGroup
    {
        units[] =
        {
            "LFPG_FlagKit_T1",
            "LFPG_Flag_T1_Placing",
            "LFPG_Flag_T1",
            "LFPG_Flag_T2",
            "LFPG_Flag_T3",
            "LFPG_Flag_T3_Electric",
            "LFPG_MetalPlatePieces"
        };
        weapons[] = {};
        requiredVersion = 0.1;
        requiredAddons[] =
        {
            "DZ_Data",
            "DZ_Scripts",
            "DZ_Gear_Camping",
            "DZ_Gear_Consumables",
            "DZ_Gear_Crafting",
            "DZ_Gear_Tools",
            "DZ_Vehicles_Parts",
            "DF_Scripts"
        };
    };
};

// ============================================================================
// CfgVehicles
// ============================================================================

class CfgVehicles
{
    class Inventory_Base;

    // ========================================================================
    // LFPG_FlagKit_T1 — Kit crafteable y deployable
    // ========================================================================
    class LFPG_FlagKit_T1: Inventory_Base
    {
        scope = 2;
        displayName = "$STR_LFPG_FLAGKIT_T1";
        descriptionShort = "$STR_LFPG_FLAGKIT_T1_DESC";
        model = "\SimpleGroup\data\T1\T1_FlagKit.p3d";
        projectionTypename = "LFPG_Flag_T1_Placing";
        rotationFlags = 17;
        weight = 800;
        itemSize[] = { 1, 5 };
        itemBehaviour = 1;
        canBeSplit = 0;
        varQuantityInit = 0;
        varQuantityMin = 0;
        varQuantityMax = 0;
        hiddenSelections[] = {"T1_Rag"};
        hiddenSelectionsTextures[] = {"DZ\gear\consumables\data\rag_co.paa"};
        hiddenSelectionsMaterials[] = {"DZ\gear\consumables\data\rags_bandages.rvmat"};
        hologramMaterial = "hologram";
        hologramMaterialPath = "dz\data";

        class AnimationSources
        {
            class flag_mast
            {
                source = "user";
                animPeriod = 0.5;
                initPhase = 0;
            };
        };
    };

    // ========================================================================
    // LFPG_Flag_T1_Placing — Entidad SOLO para hologram preview
    // ========================================================================
    class LFPG_Flag_T1_Placing: Inventory_Base
    {
        scope = 1;
        autocenter = 0;
        // Own copy of the T1 model: a .p3d shared with LFPG_Flag_T1 (physLayer item_large) gets two physics layers.
        model = "\SimpleGroup\data\T1\T1_Flagpole_Placing.p3d";
        storageCategory = 10;
        alignHologramToTerain = 0;
        hiddenSelections[] = {"T1_Rag"};
        hiddenSelectionsTextures[] = {"DZ\gear\consumables\data\rag_co.paa"};
        hiddenSelectionsMaterials[] = {"DZ\gear\consumables\data\rags_bandages.rvmat"};
    };

    // ========================================================================
    // LFPG_MetalPlatePieces — trozos de chapa (MetalPlate cortada con sierra)
    // ========================================================================
    class LFPG_MetalPlatePieces: Inventory_Base
    {
        scope = 2;
        displayName = "$STR_LFPG_METALPLATEPIECES";
        descriptionShort = "$STR_LFPG_METALPLATEPIECES_DESC";
        model = "\\SimpleGroup\\data\\MetalPlatePieces\\metal_plate_pieces.p3d";
        rotationFlags = 34;
        weight = 150;
        itemSize[] = {5,3};
        canBeSplit = 1;
        varQuantityInit = 6;
        varQuantityMin = 0;
        varQuantityMax = 8;
        varQuantityDestroyOnMin = 1;
        varStackMax = 8;
        inventorySlot[] = {"LFPG_FlagPlatePieces"};
        simpleHiddenSelections[] = {"piece_01", "piece_02", "piece_03", "piece_04", "piece_05", "piece_06", "piece_07", "piece_08"};
        class DamageSystem
        {
            class GlobalHealth
            {
                class Health
                {
                    hitpoints = 100;
                    healthLevels[] =
                    {
                        {1, {"dz\\gear\\consumables\\data\\metalsheets.rvmat"}},
                        {0.69999999, {"dz\\gear\\consumables\\data\\metalsheets.rvmat"}},
                        {0.5, {"dz\\gear\\consumables\\data\\metalsheets_damage.rvmat"}},
                        {0.30000001, {"dz\\gear\\consumables\\data\\metalsheets_damage.rvmat"}},
                        {0, {"dz\\gear\\consumables\\data\\metalsheets_destruct.rvmat"}}
                    };
                };
            };
        };
        soundImpactType = "metal";
    };

    // ========================================================================
    // LFPG_FlagBase — Base abstracta de banderas
    // ========================================================================
    class LFPG_FlagBase: Inventory_Base
    {
        scope = 0;
        autocenter = 0;
        displayName = "LFPG Flag Base";
        descriptionShort = "Base class - not spawnable";
        storageCategory = 1;
        lifetime = 3888000;
        isMeleeWeapon = 0;
        weight = 5000;
        itemSize[] = { 10, 10 };
        physLayer = "item_large";
        carveNavmesh = 1;
        isDeployable = 0;

        class DamageSystem
        {
            class GlobalHealth
            {
                class Health
                {
                    hitpoints = 1000;
                };
            };
            class DamageZones
            {
                class Body
                {
                    class Health
                    {
                        hitpoints = 1000;
                        transferToGlobalCoef = 1.0;
                    };
                    componentNames[] = {"Component01"};
                    fatalInjuryCoef = -1;
                };
            };
        };
    };

    // ========================================================================
    // LFPG_Flag_T1 — Tier 1
    // Slots custom para upgrade a T2: 1 WoodenLog + 3 WoodenPlank + 10 Nail
    // ========================================================================
    class LFPG_Flag_T1: LFPG_FlagBase
    {
        scope = 2;
        displayName = "$STR_LFPG_FLAG_T1";
        descriptionShort = "$STR_LFPG_FLAG_T1_DESC";
        model = "\SimpleGroup\data\T1\T1_Flagpole.p3d";
        weight = 3000;
        itemSize[] = { 10, 10 };

        class AnimationSources
        {
            class flag_mast
            {
                source = "user";
                animPeriod = 0.5;
                initPhase = 1;
            };
        };

        attachments[] =
        {
            "LFPG_FlagLog",
            "LFPG_FlagPlanks",
            "LFPG_FlagNailsT2"
        };
        class GUIInventoryAttachmentsProps
        {
            class UpgradeMaterials
            {
                name = "Upgrade to T2";
                description = "";
                attachmentSlots[] = {"LFPG_FlagLog", "LFPG_FlagPlanks", "LFPG_FlagNailsT2"};
                icon = "set:dayz_inventory image:cat_common_cargo";
            };
        };
    };

    // ========================================================================
    // LFPG_Flag_T2 — Tier 2
    // Slots custom para upgrade a T3: 3 WoodenLog + 1 Rope + 60 Nail + 10 Stone + 4 MetalPlatePieces
    // Material_FPole_Flag: vanilla flag (any Flag_Base), required by the upgrade
    // to T3 and moved to the T3 by it; not drawn on the T2 model.
    // ========================================================================
    class LFPG_Flag_T2: LFPG_FlagBase
    {
        scope = 2;
        displayName = "$STR_LFPG_FLAG_T2";
        descriptionShort = "$STR_LFPG_FLAG_T2_DESC";
        model = "\SimpleGroup\data\T2\T2_Flagpole.p3d";
        weight = 8000;
        itemSize[] = { 10, 10 };

        attachments[] =
        {
            "LFPG_FlagLogsT3",
            "LFPG_FlagRope",
            "LFPG_FlagNails",
            "LFPG_FlagStones",
            "LFPG_FlagPlatePieces",
            "Material_FPole_Flag"
        };
        class GUIInventoryAttachmentsProps
        {
            class UpgradeMaterials
            {
                name = "Upgrade to T3";
                description = "";
                attachmentSlots[] = {"LFPG_FlagLogsT3", "LFPG_FlagRope", "LFPG_FlagNails", "LFPG_FlagStones", "LFPG_FlagPlatePieces", "Material_FPole_Flag"};
                icon = "set:dayz_inventory image:cat_common_cargo";
            };
        };
    };

    // ========================================================================
    // LFPG_Flag_T3 — Tier 3 (max, sin slots de upgrade)
    // A T2 upgrades to this class unless the server config has m_BatteryFlag = 1
    // (then to LFPG_Flag_T3_Electric below).
    // Material_FPole_Flag: vanilla flag drawn by the vanilla DZ_Flag proxy on
    // flag_mast; locked while the flag is not fully lowered (LFPG_Flag_T3.c)
    // ========================================================================
    class LFPG_Flag_T3: LFPG_FlagBase
    {
        scope = 2;
        displayName = "$STR_LFPG_FLAG_T3";
        descriptionShort = "$STR_LFPG_FLAG_T3_DESC";
        model = "\SimpleGroup\data\T3\T3_Flagpole.p3d";
        weight = 15000;
        itemSize[] = { 10, 10 };

        class AnimationSources
        {
            class flag_mast
            {
                source = "user";
                animPeriod = 0.5;
                initPhase = 1;
            };
        };

        attachments[] = { "Material_FPole_Flag" };
        class GUIInventoryAttachmentsProps
        {
            // Same category as the vanilla TerritoryFlag (DZ\gear\camping\config.cpp)
            class Flag
            {
                name = "$STR_CfgVehicles_TerritoryFlag_Att_Category_Flag";
                description = "";
                attachmentSlots[] = {"Material_FPole_Flag"};
                icon = "set:dayz_inventory image:tf_flag";
            };
        };
    };

    // ========================================================================
    // LFPG_Flag_T3_Electric — Tier 3 with the power system (m_BatteryFlag = 1)
    // Car battery slot and LFPowerGrid consumer (LFPG_Flag_T3_Electric.c).
    // Model with the electric box; the cables are shown only while a battery
    // is attached.
    // ========================================================================
    class LFPG_Flag_T3_Electric: LFPG_Flag_T3
    {
        scope = 2;
        model = "\SimpleGroup\data\T3\T3_Electric_Flagpole.p3d";
        // Index 0: the battery cables, shown only while a battery is attached (LFPG_Flag_T3_Electric.c)
        simpleHiddenSelections[] = { "battery_cables" };

        attachments[] = { "LFPG_FlagBattery", "Material_FPole_Flag" };
        class GUIInventoryAttachmentsProps
        {
            class PowerSupply
            {
                name = "Power Supply";
                description = "";
                attachmentSlots[] = {"LFPG_FlagBattery"};
                icon = "set:dayz_inventory image:cat_common_cargo";
            };
            // Same category as the vanilla TerritoryFlag (DZ\gear\camping\config.cpp)
            class Flag
            {
                name = "$STR_CfgVehicles_TerritoryFlag_Att_Category_Flag";
                description = "";
                attachmentSlots[] = {"Material_FPole_Flag"};
                icon = "set:dayz_inventory image:tf_flag";
            };
        };
    };

    // ========================================================================
    // Vanilla item overrides — anadir inventorySlot custom
    // Desde DayZ 1.07+ todos los items usan inventorySlot[] (array)
    // += funciona correctamente en todos los casos
    // ========================================================================
    class WoodenLog: Inventory_Base
    {
        inventorySlot[] += {"LFPG_FlagLog", "LFPG_FlagLogsT3"};
    };
    class Rope: Inventory_Base
    {
        inventorySlot[] += {"LFPG_FlagRope"};
    };
    class WoodenPlank: Inventory_Base
    {
        inventorySlot[] += {"LFPG_FlagPlanks"};
    };
    class Nail: Inventory_Base
    {
        inventorySlot[] += {"LFPG_FlagNails", "LFPG_FlagNailsT2"};
    };
    class Stone: Inventory_Base
    {
        inventorySlot[] += {"LFPG_FlagStones"};
    };
    class CarBattery: Inventory_Base
    {
        inventorySlot[] += {"LFPG_FlagBattery"};
    };
};

// ============================================================================
// CfgNonAIVehicles — draw an attached car battery at the electric T3 battery proxy
// Own single-slot attachment proxy, as the vanilla flag (ProxyDZ_Flag). The
// vanilla vehicle part proxy ProxyBattery_Car, with this slot added to its
// list, drew nothing on the T3. The class name is "Proxy" + the model basename
// of proxy:\SimpleGroup\data\T3\LFPG_FlagBattery.001 (T3_Electric_Flagpole.p3d)
// ============================================================================

class CfgNonAIVehicles
{
    class ProxyAttachment;
    class ProxyLFPG_FlagBattery: ProxyAttachment
    {
        scope = 2;
        inventorySlot[] = {"LFPG_FlagBattery"};
        model = "\SimpleGroup\data\T3\LFPG_FlagBattery.p3d";
    };
};

// ============================================================================
// CfgMods
// ============================================================================

class CfgMods
{
    class SimpleGroup
    {
        dir = "SimpleGroup";
        name = "SimpleGroup";
        type = "mod";
        inputs = "SimpleGroup\inputs.xml";
        dependencies[] = { "Game", "World", "Mission" };

        class defs
        {
            class gameScriptModule
            {
                value = "";
                files[] = { "SimpleGroup/scripts/3_Game" };
            };
            class worldScriptModule
            {
                value = "";
                files[] = { "SimpleGroup/scripts/4_World" };
            };
            class missionScriptModule
            {
                value = "";
                files[] = { "SimpleGroup/scripts/5_Mission" };
            };
        };
    };
};
