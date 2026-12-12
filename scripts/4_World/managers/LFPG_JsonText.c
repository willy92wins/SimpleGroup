// ============================================================================
// LFPG_JsonText.c - 4_World/managers
// Hand-written JSON helpers shared by the groups save, the type scan and the
// event log. Native JSON strings truncate on read past 1023 bytes, so long
// output is kept as a list of parts and streamed to disk in small chunks.
// ============================================================================

const int LFPG_WRITE_CHUNK_BYTES = 1000;

class LFPG_JsonText
{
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
};
