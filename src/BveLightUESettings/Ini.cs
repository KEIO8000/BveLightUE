// Reading and writing bvelightue.ini with the Windows profile functions: every comment and every line we
// do not change stays exactly as it is. They take the file as ANSI without a BOM and UTF-16 with one; the
// proxy (d3d9.dll) decodes the file itself and also takes UTF-8 (main.cpp, iniFileValue), so a UTF-8 value
// with characters outside ASCII shows wrongly here (docs/OPEN_ISSUES.md).
using System;
using System.Runtime.InteropServices;
using System.Text;

namespace BveLightUESettings
{
    internal static class Ini
    {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetPrivateProfileStringW")]
        private static extern uint GetPrivateProfileString(string section, string key, string def, StringBuilder buf, uint size, string file);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, EntryPoint = "WritePrivateProfileStringW", SetLastError = true)]
        private static extern bool WritePrivateProfileString(string section, string key, string value, string file);

        private const string Absent = "\u0001absent\u0001";

        public static string FilePath;

        // The value, or null when the key is not in the file.
        public static string Read(string section, string key)
        {
            var sb = new StringBuilder(4096);
            GetPrivateProfileString(section, key, Absent, sb, (uint)sb.Capacity, FilePath);
            string v = sb.ToString();
            return v == Absent ? null : v;
        }

        // Changes one key in place; a key that is not there yet is added at the end of its section
        // (the section is added at the end of the file when it is missing).
        public static void Write(string section, string key, string value)
        {
            if (!WritePrivateProfileString(section, key, value ?? "", FilePath))
                throw new InvalidOperationException("bvelightue.ini に書き込めません (エラー " + Marshal.GetLastWin32Error() + ")");
        }
    }
}
