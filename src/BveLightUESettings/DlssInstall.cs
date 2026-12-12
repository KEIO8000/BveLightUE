// Installs NVIDIA DLSS for the user (docs/DLSS.md, "利用者が入れる DLSS"). The add-on ships without any
// NVIDIA file (docs/DISTRIBUTION.md §2.6-2.7); this takes the DLLs straight from NVIDIA's own release of
// the Streamline SDK on GitHub, after the user has read and accepted NVIDIA's licences, into
// <BVE's folder>\BveLightUE-DLSS\:
//   - only the files needed (about 36 MB of the 276 MB archive): the archive is read in pieces over
//     HTTP ranges - its table of contents, then each wanted file - and each file is unpacked here;
//   - every file is checked against the SHA-256 written below (this exact release), and every DLL also
//     for NVIDIA's Authenticode signature, before it is put in place;
//   - install.ini, the list of what was installed, is written last: the folder counts as installed only
//     with it (d3d9.dll, main.cpp installedDlssDir; Features below).
// An installation is replaced or removed by first renaming its folder to BveLightUE-DLSS.old. That works
// while BVE runs with some of the DLLs loaded (frame generation in BVE, DLSS in the Unreal application):
// the running processes keep the renamed copy until they end, and d3d9.dll deletes what is left of it at
// BVE's next start. Only when another program holds a file open without delete sharing does the rename
// fail: then a new installation waits in BveLightUE-DLSS.new and a removal is marked with
// remove.pending, and d3d9.dll carries them out at BVE's next start (main.cpp applyPendingDlss).
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace BveLightUESettings
{
    // What is fetched: one release of NVIDIA Streamline, file by file with its SHA-256.
    internal static class DlssPackage
    {
        public const string Name = "NVIDIA Streamline SDK 2.14.16";
        public const string Url = "https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip";
        public const long ArchiveBytes = 276016170;
        public const string FolderName = "BveLightUE-DLSS";

        // { path in the archive, file name here, SHA-256 }
        public static readonly string[][] Dlls =
        {
            new[] { "bin/x64/sl.interposer.dll", "sl.interposer.dll", "b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf" },
            new[] { "bin/x64/sl.common.dll", "sl.common.dll", "38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75" },
            new[] { "bin/x64/sl.dlss.dll", "sl.dlss.dll", "18871eea87c90345da97d8109faa81ea7d5840e8d99b51b55b0e46cfa177f84e" },
            new[] { "bin/x64/sl.dlss_g.dll", "sl.dlss_g.dll", "3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f" },
            new[] { "bin/x64/sl.reflex.dll", "sl.reflex.dll", "443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122" },
            new[] { "bin/x64/sl.pcl.dll", "sl.pcl.dll", "5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770" },
            new[] { "bin/x64/nvngx_dlss.dll", "nvngx_dlss.dll", "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e" },
            new[] { "bin/x64/nvngx_dlssg.dll", "nvngx_dlssg.dll", "8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7" },
        };

        // { path in the archive, file name here, SHA-256, title shown }
        public static readonly string[][] Licenses =
        {
            new[] { "bin/x64/nvngx_dlss.license.txt", "nvngx_dlss.license.txt", "3027f23ca5a46dd9cb8183fbd522983a86f64d7daac5982912bf9f214671f294",
                    "NVIDIA RTX SDKs LICENSE (DLSS, フレーム生成: nvngx_dlss.dll, nvngx_dlssg.dll ほか)" },
            new[] { "bin/x64/reflex.license.txt", "reflex.license.txt", "ebf83c07fb3b2939908c3795d887afde3161c89a28ba391724efc784ce1bdabe",
                    "NVIDIA Reflex のライセンス (sl.reflex.dll, sl.pcl.dll)" },
            new[] { "license.txt", "streamline.license.txt", "7b6f23e7d6f3ad6292f9308d2b42cdc3d82ae4e9b2abb55f230279d83bedd43d",
                    "NVIDIA Streamline のライセンス (MIT: sl.*.dll)" },
        };

        public static string OwnDir()
        {
            try { return Path.GetDirectoryName(typeof(DlssPackage).Assembly.Location) ?? ""; }
            catch (Exception) { return ""; }
        }

        public static string Folder() { return Path.Combine(OwnDir(), FolderName); }

        // True when a new file can be made in BVE's folder, where DLSS goes (the DLL and the UE application
        // load it from there). Program Files lets users only read: there the install and the removal cannot
        // work without administrator rights, so the window says so before anything is downloaded.
        public static bool CanWrite()
        {
            try
            {
                // (a name of its own: the DLL's probe, main.cpp folderWritable, runs in the same process)
                string probe = Path.Combine(OwnDir(), "bvelightue-dlss-probe-" + Guid.NewGuid().ToString("N") + ".tmp");
                using (new FileStream(probe, FileMode.CreateNew, FileAccess.Write, FileShare.None, 1, FileOptions.DeleteOnClose)) { }
                return true;
            }
            catch (UnauthorizedAccessException) { return false; }
            catch (System.Security.SecurityException) { return false; }
            catch (IOException) { return false; }
            catch (ArgumentException) { return false; }
            catch (NotSupportedException) { return false; }
        }

        // What is in the folder: the installed package's name, or null (not installed, or removal pending)
        public static string Installed()
        {
            string dir = Folder();
            string ini = Path.Combine(dir, "install.ini");
            if (!File.Exists(ini) || File.Exists(Path.Combine(dir, "remove.pending"))) return null;
            try
            {
                foreach (string line in File.ReadAllLines(ini, Encoding.UTF8))
                    if (line.StartsWith("Package=", StringComparison.Ordinal)) return line.Substring(8);
            }
            catch (Exception) { }
            return "?";
        }

        public static bool Pending() { return File.Exists(Path.Combine(Folder() + ".new", "install.ini")); }

        // The files one side needs are there (Features: whether to show its settings)
        public static bool Has(params string[] files)
        {
            if (Installed() == null) return false;
            string dir = Folder();
            foreach (string f in files)
                if (!File.Exists(Path.Combine(dir, f))) return false;
            return true;
        }
    }

    // A zip archive read in pieces over HTTP ranges (or from a local file, for a test).
    internal sealed class RemoteZip
    {
        public sealed class Entry
        {
            public string Name;
            public int Method;
            public uint Crc;
            public long Packed, Size, HeaderOffset;
        }

        private readonly string url;
        private readonly long length;
        public readonly Dictionary<string, Entry> Entries = new Dictionary<string, Entry>(StringComparer.Ordinal);
        public long Downloaded;  // bytes fetched so far (progress)
        public volatile bool Cancel;

        public RemoteZip(string url, long expectedLength)
        {
            this.url = url;
            length = expectedLength;
            // the end of the archive: the end record and, before it, the table of contents
            int tailBytes = (int)Math.Min(65536 + 22, length);
            byte[] tail = Read(length - tailBytes, tailBytes);
            int eocd = -1;
            for (int i = tail.Length - 22; i >= 0; i--)
                if (tail[i] == 0x50 && tail[i + 1] == 0x4b && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) { eocd = i; break; }
            if (eocd < 0) throw new InvalidDataException("ZIP の終わりの記録が見つかりません");
            uint cdSize = BitConverter.ToUInt32(tail, eocd + 12), cdOffset = BitConverter.ToUInt32(tail, eocd + 16);
            if (cdOffset == 0xFFFFFFFF || cdSize == 0xFFFFFFFF) throw new InvalidDataException("ZIP64 の書庫には対応していません");
            byte[] cd = Read(cdOffset, (int)cdSize);
            int p = 0;
            while (p + 46 <= cd.Length && BitConverter.ToUInt32(cd, p) == 0x02014b50)
            {
                var e = new Entry();
                e.Method = BitConverter.ToUInt16(cd, p + 10);
                e.Crc = BitConverter.ToUInt32(cd, p + 16);
                e.Packed = BitConverter.ToUInt32(cd, p + 20);
                e.Size = BitConverter.ToUInt32(cd, p + 24);
                int n = BitConverter.ToUInt16(cd, p + 28), x = BitConverter.ToUInt16(cd, p + 30), c = BitConverter.ToUInt16(cd, p + 32);
                e.HeaderOffset = BitConverter.ToUInt32(cd, p + 42);
                e.Name = Encoding.UTF8.GetString(cd, p + 46, n);
                Entries[e.Name] = e;
                p += 46 + n + x + c;
            }
            if (Entries.Count == 0) throw new InvalidDataException("ZIP の目次が読めません");
        }

        // Bytes [offset, offset + count) of the archive, in one request
        public byte[] Read(long offset, int count)
        {
            var buf = new byte[count];
            if (count == 0) return buf;
            if (File.Exists(url))
            {
                using (var f = new FileStream(url, FileMode.Open, FileAccess.Read, FileShare.Read))
                {
                    f.Position = offset;
                    ReadAll(f, buf);
                }
                return buf;
            }
            var req = (HttpWebRequest)WebRequest.Create(url);
            req.UserAgent = "BveLightUE-DLSS-installer";
            req.AddRange(offset, offset + count - 1);
            req.Timeout = 30000;
            req.ReadWriteTimeout = 60000;
            req.AutomaticDecompression = DecompressionMethods.None;
            using (var resp = (HttpWebResponse)req.GetResponse())
            {
                if (resp.StatusCode != HttpStatusCode.PartialContent)
                    throw new IOException("配布サーバーが部分的な取得に応じませんでした (HTTP " + (int)resp.StatusCode + ")");
                using (Stream s = resp.GetResponseStream()) ReadAll(s, buf);
            }
            return buf;
        }

        private void ReadAll(Stream s, byte[] buf)
        {
            int got = 0;
            while (got < buf.Length)
            {
                if (Cancel) throw new OperationCanceledException();
                int n = s.Read(buf, got, Math.Min(65536, buf.Length - got));
                if (n <= 0) throw new EndOfStreamException("ダウンロードが途中で切れました");
                got += n;
                Interlocked.Add(ref Downloaded, n);
            }
        }

        // One file of the archive, unpacked, its CRC-32 checked
        public byte[] Extract(string name)
        {
            Entry e;
            if (!Entries.TryGetValue(name, out e)) throw new InvalidDataException(name + " がこの書庫にありません");
            byte[] lh = Read(e.HeaderOffset, 30);
            if (BitConverter.ToUInt32(lh, 0) != 0x04034b50) throw new InvalidDataException(name + ": ファイルの見出しが壊れています");
            long data = e.HeaderOffset + 30 + BitConverter.ToUInt16(lh, 26) + BitConverter.ToUInt16(lh, 28);
            byte[] packed = Read(data, (int)e.Packed);
            byte[] raw;
            if (e.Method == 0) raw = packed;
            else if (e.Method == 8)
            {
                raw = new byte[e.Size];
                using (var d = new DeflateStream(new MemoryStream(packed), CompressionMode.Decompress))
                {
                    int got = 0;
                    while (got < raw.Length)
                    {
                        int n = d.Read(raw, got, raw.Length - got);
                        if (n <= 0) break;
                        got += n;
                    }
                    if (got != raw.Length) throw new InvalidDataException(name + ": 展開した大きさが合いません");
                }
            }
            else throw new InvalidDataException(name + ": 対応していない圧縮方式 " + e.Method);
            if (Crc32(raw) != e.Crc) throw new InvalidDataException(name + ": CRC が合いません (壊れたダウンロード)");
            return raw;
        }

        private static uint[] crcTable;
        private static uint Crc32(byte[] data)
        {
            if (crcTable == null)
            {
                var t = new uint[256];
                for (uint i = 0; i < 256; i++)
                {
                    uint c = i;
                    for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                    t[i] = c;
                }
                crcTable = t;
            }
            uint crc = 0xFFFFFFFFu;
            foreach (byte b in data) crc = crcTable[(crc ^ b) & 0xFF] ^ (crc >> 8);
            return crc ^ 0xFFFFFFFFu;
        }
    }

    // The work itself, without a window (the window below runs it on a thread of its own; a test can
    // call it directly).
    internal static class DlssInstaller
    {
        public static long PackedBytes(RemoteZip zip)
        {
            long n = 0;
            foreach (string[] f in DlssPackage.Dlls) n += zip.Entries[f[0]].Packed;
            foreach (string[] f in DlssPackage.Licenses) n += zip.Entries[f[0]].Packed;
            return n;
        }

        public static RemoteZip Open(string source)
        {
            ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
            return new RemoteZip(source ?? DlssPackage.Url, DlssPackage.ArchiveBytes);
        }

        // The licence texts, checked against their SHA-256 (what the user reads is what is installed)
        public static List<KeyValuePair<string, string>> Licenses(RemoteZip zip)
        {
            var list = new List<KeyValuePair<string, string>>();
            foreach (string[] l in DlssPackage.Licenses)
            {
                byte[] b = zip.Extract(l[0]);
                Check(l[1], b, l[2]);
                list.Add(new KeyValuePair<string, string>(l[3], Text(b)));
            }
            return list;
        }

        // Fetches, checks and installs. Returns what the user is told.
        public static string Install(RemoteZip zip, Action<string> status)
        {
            string own = DlssPackage.OwnDir();
            string target = DlssPackage.Folder();
            string work = target + ".download";
            if (Directory.Exists(work)) Directory.Delete(work, true);
            Directory.CreateDirectory(work);
            try
            {
                foreach (string[] l in DlssPackage.Licenses)
                {
                    byte[] b = zip.Extract(l[0]);
                    Check(l[1], b, l[2]);
                    File.WriteAllBytes(Path.Combine(work, l[1]), b);
                }
                foreach (string[] f in DlssPackage.Dlls)
                {
                    status(f[1] + " をダウンロードしています");
                    byte[] b = zip.Extract(f[0]);
                    Check(f[1], b, f[2]);
                    string path = Path.Combine(work, f[1]);
                    File.WriteAllBytes(path, b);
                    string why = Signature.Check(path);
                    if (why != null) throw new InvalidDataException(f[1] + ": " + why);
                }
                // the list, last: with it the folder counts as installed
                var ini = new StringBuilder();
                ini.AppendLine("; NVIDIA DLSS installed by the BveLightUE settings window (docs/DLSS.md). Remove it there, or delete this folder.");
                ini.AppendLine("[Install]");
                ini.AppendLine("Package=" + DlssPackage.Name);
                ini.AppendLine("Source=" + DlssPackage.Url);
                ini.AppendLine("Date=" + DateTime.Now.ToString("yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture));
                ini.AppendLine("LicenseAccepted=yes");
                var names = new List<string>();
                foreach (string[] f in DlssPackage.Dlls) names.Add(f[1]);
                ini.AppendLine("Files=" + string.Join(",", names.ToArray()));
                File.WriteAllText(Path.Combine(work, "install.ini"), ini.ToString(), new UTF8Encoding(false));
            }
            catch (Exception)
            {
                TryDelete(work);
                throw;
            }

            // into place: at once when the older installation's folder can be renamed (loaded DLLs do not stop
            // that), else - another program holds one of its files - at BVE's next start
            string pending = target + ".new";
            TryDelete(pending);
            if (Directory.Exists(target) && !MoveAside(target))
            {
                Directory.Move(work, pending);
                Entry.Log("dlss install: " + DlssPackage.Name + " downloaded; the old installation is in use - replaced at BVE's next start");
                return "ダウンロードして確かめました。前に入れた DLSS のファイルが使用中なので、入れ替えは BVE の次の起動のときに行われます。";
            }
            Directory.Move(work, target);
            Entry.Log("dlss install: " + DlssPackage.Name + " installed into " + target);
            Touch();
            return "入りました（" + DlssPackage.Name + "）。\n\n" +
                   "・DLSS (拡大): UE アプリが自動で再起動して使い始めます。\n" +
                   "・フレーム生成: BVE を再起動すると使えます。\n" +
                   "・設定ウィンドウを開き直すと、DLSS とフレーム生成の項目が表示されます。";
        }

        // Removes the installation; at BVE's next start when its folder cannot be renamed (a file held open)
        public static string Remove()
        {
            string target = DlssPackage.Folder();
            TryDelete(target + ".new");
            if (!Directory.Exists(target)) return "DLSS は入っていません。";
            if (MoveAside(target))
            {
                Entry.Log("dlss install: removed");
                Touch();
                return "DLSS を外しました。";
            }
            File.WriteAllText(Path.Combine(target, "remove.pending"), "removed by the settings window\r\n");
            Entry.Log("dlss install: in use - removed at BVE's next start");
            Touch();
            return "DLSS のファイルが使用中なので、BVE の次の起動のときに外します（それまでも新しくは使われません）。";
        }

        // Renames the folder out of the way and deletes it (what is loaded stays until BVE's next start);
        // false (folder as it was) when the rename fails, i.e. another program holds a file open
        private static bool MoveAside(string dir)
        {
            string old = dir + ".old";
            TryDelete(old);
            try { Directory.Move(dir, old); }
            catch (IOException) { return false; }
            catch (UnauthorizedAccessException) { return false; }
            TryDelete(old);  // what cannot go now is removed at the next start (main.cpp)
            return true;
        }

        private static void TryDelete(string dir)
        {
            try { if (Directory.Exists(dir)) Directory.Delete(dir, true); }
            catch (Exception) { }
        }

        // The settings file's time stamp moved: d3d9.dll reads the settings again, finds the installed
        // folder (or not) and starts the Unreal application again with it (main.cpp readUeSettings)
        private static void Touch()
        {
            try { if (File.Exists(Ini.FilePath)) File.SetLastWriteTime(Ini.FilePath, DateTime.Now); }
            catch (Exception) { }
        }

        private static void Check(string name, byte[] data, string sha256)
        {
            using (var h = SHA256.Create())
            {
                string got = BitConverter.ToString(h.ComputeHash(data)).Replace("-", "").ToLowerInvariant();
                if (got != sha256)
                    throw new InvalidDataException(name + " の中身が、このインストーラーが知っている " + DlssPackage.Name + " のものと違います (SHA-256 " + got + ")");
            }
        }

        // UTF-8 where it is valid, else Windows-1252 (reflex.license.txt has such quotes)
        private static string Text(byte[] b)
        {
            string s;
            try { s = new UTF8Encoding(false, true).GetString(b); }
            catch (DecoderFallbackException) { s = Encoding.GetEncoding(1252).GetString(b); }
            if (s.Length > 0 && s[0] == '﻿') s = s.Substring(1);
            return s.Replace("\r\n", "\n").Replace("\n", "\r\n");
        }
    }

    // NVIDIA's Authenticode signature on a file (WinVerifyTrust, then the signer's name)
    internal static class Signature
    {
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct WINTRUST_FILE_INFO
        {
            public uint cbStruct;
            public string pcwszFilePath;
            public IntPtr hFile;
            public IntPtr pgKnownSubject;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct WINTRUST_DATA
        {
            public uint cbStruct;
            public IntPtr pPolicyCallbackData;
            public IntPtr pSIPClientData;
            public uint dwUIChoice;
            public uint fdwRevocationChecks;
            public uint dwUnionChoice;
            public IntPtr pFile;
            public uint dwStateAction;
            public IntPtr hWVTStateData;
            public IntPtr pwszURLReference;
            public uint dwProvFlags;
            public uint dwUIContext;
            public IntPtr pSignatureSettings;
        }

        [DllImport("wintrust.dll", CharSet = CharSet.Unicode)]
        private static extern int WinVerifyTrust(IntPtr hwnd, ref Guid action, ref WINTRUST_DATA data);

        // null when the file carries a valid signature of NVIDIA Corporation, else why not
        public static string Check(string path)
        {
            var file = new WINTRUST_FILE_INFO { cbStruct = (uint)Marshal.SizeOf(typeof(WINTRUST_FILE_INFO)), pcwszFilePath = path };
            IntPtr pFile = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(WINTRUST_FILE_INFO)));
            try
            {
                Marshal.StructureToPtr(file, pFile, false);
                var data = new WINTRUST_DATA
                {
                    cbStruct = (uint)Marshal.SizeOf(typeof(WINTRUST_DATA)),
                    dwUIChoice = 2,           // WTD_UI_NONE
                    fdwRevocationChecks = 0,  // WTD_REVOKE_NONE (works offline)
                    dwUnionChoice = 1,        // WTD_CHOICE_FILE
                    pFile = pFile,
                    dwStateAction = 0,
                    dwProvFlags = 0x00000010, // WTD_REVOCATION_CHECK_NONE
                };
                var action = new Guid("00AAC56B-CD44-11d0-8CC2-00C04FC295EE");  // WINTRUST_ACTION_GENERIC_VERIFY_V2
                int r = WinVerifyTrust(IntPtr.Zero, ref action, ref data);
                if (r != 0) return "署名を確かめられません (WinVerifyTrust 0x" + r.ToString("X8") + ")";
            }
            finally
            {
                Marshal.DestroyStructure(pFile, typeof(WINTRUST_FILE_INFO));
                Marshal.FreeHGlobal(pFile);
            }
            try
            {
                string subject = X509Certificate.CreateFromSignedFile(path).Subject;
                if (subject.IndexOf("O=NVIDIA Corporation", StringComparison.Ordinal) < 0) return "NVIDIA の署名ではありません (" + subject + ")";
            }
            catch (CryptographicException e) { return "署名者が読めません (" + e.Message + ")"; }
            return null;
        }
    }

    // The window: what it does, NVIDIA's licences, agree, download, progress; remove.
    internal sealed class DlssInstallForm : Form
    {
        private readonly Label state = new Label { AutoSize = true, Margin = new Padding(0, 4, 0, 4) };
        private readonly TabControl licenseTabs = new TabControl { Dock = DockStyle.Fill };
        private readonly CheckBox agree = new CheckBox { Text = "上の NVIDIA のライセンスを読み、同意します", AutoSize = true, Enabled = false };
        private readonly Button readLicenses = new Button { Text = "ライセンスを読み込む", AutoSize = true };
        private readonly Button install = new Button { Text = "ダウンロードして入れる", AutoSize = true, Enabled = false };
        private readonly Button remove = new Button { Text = "外す", AutoSize = true };
        private readonly Button cancel = new Button { Text = "中止", AutoSize = true, Enabled = false };
        private readonly Button close = new Button { Text = "閉じる", AutoSize = true };
        private readonly ProgressBar progress = new ProgressBar { Width = 300, Height = 16, Maximum = 1000 };
        private readonly Label status = new Label { AutoSize = true, Margin = new Padding(8, 6, 0, 0) };
        private readonly System.Windows.Forms.Timer tick = new System.Windows.Forms.Timer { Interval = 200 };
        private RemoteZip zip;
        private Thread worker;
        private long total;

        public DlssInstallForm()
        {
            Text = "NVIDIA DLSS を入れる";
            Font = SystemFonts.MessageBoxFont;
            ClientSize = new Size(760, 560);
            MinimumSize = new Size(560, 420);
            StartPosition = FormStartPosition.CenterParent;
            ShowInTaskbar = false;

            var about = new Label
            {
                AutoSize = true,
                MaximumSize = new Size(730, 0),
                Text = "NVIDIA DLSS（超解像とフレーム生成）は NVIDIA のソフトウェアで、このアドオンには含まれていません。" +
                       "ここでは、NVIDIA が GitHub で公開している " + DlssPackage.Name + " から必要なファイルだけ（約 36 MB）を NVIDIA の配布場所から直接ダウンロードし、" +
                       "NVIDIA の署名を確かめてから、BVE のフォルダーの " + DlssPackage.FolderName + " に入れます。" +
                       "使うには、下の NVIDIA のライセンスに同意する必要があります（同意するのはあなたと NVIDIA の間の契約です）。" +
                       "RTX シリーズのグラフィックカードが必要です。",
            };
            var top = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, FlowDirection = FlowDirection.TopDown, Padding = new Padding(10, 10, 10, 0), WrapContents = false };
            top.Controls.Add(about);
            top.Controls.Add(state);
            top.Controls.Add(readLicenses);

            var bottom = new FlowLayoutPanel { Dock = DockStyle.Bottom, AutoSize = true, FlowDirection = FlowDirection.TopDown, Padding = new Padding(10, 4, 10, 10), WrapContents = false };
            bottom.Controls.Add(agree);
            var row = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Margin = new Padding(0, 6, 0, 0) };
            row.Controls.AddRange(new Control[] { install, cancel, remove, close });
            bottom.Controls.Add(row);
            var row2 = new FlowLayoutPanel { AutoSize = true, WrapContents = false };
            row2.Controls.AddRange(new Control[] { progress, status });
            bottom.Controls.Add(row2);

            var middle = new Panel { Dock = DockStyle.Fill, Padding = new Padding(10, 6, 10, 0) };
            middle.Controls.Add(licenseTabs);
            Controls.Add(middle);
            Controls.Add(bottom);
            Controls.Add(top);

            readLicenses.Click += delegate { Run(true); };
            agree.CheckedChanged += delegate { install.Enabled = agree.Checked && worker == null; };
            install.Click += delegate { Run(false); };
            cancel.Click += delegate { if (zip != null) zip.Cancel = true; status.Text = "中止しています..."; };
            remove.Click += delegate
            {
                if (MessageBox.Show(this, DlssPackage.FolderName + " を消して DLSS を外しますか?", Text, MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK) return;
                try { MessageBox.Show(this, DlssInstaller.Remove(), Text, MessageBoxButtons.OK, MessageBoxIcon.Information); }
                catch (Exception e) { MessageBox.Show(this, "外せませんでした。\n" + e.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning); }
                ShowState();
            };
            close.Click += delegate { Close(); };
            tick.Tick += delegate
            {
                if (zip == null || total <= 0) return;
                long d = Interlocked.Read(ref zip.Downloaded);
                progress.Value = (int)Math.Min(1000, d * 1000 / total);
            };
            ShowState();
        }

        private void ShowState()
        {
            string inst = DlssPackage.Installed();
            state.Text = DlssPackage.Pending() ? "いまの状態: 新しく入れたものが BVE の次の起動を待っています"
                       : inst != null ? "いまの状態: 入っています（" + inst + "）"
                       : "いまの状態: 入っていません";
            remove.Enabled = inst != null && worker == null;
            if (!writable)
            {
                state.Text += "\nBVE のフォルダーに書き込めないため、入れることも外すこともできません。" +
                              "Program Files にある BVE では、BVE を管理者として起動するか、BVE を書き込めるフォルダーに置いてください。";
                install.Enabled = remove.Enabled = agree.Enabled = false;
            }
        }

        private readonly bool writable = DlssPackage.CanWrite();

        // licencesOnly: read the table of contents and the licences; else install
        private void Run(bool licencesOnly)
        {
            if (worker != null) return;
            readLicenses.Enabled = install.Enabled = remove.Enabled = agree.Enabled = false;
            cancel.Enabled = true;
            status.Text = licencesOnly ? "NVIDIA の配布場所に接続しています..." : "ダウンロードしています...";
            progress.Value = 0;
            worker = new Thread(delegate ()
            {
                string message = null, error = null;
                List<KeyValuePair<string, string>> texts = null;
                try
                {
                    if (zip == null) zip = DlssInstaller.Open(null);
                    zip.Cancel = false;
                    zip.Downloaded = 0;
                    if (licencesOnly)
                    {
                        total = 0;
                        texts = DlssInstaller.Licenses(zip);
                    }
                    else
                    {
                        total = DlssInstaller.PackedBytes(zip);
                        message = DlssInstaller.Install(zip, delegate (string s) { BeginInvoke((Action)delegate { status.Text = s; }); });
                    }
                }
                catch (OperationCanceledException) { error = "中止しました。"; }
                catch (Exception e)
                {
                    error = (licencesOnly ? "ライセンスを読み込めませんでした。" : "入れられませんでした。") + "\n" + e.Message;
                    Entry.Log("dlss install: " + e.GetType().Name + ": " + e.Message);
                }
                try { BeginInvoke((Action)delegate { Done(licencesOnly, texts, message, error); }); }
                catch (InvalidOperationException) { }  // the window was closed meanwhile
            });
            worker.IsBackground = true;
            worker.Start();
            tick.Start();
        }

        private void Done(bool licencesOnly, List<KeyValuePair<string, string>> texts, string message, string error)
        {
            worker = null;
            tick.Stop();
            cancel.Enabled = false;
            readLicenses.Enabled = true;
            if (texts != null)
            {
                licenseTabs.TabPages.Clear();
                foreach (KeyValuePair<string, string> t in texts)
                {
                    var page = new TabPage(t.Key);
                    page.Controls.Add(new TextBox { Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Both, WordWrap = true, Dock = DockStyle.Fill, Text = t.Value, BackColor = SystemColors.Window });
                    licenseTabs.TabPages.Add(page);
                }
                readLicenses.Text = "ライセンスを読み込み直す";
                status.Text = "ライセンスを読み込みました。読んで同意したら、チェックを入れてください。";
            }
            agree.Enabled = licenseTabs.TabPages.Count > 0;
            install.Enabled = agree.Checked && agree.Enabled;
            if (!licencesOnly && error == null)
            {
                progress.Value = 1000;
                status.Text = "完了";
                MessageBox.Show(this, message, Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
            }
            if (error != null)
            {
                status.Text = error.Split('\n')[0];
                MessageBox.Show(this, error, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
            ShowState();
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (worker != null && zip != null) zip.Cancel = true;
            base.OnFormClosing(e);
        }
    }
}
