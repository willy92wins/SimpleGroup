// ============================================================================
// LFPG_InventorySnapshot.c - 4_World/managers
// Read-only inventory snapshot for the admin channel (SPEC-V2 §1.1, §1.5).
//
// The JSON is written by hand: the item tree is recursive and has optional
// fields (slot, quantity, cargo), and native JSON strings truncate on read
// past 1023 bytes, so JsonFileLoader is not used for m_Data. The output is
// kept as a list of parts; WriteParts() streams them to disk in small chunks.
//
// Limits: depth 6 (hands and the player's attachments are depth 1) and at
// most 400 items. Anything cut sets "truncated": true.
// ============================================================================

const int LFPG_SNAPSHOT_MAX_DEPTH = 6;
const int LFPG_SNAPSHOT_MAX_ITEMS = 400;
const int LFPG_WRITE_CHUNK_BYTES = 1000;

class LFPG_InventorySnapshot
{
    protected ref array<string> m_Parts;
    protected int m_Items;
    protected bool m_Truncated;
    // V2b: an item just removed with DeleteSafe() (entityai.c:791) can still
    // be in the hierarchy until its juncture runs; the snapshot leaves it out.
    protected EntityAI m_Skip;

    void LFPG_InventorySnapshot()
    {
        m_Parts = new array<string>;
        m_Items = 0;
        m_Truncated = false;
        m_Skip = null;
    }

    void SetSkip(EntityAI item)
    {
        m_Skip = item;
    }

    protected bool IsSkipped(EntityAI item)
    {
        if (!item)
            return true;
        if (m_Skip && item == m_Skip)
            return true;
        return item.IsSetForDeletion();
    }

    array<string> GetParts()
    {
        return m_Parts;
    }

    bool IsTruncated()
    {
        return m_Truncated;
    }

    int GetItemCount()
    {
        return m_Items;
    }

    // ------------------------------------------------------------------
    // Helpers
    // ------------------------------------------------------------------

    // Steam64 as stored by the mod: 17 digits starting with 7656119.
    static bool IsSteam64(string uid)
    {
        if (uid.Length() != 17)
            return false;
        if (uid.Substring(0, 7) != "7656119")
            return false;
        string digits = "0123456789";
        int i;
        for (i = 7; i < 17; i = i + 1)
        {
            if (digits.IndexOf(uid.Get(i)) < 0)
                return false;
        }
        return true;
    }

    // Backslash, quote and the usual control characters. Any other byte
    // below 0x20 is dropped so the output always parses.
    static string JsonEscape(string text)
    {
        string escaped = "";
        int len = text.Length();
        int i;
        for (i = 0; i < len; i = i + 1)
        {
            string ch = text.Get(i);
            int code = ch.ToAscii();
            if (ch == "\\")
                escaped = escaped + "\\\\";
            else if (ch == "\"")
                escaped = escaped + "\\\"";
            else if (ch == "\n")
                escaped = escaped + "\\n";
            else if (ch == "\r")
                escaped = escaped + "\\r";
            else if (ch == "\t")
                escaped = escaped + "\\t";
            else if (code >= 0 && code < 32)
                continue;
            else
                escaped = escaped + ch;
        }
        return escaped;
    }

    static string JsonString(string text)
    {
        return "\"" + JsonEscape(text) + "\"";
    }

    static string JsonBool(bool value)
    {
        if (value)
            return "true";
        return "false";
    }

    static string UtcStamp()
    {
        int year;
        int month;
        int day;
        int hour;
        int minute;
        int second;
        GetYearMonthDayUTC(year, month, day);
        GetHourMinuteSecondUTC(hour, minute, second);
        string stamp = year.ToStringLen(4) + "-" + month.ToStringLen(2) + "-" + day.ToStringLen(2);
        stamp = stamp + "T" + hour.ToStringLen(2) + ":" + minute.ToStringLen(2) + ":" + second.ToStringLen(2) + "Z";
        return stamp;
    }

