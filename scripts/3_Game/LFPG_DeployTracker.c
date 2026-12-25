// ============================================================================
// LFPG_DeployTracker.c - 3_Game
// Mapa estatico: entityKey -> groupID
//
// FIX D-4: Clave compuesta "low_high" desde GetNetworkID para evitar colisiones
//          de int32 GetID() en sesiones largas.
// FIX I-23: ClearByGroup(groupID) para limpiar tras DissolveGroup.
// FIX G-10: ClearAll() para Mission end en cliente.
//
// Registra items contados como mueble para decrement O(1) sin scan de posicion.
// Elimina double-decrement: Untrack borra la entrada, segunda llamada retorna "".
// Se repuebla automaticamente en cada recalibracion.
// ============================================================================

class LFPG_DeployTracker
{
    protected static ref map<string, string> s_Map;
    protected static ref map<string, string> s_GardenMap;
    // groupID -> keys, so ClearByGroup only visits that group's keys
    protected static ref map<string, ref array<string>> s_GroupIndex;
    protected static ref map<string, ref array<string>> s_GardenGroupIndex;

    // Helper para construir la clave compuesta
    static string MakeKey(int low, int high)
    {
        string k = low.ToString();
        k = k + "_";
        k = k + high.ToString();
        return k;
    }

    // Construir clave desde una entidad (usa GetNetworkID - 64bit)
    static string MakeKeyFromEntity(EntityAI ent)
    {
        if (!ent)
            return "";
        int lo = 0;
        int hi = 0;
        ent.GetNetworkID(lo, hi);
        return MakeKey(lo, hi);
    }

    // === DEPLOY (muebles) ===

    static void Track(EntityAI ent, string groupID)
    {
        if (!ent)
            return;
        if (!s_Map)
        {
            s_Map = new map<string, string>;
        }
        string key = MakeKeyFromEntity(ent);
        if (key == "")
            return;
        string current = "";
        if (s_Map.Find(key, current) && current == groupID)
            return;
        s_Map.Set(key, groupID);
        if (!s_GroupIndex)
        {
            s_GroupIndex = new map<string, ref array<string>>;
        }
        array<string> keys = null;
        if (!s_GroupIndex.Find(groupID, keys) || !keys)
        {
            keys = new array<string>;
            s_GroupIndex.Set(groupID, keys);
        }
        keys.Insert(key);
    }

    // Desregistrar y retornar el groupID. Retorna "" si no estaba tracked.
    static string Untrack(EntityAI ent)
    {
        if (!ent || !s_Map)
            return "";

        string key = MakeKeyFromEntity(ent);
        if (key == "" || !s_Map.Contains(key))
            return "";

        string groupID = s_Map.Get(key);
        s_Map.Remove(key);
        return groupID;
    }

    // FIX C-3: Idempotencia — ya esta trackeado este item como deploy?
    static bool IsTracked(EntityAI ent)
    {
        if (!ent || !s_Map)
            return false;
        string key = MakeKeyFromEntity(ent);
        if (key == "")
            return false;
        return s_Map.Contains(key);
    }

    // === GARDEN (plots + greenhouses) ===

    static void TrackGarden(EntityAI ent, string groupID)
    {
        if (!ent)
            return;
        if (!s_GardenMap)
        {
            s_GardenMap = new map<string, string>;
        }
        string key = MakeKeyFromEntity(ent);
        if (key == "")
            return;
        string currentG = "";
        if (s_GardenMap.Find(key, currentG) && currentG == groupID)
            return;
        s_GardenMap.Set(key, groupID);
        if (!s_GardenGroupIndex)
        {
            s_GardenGroupIndex = new map<string, ref array<string>>;
        }
        array<string> keysG = null;
        if (!s_GardenGroupIndex.Find(groupID, keysG) || !keysG)
        {
            keysG = new array<string>;
            s_GardenGroupIndex.Set(groupID, keysG);
        }
        keysG.Insert(key);
    }

    static string UntrackGarden(EntityAI ent)
    {
        if (!ent || !s_GardenMap)
            return "";

        string key = MakeKeyFromEntity(ent);
        if (key == "" || !s_GardenMap.Contains(key))
            return "";

        string groupID = s_GardenMap.Get(key);
        s_GardenMap.Remove(key);
        return groupID;
    }

    // FIX C-3: Idempotencia para gardens
    static bool IsGardenTracked(EntityAI ent)
    {
        if (!ent || !s_GardenMap)
            return false;
        string key = MakeKeyFromEntity(ent);
        if (key == "")
            return false;
        return s_GardenMap.Contains(key);
    }

    // FIX I-23: Limpiar todas las entradas de un grupo (tras DissolveGroup)
    static void ClearByGroup(string groupID)
    {
        if (groupID == "")
            return;

        // Deploy map
        if (s_Map && s_GroupIndex)
        {
            array<string> keys = null;
            if (s_GroupIndex.Find(groupID, keys) && keys)
            {
                int countD = keys.Count();
                int i;
                for (i = 0; i < countD; i = i + 1)
                {
                    string keyD = keys[i];
                    string valD = "";
                    if (s_Map.Find(keyD, valD) && valD == groupID)
                    {
                        s_Map.Remove(keyD);
                    }
                }
                s_GroupIndex.Remove(groupID);
            }
        }

        // Garden map
        if (s_GardenMap && s_GardenGroupIndex)
        {
            array<string> keysG = null;
            if (s_GardenGroupIndex.Find(groupID, keysG) && keysG)
            {
                int countG = keysG.Count();
                int j;
                for (j = 0; j < countG; j = j + 1)
                {
                    string keyG = keysG[j];
                    string valG = "";
                    if (s_GardenMap.Find(keyG, valG) && valG == groupID)
                    {
                        s_GardenMap.Remove(keyG);
                    }
                }
                s_GardenGroupIndex.Remove(groupID);
            }
        }
    }

    // Limpiar mapas e indices (llamado antes de recalibracion para repoblar)
    static void Clear()
    {
        if (s_Map)
        {
            s_Map.Clear();
        }
        if (s_GardenMap)
        {
            s_GardenMap.Clear();
        }
        if (s_GroupIndex)
        {
            s_GroupIndex.Clear();
        }
        if (s_GardenGroupIndex)
        {
            s_GardenGroupIndex.Clear();
        }
    }

    // FIX G-10: Alias para claridad — clear en Mission end (cliente)
    static void ClearAll()
    {
        Clear();
    }
}
