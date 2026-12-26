// ============================================================================
// LFPG_UpdateBackup.c - 3_Game
// Fixed copy of the data on disk, taken once before the first boot of a new
// release changes anything. The rotating .bak files do not cover that: two
// saves are enough to overwrite both.
//   $profile:SimpleGroup/backups/<date>_<time>_build-<LFPG_BUILD>/
// Nothing here is ever deleted or read back by the mod.
// ============================================================================

// Bump it in every published PBO: a different value is what triggers the copy.
const string LFPG_BUILD = "20261226-d";

class LFPG_UpdateBackup
{
    // Folder of this session, shared by the config and the world data.
    protected static string s_Dir;

    protected static string GetMarkerPath()
    {
        return LFPG_TerritoryConfig.GetStorageDir() + "/last-build";
    }

    protected static bool EnsureDir(string path)
    {
        if (!FileExist(path))
            MakeDirectory(path);
        return FileExist(path);
    }

    protected static bool PrepareDir()
    {
        if (s_Dir != "")
            return true;

        string root = LFPG_TerritoryConfig.GetConfigDir() + "/backups";
        if (!EnsureDir(LFPG_TerritoryConfig.GetConfigDir()) || !EnsureDir(root))
            return false;

        int year;
        int month;
        int day;
        int hour;
        int minute;
        int second;
        GetYearMonthDay(year, month, day);
        GetHourMinuteSecond(hour, minute, second);
        string stamp = year.ToStringLen(4) + month.ToStringLen(2) + day.ToStringLen(2);
        stamp = stamp + "_" + hour.ToStringLen(2) + minute.ToStringLen(2) + second.ToStringLen(2);
        string base = root + "/" + stamp + "_build-" + LFPG_BUILD;
        string dir = base;
        int index = 0;
        while (FileExist(dir))
        {
            index = index + 1;
            dir = base + "." + index.ToString();
        }
        if (!EnsureDir(dir))
            return false;
        s_Dir = dir;
        return true;
    }

    // Copies and reads back. A file the text reader rejects (NUL bytes after a
    // power loss) is compared by its byte count.
    protected static bool CopyVerified(string from, string to)
    {
        bool ok = CopyFile(from, to);
        if (ok)
        {
            string text;
            if (LFPG_GroupsStorage.ReadText(from, text))
                ok = LFPG_GroupsStorage.FilesEqual(from, to);
            else
                ok = LFPG_GroupsStorage.ReadByteCount(from) >= 0 && LFPG_GroupsStorage.ReadByteCount(from) == LFPG_GroupsStorage.ReadByteCount(to);
        }
        if (!ok && FileExist(to))
            DeleteFile(to);
        return ok;
    }

    // Copy of config.json as the administrator left it. copyPath is "" on failure.
    static bool BackupConfig(out string copyPath)
    {
        copyPath = "";
        if (!PrepareDir())
        {
            LFPG_Log.Error("Update backup: cannot create a folder under " + LFPG_TerritoryConfig.GetConfigDir() + "/backups");
            return false;
        }
        string target = s_Dir + "/config.json";
        if (!CopyVerified(LFPG_TerritoryConfig.GetConfigPath(), target))
        {
            LFPG_Log.Error("Update backup: config.json could not be copied to " + s_Dir);
            return false;
        }
        copyPath = target;
        LFPG_Log.Info("Update backup: config.json copied to " + s_Dir);
        return true;
    }

    // Called before the first read of groups and vehicles, which may already set
    // files aside. A failure is reported and retried on the next boot; it does
    // not stop the load, because the format of these files has not changed.
    static void BackupWorld()
    {
        string marker = GetMarkerPath();
        string lastBuild;
        if (FileExist(marker) && LFPG_GroupsStorage.ReadText(marker, lastBuild) && lastBuild == LFPG_BUILD)
            return;

        string storage = LFPG_TerritoryConfig.GetStorageDir();
        array<string> names = {"groups.json", "groups.json.tmp", "groups.json.bak", "groups.json.bak2", "groups.json.bakslot", "vehicles.json", "vehicles.json.tmp", "vehicles.json.bak", "unprotected_drops.json"};
        int copied = 0;
        int failed = 0;
        for (int i = 0; i < names.Count(); i = i + 1)
        {
            string source = storage + "/" + names[i];
            if (!FileExist(source))
                continue;
            if (PrepareDir() && CopyVerified(source, s_Dir + "/" + names[i]))
                copied = copied + 1;
            else
            {
                failed = failed + 1;
                LFPG_Log.Error("Update backup: could not copy " + source);
            }
        }
        if (failed > 0)
        {
            LFPG_Log.Error("Update backup: INCOMPLETE, " + failed.ToString() + " file(s) missing. It will be retried on the next boot.");
            return;
        }
        if (copied > 0)
        {
            string configCopy;
            if (FileExist(LFPG_TerritoryConfig.GetConfigPath()) && !FileExist(s_Dir + "/config.json"))
                BackupConfig(configCopy);
            LFPG_Log.Info("Update backup: " + copied.ToString() + " group and vehicle file(s) from " + storage + " copied to " + s_Dir);
        }

        FileHandle handle = OpenFile(marker, FileMode.WRITE);
        if (!handle)
        {
            LFPG_Log.Error("Update backup: cannot write " + marker + "; the copy will be repeated on the next boot.");
            return;
        }
        FPrint(handle, LFPG_BUILD);
        CloseFile(handle);
    }
};