    // Seconds since 1970-01-01 UTC (days-from-civil). Fits an int until 2038.
    static int UtcEpoch()
    {
        int year;
        int month;
        int day;
        int hour;
        int minute;
        int second;
        GetYearMonthDayUTC(year, month, day);
        GetHourMinuteSecondUTC(hour, minute, second);
        int y = year;
        if (month <= 2)
            y = y - 1;
        int era = y / 400;
        int yoe = y - era * 400;
        int mp = month + 9;
        if (month > 2)
            mp = month - 3;
        int doy = (153 * mp + 2) / 5 + day - 1;
        int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        int days = era * 146097 + doe - 719468;
        return days * 86400 + hour * 3600 + minute * 60 + second;
    }

    static int PartsBytes(array<string> parts)
    {
        int total = 0;
        if (!parts)
            return 0;
        int count = parts.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            total = total + parts[i].Length();
        }
        return total;
    }

    // Streams the parts to a file in chunks of at most 1000 bytes. Chunks are
    // byte slices; written back to back they reproduce the exact bytes.
    static bool WriteParts(string path, array<string> parts)
    {
        FileHandle handle = OpenFile(path, FileMode.WRITE);
        if (!handle)
            return false;
        int count = parts.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            string part = parts[i];
            int size = part.Length();
            int offset = 0;
            while (offset < size)
            {
                int length = size - offset;
                if (length > LFPG_WRITE_CHUNK_BYTES)
                    length = LFPG_WRITE_CHUNK_BYTES;
                FPrint(handle, part.Substring(offset, length));
                offset = offset + length;
            }
        }
        CloseFile(handle);
        return true;
    }

    // ------------------------------------------------------------------
    // Player lookup
    // ------------------------------------------------------------------

    // Connected player whose identity has this Steam64, or null.
    static PlayerBase FindOnlinePlayer(string steam64)
    {
        array<Man> players = new array<Man>;
        GetGame().GetPlayers(players);
        int count = players.Count();
        int i;
        for (i = 0; i < count; i = i + 1)
        {
            PlayerBase candidate = PlayerBase.Cast(players[i]);
            if (!candidate)
                continue;
            PlayerIdentity identity = candidate.GetIdentity();
            if (!identity)
                continue;
            if (identity.GetPlainId() == steam64)
                return candidate;
        }
        return null;
    }

    // ------------------------------------------------------------------
    // Builder
    // ------------------------------------------------------------------

    // m_Data object for this player. source is "live" or "disconnect".
    void Build(PlayerBase player, string steam64, string playerName, string source)
    {
        m_Parts.Clear();
        m_Items = 0;
        m_Truncated = false;

        vector pos = player.GetPosition();
        string head = "{\"source\":" + JsonString(source);
        head = head + ",\"taken_at\":" + JsonString(UtcStamp());
        head = head + ",\"taken_at_tick\":" + GetGame().GetTime().ToString();
        head = head + ",\"player\":{\"steam64\":" + JsonString(steam64);
        head = head + ",\"name\":" + JsonString(playerName);
        head = head + ",\"type\":" + JsonString(player.GetType());
        head = head + ",\"pos\":[" + pos[0].ToString() + "," + pos[1].ToString() + "," + pos[2].ToString() + "]";
        head = head + ",\"alive\":" + JsonBool(player.IsAlive()) + "}";

        string handsJson = "null";
        EntityAI inHands = player.GetHumanInventory().GetEntityInHands();
        if (inHands && !IsSkipped(inHands))
        {
            string handsItem = ItemJson(inHands, "{\"hands\":true}", "", 1);
            if (handsItem != "")
                handsJson = handsItem;
        }
        head = head + ",\"hands\":" + handsJson + ",\"attachments\":[";
        m_Parts.Insert(head);

        // Top-level attachments go in their own parts: a full backpack can be
        // tens of KB and is never concatenated with the rest.
        GameInventory playerInv = player.GetInventory();
        int attCount = playerInv.AttachmentCount();
        bool firstAtt = true;
        int a;
        for (a = 0; a < attCount; a = a + 1)
        {
            EntityAI att = playerInv.GetAttachmentFromIndex(a);
            if (IsSkipped(att))
                continue;
            string attSlot = SlotNameOf(player, att);
            string attPath = "{\"slot\":" + JsonString(attSlot) + "}";
            string attJson = ItemJson(att, attPath, attSlot, 1);
            if (attJson == "")
                continue;
            if (!firstAtt)
                attJson = "," + attJson;
            m_Parts.Insert(attJson);
            firstAtt = false;
        }

        m_Parts.Insert("],\"truncated\":" + JsonBool(m_Truncated) + "}");
    }

    // Slot of an attachment, looked up from its parent: the item's own
    // inventory location gives no slot under a weapon held in hands
    // (measured in DayZDiag 1.30). The location is only the fallback.
    static string SlotNameOf(EntityAI parent, EntityAI item)
    {
        GameInventory parentInv = parent.GetInventory();
        int slotCount = parentInv.GetAttachmentSlotsCount();
        int s;
        for (s = 0; s < slotCount; s = s + 1)
        {
            int parentSlot = parentInv.GetAttachmentSlotId(s);
            if (parentInv.FindAttachment(parentSlot) == item)
                return InventorySlots.GetSlotName(parentSlot);
        }
        InventoryLocation loc = new InventoryLocation;
        if (!item.GetInventory().GetCurrentInventoryLocation(loc))
            return "";
        int slotId = loc.GetSlot();
        if (slotId < 0)
            return "";
        return InventorySlots.GetSlotName(slotId);
    }

    // One <item>. pathItems is the inside of the "path" array; slotName is
    // empty for hands and cargo. Returns "" when the 400-item cap is hit.
    protected string ItemJson(EntityAI item, string pathItems, string slotName, int depth)
    {
        if (m_Items >= LFPG_SNAPSHOT_MAX_ITEMS)
        {
            m_Truncated = true;
            return "";
        }
        m_Items = m_Items + 1;

        int netLow;
        int netHigh;
        item.GetNetworkID(netLow, netHigh);

        string json = "{\"net\":[" + netLow.ToString() + "," + netHigh.ToString() + "]";
        json = json + ",\"path\":[" + pathItems + "]";
        json = json + ",\"type\":" + JsonString(item.GetType());
        if (slotName != "")
            json = json + ",\"slot\":" + JsonString(slotName);
        json = json + ",\"health01\":" + item.GetHealth01("", "").ToString();

        Magazine mag = Magazine.Cast(item);
        ItemBase ib = ItemBase.Cast(item);
        if (mag)
        {
            json = json + ",\"quantity\":" + mag.GetAmmoCount().ToString();
            json = json + ",\"quantity_max\":" + mag.GetAmmoMax().ToString();
        }
        else if (ib && ib.HasQuantity())
        {
            json = json + ",\"quantity\":" + ib.GetQuantity().ToString();
            json = json + ",\"quantity_max\":" + ib.GetQuantityMax().ToString();
        }

        GameInventory inv = item.GetInventory();
        bool canDescend = depth < LFPG_SNAPSHOT_MAX_DEPTH;

        CargoBase cargo = inv.GetCargo();
        if (cargo)
        {
            json = json + ",\"cargo\":{\"w\":" + cargo.GetWidth().ToString();
            json = json + ",\"h\":" + cargo.GetHeight().ToString() + ",\"items\":[";
            int cargoCount = cargo.GetItemCount();
            if (cargoCount > 0 && !canDescend)
                m_Truncated = true;
            bool firstCargo = true;
            int c;
            for (c = 0; c < cargoCount && canDescend; c = c + 1)
            {
                EntityAI cargoItem = cargo.GetItem(c);
                if (IsSkipped(cargoItem))
                    continue;
                int row;
                int col;
                int w;
                int h;
                cargo.GetItemRowCol(c, row, col);
                cargo.GetItemSize(c, w, h);
                string cargoPath = pathItems + ",{\"cargo\":[" + row.ToString() + "," + col.ToString() + "]}";
                string cargoJson = ItemJson(cargoItem, cargoPath, "", depth + 1);
                if (cargoJson == "")
                    continue;
                string entry = "{\"row\":" + row.ToString() + ",\"col\":" + col.ToString();
                entry = entry + ",\"w\":" + w.ToString() + ",\"h\":" + h.ToString();
                entry = entry + ",\"item\":" + cargoJson + "}";
                if (!firstCargo)
                    entry = "," + entry;
                json = json + entry;
                firstCargo = false;
            }
            json = json + "]}";
        }

        json = json + ",\"attachments\":[";
        int attCount = inv.AttachmentCount();
        if (attCount > 0 && !canDescend)
            m_Truncated = true;
        bool firstAtt = true;
        int a;
        for (a = 0; a < attCount && canDescend; a = a + 1)
        {
            EntityAI att = inv.GetAttachmentFromIndex(a);
            if (IsSkipped(att))
                continue;
            string attSlot = SlotNameOf(item, att);
            string attPath = pathItems + ",{\"slot\":" + JsonString(attSlot) + "}";
            string attJson = ItemJson(att, attPath, attSlot, depth + 1);
            if (attJson == "")
                continue;
            if (!firstAtt)
                attJson = "," + attJson;
            json = json + attJson;
            firstAtt = false;
        }
        json = json + "]}";
        return json;
    }

    // ------------------------------------------------------------------
    // Disconnect snapshot (§1.5, first point)
    // ------------------------------------------------------------------

    static string SnapshotPath(string steam64)
    {
        return LFPG_TerritoryConfig.GetAdminSnapshotsDir() + "/" + steam64 + ".json";
    }

    // Writes $profile:SimpleGroup/admin/snapshots/<steam64>.json with
    // source "disconnect". Caller checks that the channel is enabled.
    static void WriteDisconnectSnapshot(PlayerBase player, string steam64, string playerName)
    {
        if (!player || !player.IsAlive())
            return;
        if (!IsSteam64(steam64))
        {
            LFPG_Log.Info("Admin snapshot: disconnect of a player without a valid Steam64 (" + steam64 + "), not saved");
            return;
        }
        string adminDir = LFPG_TerritoryConfig.GetAdminDir();
        string snapDir = LFPG_TerritoryConfig.GetAdminSnapshotsDir();
        if (!FileExist(LFPG_TerritoryConfig.GetConfigDir()))
            MakeDirectory(LFPG_TerritoryConfig.GetConfigDir());
        if (!FileExist(adminDir))
            MakeDirectory(adminDir);
        if (!FileExist(snapDir))
            MakeDirectory(snapDir);
        if (!FileExist(snapDir))
        {
            LFPG_Log.Error("Admin snapshot: cannot create " + snapDir);
            return;
        }

        LFPG_InventorySnapshot snap = new LFPG_InventorySnapshot();
        snap.Build(player, steam64, playerName, "disconnect");
        string path = SnapshotPath(steam64);
        if (!WriteParts(path, snap.GetParts()))
        {
            LFPG_Log.Error("Admin snapshot: cannot write " + path);
            return;
        }
        string msg = "Admin snapshot: disconnect of " + steam64 + " saved, items=" + snap.GetItemCount().ToString();
        msg = msg + " bytes=" + PartsBytes(snap.GetParts()).ToString();
        if (snap.IsTruncated())
            msg = msg + " (truncated)";
        LFPG_Log.Info(msg);
    }
};
