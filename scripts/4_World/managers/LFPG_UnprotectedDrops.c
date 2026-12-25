// ============================================================================
// LFPG_UnprotectedDrops.c - 4_World/managers
// Items left over the furniture limit, kept through a server restart.
//
// A dropped or placed item over the limit gets no slot and no flag refresh, and
// is removed when its time runs out. The removal timer lives in the call queue,
// so a restart would lose it and the recount would take the item into the base.
// This file keeps each such item by persistent ID with the UTC second it is due,
// next to the economy storage, so a wipe clears it too. Server only.
// ============================================================================

class LFPG_UnprotectedDropEntry
{
    int b1;
    int b2;
    int b3;
    int b4;
    string type;
    int dueUtc;
};

class LFPG_UnprotectedDropsData
{
    ref array<ref LFPG_UnprotectedDropEntry> m_Entries;
};

class LFPG_UnprotectedDrops
{
    protected static ref LFPG_UnprotectedDropsData s_Data;
    // Entries matched to a live item since this boot. The rest are pruned once.
    protected static ref array<ref LFPG_UnprotectedDropEntry> s_Seen;
    protected static bool s_Pruned;
    // Changes not yet on disk; a failed save leaves it set.
    protected static bool s_Dirty;
    protected static bool s_SaveScheduled;

    static string GetPath()
    {
        return LFPG_TerritoryConfig.GetStorageDir() + "/unprotected_drops.json";
    }

    protected static void EnsureLoaded()
    {
        if (s_Data)
            return;

        s_Data = new LFPG_UnprotectedDropsData;
        s_Data.m_Entries = new array<ref LFPG_UnprotectedDropEntry>;
        s_Seen = new array<ref LFPG_UnprotectedDropEntry>;

        string path = GetPath();
        if (!FileExist(path))
            return;

        string raw;
        if (!LFPG_GroupsStorage.ReadText(path, raw))
        {
            LFPG_Log.Error("Unprotected drops: cannot read " + path);
            return;
        }

        LFPG_UnprotectedDropsData loaded = new LFPG_UnprotectedDropsData;
        string error;
        if (!JsonFileLoader<LFPG_UnprotectedDropsData>.LoadData(raw, loaded, error))
        {
            LFPG_Log.Error("Unprotected drops: cannot parse " + path + ": " + error);
            return;
        }
        if (loaded.m_Entries)
            s_Data.m_Entries = loaded.m_Entries;

        LFPG_Log.Info("Unprotected drops loaded: " + s_Data.m_Entries.Count().ToString());
    }

    protected static bool Save()
    {
        string dir = LFPG_TerritoryConfig.GetStorageDir();
        if (!FileExist(dir))
            MakeDirectory(dir);

        string error;
        if (!JsonFileLoader<LFPG_UnprotectedDropsData>.SaveFile(GetPath(), s_Data, error))
        {
            LFPG_Log.Error("Unprotected drops: cannot save: " + error);
            s_Dirty = true;
            return false;
        }
        s_Dirty = false;
        return true;
    }

    // One full save for every change within a second.
    protected static void RequestSave()
    {
        s_Dirty = true;
        if (s_SaveScheduled)
            return;
        s_SaveScheduled = true;
        GetGame().GetCallQueue(CALL_CATEGORY_GAMEPLAY).CallLater(LFPG_UnprotectedDrops.FlushIfDirty, 1000, false);
    }

    // Writes the list now when changes are pending. Called by the scheduled
    // write and at shutdown.
    static void FlushIfDirty()
    {
        s_SaveScheduled = false;
        if (!s_Dirty)
            return;
        Save();
    }

    protected static int Find(int b1, int b2, int b3, int b4)
    {
        int count = s_Data.m_Entries.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            LFPG_UnprotectedDropEntry entry = s_Data.m_Entries[i];
            if (entry.b1 == b1 && entry.b2 == b2 && entry.b3 == b3 && entry.b4 == b4)
                return i;
        }
        return -1;
    }

    // Records the item as due in the given number of seconds. False when the item
    // has no persistent ID yet: then only the timer of this boot removes it.
    static bool Add(EntityAI item, int seconds)
    {
        EnsureLoaded();

        int b1;
        int b2;
        int b3;
        int b4;
        item.GetPersistentID(b1, b2, b3, b4);
        if (b1 == 0 && b2 == 0 && b3 == 0 && b4 == 0)
        {
            LFPG_Log.Error("Unprotected drop without persistent ID, not kept through a restart: " + item.GetType());
            return false;
        }

        int idx = Find(b1, b2, b3, b4);
        LFPG_UnprotectedDropEntry entry;
        if (idx >= 0)
        {
            entry = s_Data.m_Entries[idx];
        }
        else
        {
            entry = new LFPG_UnprotectedDropEntry;
            entry.b1 = b1;
            entry.b2 = b2;
            entry.b3 = b3;
            entry.b4 = b4;
            s_Data.m_Entries.Insert(entry);
        }
        entry.type = item.GetType();
        entry.dueUtc = LFPG_EventLog.UnixNow() + seconds;
        if (s_Seen.Find(entry) < 0)
            s_Seen.Insert(entry);
        RequestSave();
        return true;
    }

    static void Remove(EntityAI item)
    {
        EnsureLoaded();
        if (s_Data.m_Entries.Count() == 0)
            return;

        int b1;
        int b2;
        int b3;
        int b4;
        item.GetPersistentID(b1, b2, b3, b4);
        int idx = Find(b1, b2, b3, b4);
        if (idx < 0)
            return;

        LFPG_UnprotectedDropEntry entry = s_Data.m_Entries[idx];
        int seenIdx = s_Seen.Find(entry);
        if (seenIdx >= 0)
            s_Seen.Remove(seenIdx);
        s_Data.m_Entries.Remove(idx);
        RequestSave();
    }

    // Seconds left for a loaded item, or -1 when it is not on the list.
    // Never below 1: an overdue item goes on the next timer tick.
    static int Claim(EntityAI item)
    {
        EnsureLoaded();
        if (s_Data.m_Entries.Count() == 0)
            return -1;

        int b1;
        int b2;
        int b3;
        int b4;
        item.GetPersistentID(b1, b2, b3, b4);
        int idx = Find(b1, b2, b3, b4);
        if (idx < 0)
            return -1;

        LFPG_UnprotectedDropEntry entry = s_Data.m_Entries[idx];
        if (s_Seen.Find(entry) < 0)
            s_Seen.Insert(entry);

        int left = entry.dueUtc - LFPG_EventLog.UnixNow();
        if (left < 1)
            left = 1;
        return left;
    }

    // After the storage load: entries no live item claimed are gone already.
    static void PruneUnclaimed()
    {
        if (s_Pruned)
            return;
        s_Pruned = true;

        EnsureLoaded();
        int removed = 0;
        int i = s_Data.m_Entries.Count() - 1;
        while (i >= 0)
        {
            LFPG_UnprotectedDropEntry entry = s_Data.m_Entries[i];
            if (s_Seen.Find(entry) < 0)
            {
                s_Data.m_Entries.Remove(i);
                removed = removed + 1;
            }
            i = i - 1;
        }
        if (removed > 0)
        {
            LFPG_Log.Info("Unprotected drops pruned (item gone): " + removed.ToString());
            Save();
        }
    }
};
