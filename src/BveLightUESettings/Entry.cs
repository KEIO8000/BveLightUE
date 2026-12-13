// Entry point, called once by our d3d9.dll (src\BveLightUE\src\clrhost.cpp) inside BVE's own .NET runtime.
// On BVE's UI thread a timer then
//  - adds a "BveLightUE" tab to BVE's settings window whenever that window opens (found only through the
//    public WinForms API: open forms, their titles and controls),
//  - adds "BveLightUE の設定..." to BVE's right-click menu,
//  - opens our own settings window when the key ([Settings] Key, default Ctrl+Shift+F9) is pressed.
// That window runs on a thread of its own (see ShowWindow).
// No exception may ever reach BVE: every entry point catches everything.
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

// version of the release; d3d9.dll has the same in kProductVersion (src\BveLightUE\src\common.h)
[assembly: System.Reflection.AssemblyVersion("0.2.4.0")]
[assembly: System.Reflection.AssemblyFileVersion("0.2.4.0")]
[assembly: System.Reflection.AssemblyInformationalVersion("0.2.4")]
[assembly: System.Reflection.AssemblyProduct("BveLightUE")]

namespace BveLightUESettings
{
    public static class Entry
    {
        [DllImport("d3d9.dll", CharSet = CharSet.Unicode, EntryPoint = "BveLightUE_Log")]
        private static extern void NativeLog(string text);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] private delegate void FrameCallback();
        [DllImport("d3d9.dll", EntryPoint = "BveLightUE_SetFrameCallback")]
        private static extern void SetFrameCallback(FrameCallback cb);
        private static readonly FrameCallback frameCallback = OnFrame;  // kept alive for the native side
        [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
        [DllImport("user32.dll")] private static extern short GetAsyncKeyState(int vk);
        private delegate bool EnumProc(IntPtr h, IntPtr l);
        [DllImport("user32.dll")] private static extern bool EnumThreadWindows(uint thread, EnumProc proc, IntPtr l);
        [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr h);
        [DllImport("kernel32.dll")] private static extern uint GetCurrentThreadId();
        [DllImport("user32.dll")] private static extern IntPtr GetWindow(IntPtr h, uint cmd);

        private const string MenuTag = "BveLightUESettings";
        private static System.Windows.Forms.Timer timer;
        private static int tick;
        private static readonly List<WeakReference> seen = new List<WeakReference>();
        private static bool keyWasDown;
        private static int hotVk;
        private static bool hotCtrl, hotShift, hotAlt;
        private static bool logFailed, embedInBve;
        private static int uiThread;
        private static uint uiNativeThread;

        // Called through ICLRRuntimeHost::ExecuteInDefaultAppDomain: arg is the full path of the settings file
        // (clrhost.cpp); a folder is taken as the folder of bvelightue.ini.
        public static int Start(string arg)
        {
            try
            {
                // the DLL hands the full path of the settings file in use (BVELIGHTUE_INI, bvelightue.ini next to it,
                // or its copy in the user's folder when BVE's folder cannot be written to)
                Ini.FilePath = arg != null && arg.EndsWith(".ini", StringComparison.OrdinalIgnoreCase) ? arg : System.IO.Path.Combine(arg ?? "", "bvelightue.ini");
                iniTime = IniTime();
                ReadHotkey();
                Borderless.Init(Setting("Render", "Borderless"), Setting("Render", "BorderlessKey"));
                // [Settings] EmbedInBve=0: BVE's own windows are never touched (no tab, no menu item); only our window and its key
                string embed = Setting("Settings", "EmbedInBve");
                embedInBve = embed == null || embed.Trim() != "0";
                var t = Thread.CurrentThread;
                Log("start on thread " + t.ManagedThreadId + " (" + t.GetApartmentState() + ", message loop " + Application.MessageLoop +
                    ", open forms " + Application.OpenForms.Count + "), key " + KeyText() + ", embed in BVE " + embedInBve);
                if (t.GetApartmentState() == ApartmentState.STA)
                {
                    StartTimer();
                    return 0;
                }
                // not a UI thread: move over to the thread of BVE's first window as soon as there is one
                var waiter = new Thread(WaitForUiThread) { IsBackground = true, Name = "BveLightUESettings wait" };
                waiter.Start();
                return 0;
            }
            catch (Exception e)
            {
                Log("start failed: " + e);
                return 1;
            }
        }

        // like iniSetting() in the proxy: BVELIGHTUE_<SECTION>_<KEY> wins over the file (automated tests)
        private static string Setting(string section, string key)
        {
            string env = Environment.GetEnvironmentVariable(("BVELIGHTUE_" + section + "_" + key).ToUpperInvariant());
            return !string.IsNullOrEmpty(env) ? env : Ini.Read(section, key);
        }

        private static void WaitForUiThread()
        {
            try
            {
                for (int i = 0; i < 600; i++)
                {
                    Thread.Sleep(500);
                    Form f = null;
                    try { if (Application.OpenForms.Count > 0) f = Application.OpenForms[0]; } catch { }
                    if (f != null && f.IsHandleCreated)
                    {
                        f.BeginInvoke(new MethodInvoker(delegate { try { StartTimer(); } catch (Exception e) { Log("timer: " + e.Message); } }));
                        return;
                    }
                }
                Log("no window of BVE found: settings window not available");
            }
            catch (Exception e) { Log("wait failed: " + e.Message); }
        }

        private static void StartTimer()
        {
            if (timer != null) return;
            uiThread = Thread.CurrentThread.ManagedThreadId;
            uiNativeThread = GetCurrentThreadId();
            lastTick = Environment.TickCount;
            new Thread(Watchdog) { IsBackground = true, Name = "BveLightUESettings watchdog" }.Start();
            timer = new System.Windows.Forms.Timer { Interval = 100 };
            timer.Tick += OnTick;
            timer.Start();
            // BVE draws from its idle loop; the idle event is a second chance in case timer messages come late
            Application.Idle += delegate { if (unchecked(Environment.TickCount - lastTick) >= 100) OnTick(null, EventArgs.Empty); };
            // While a scenario runs, BVE repaints all the time and timer messages never come: d3d9.dll then
            // calls us from its Present (same thread) instead.
            try { SetFrameCallback(frameCallback); }
            catch (Exception e) { Log("no frame callback: " + e.Message); }
            Log("watching on UI thread " + uiThread);
        }

        // Watchdog: once a second a background thread looks at when BVE's UI thread last ran our check
        // (OnTick) and writes one log line when that is more than 4 s ago, and one when the checks are
        // back. It only reads a number and writes the log. BVE's thread is never suspended, waited for or
        // called: suspending a thread can leave the host frozen for good when the thread holds a lock at
        // that moment.
        private static void Watchdog()
        {
            bool silent = false;
            while (true)
            {
                Thread.Sleep(1000);
                try
                {
                    int quiet = unchecked(Environment.TickCount - lastTick);
                    if (quiet > 4000 && !silent)
                    {
                        silent = true;
                        Log("watchdog: BVE's UI thread has not run our check for " + quiet + " ms (busy or waiting, for example loading)");
                    }
                    else if (quiet <= 4000 && silent)
                    {
                        silent = false;
                        Log("watchdog: BVE's UI thread runs again");
                    }
                }
                catch { }
            }
        }

        private static void ReadHotkey()
        {
            string k = Setting("Settings", "Key") ?? Catalog.DefaultHotkey;
            if (k == hotText) return;
            if (hotText != null) Log("key of the settings window now " + k);
            hotText = k;
            if (!KeyNames.ParseHotkey(k, out hotVk, out hotCtrl, out hotShift, out hotAlt))
            {
                Log("[Settings] Key=" + k + " cannot be read, using " + Catalog.DefaultHotkey);
                KeyNames.ParseHotkey(Catalog.DefaultHotkey, out hotVk, out hotCtrl, out hotShift, out hotAlt);
            }
        }

        private static string KeyText()
        {
            return (hotCtrl ? "Ctrl+" : "") + (hotShift ? "Shift+" : "") + (hotAlt ? "Alt+" : "") + KeyNames.Name(hotVk);
        }

        // A panel saved (ours on the window's thread, or the one in BVE's settings window): the next
        // check on BVE's UI thread reads the file at once.
        private static volatile bool saved;

        internal static void SettingsSaved() { saved = true; }

        // bvelightue.ini changed (our panel saved, or an editor): what this assembly handles itself takes
        // effect at once - the key of this window and borderless mode. d3d9.dll watches the file for its own.
        private static DateTime iniTime, iniSeen;
        private static string hotText;

        private static bool IniComplete()
        {
            try
            {
                using (var f = new System.IO.FileStream(Ini.FilePath, System.IO.FileMode.Open, System.IO.FileAccess.Read,
                                                        System.IO.FileShare.ReadWrite | System.IO.FileShare.Delete))
                {
                    var buf = new byte[4096];
                    int n = f.Read(buf, 0, buf.Length);
                    for (int i = 0; i < n; i++) if (buf[i] == (byte)'[') return true;  // a section header
                }
            }
            catch { }
            return false;
        }

        private static DateTime IniTime()
        {
            try { return System.IO.File.GetLastWriteTimeUtc(Ini.FilePath); }
            catch { return DateTime.MinValue; }
        }

        // A change seen by the timer is read once the file has stood still for one check (about a second)
        // and looks complete: an editor may write it in pieces, and a half-written file must not count.
        private static void CheckFile(bool savedByUs)
        {
            DateTime t = IniTime();
            if (t == iniTime) return;
            if (!savedByUs && (t != iniSeen || !IniComplete()))
            {
                iniSeen = t;
                return;
            }
            iniTime = iniSeen = t;
            ReadHotkey();
            Borderless.Reconfigure(Setting("Render", "Borderless"), Setting("Render", "BorderlessKey"));
        }

        private static volatile int lastTick;
        private static readonly EnumProc menuProc = MenuWindow;

        private static void OnFrame()
        {
            try { if (unchecked(Environment.TickCount - lastTick) >= 90) OnTick(null, EventArgs.Empty); }
            catch { }
        }

        private static void OnTick(object sender, EventArgs e)
        {
            try
            {
                lastTick = Environment.TickCount;
                CheckKey();
                if (saved)
                {
                    saved = false;
                    CheckFile(true);
                }
                else if (tick % 10 == 0) CheckFile(false);  // about once a second
                if (tick % 10 == 5)
                {
                    // a scenario without a heading: the heading window (Heading.cs)
                    Form main = MainForm();
                    Heading.Check(main != null ? main.Bounds : Rectangle.Empty);
                }
                if (++tick % 5 == 0 && embedInBve)
                {
                    ScanForms();
                    // BVE's right-click menu is a drop-down window of this thread while it is open
                    EnumThreadWindows(GetCurrentThreadId(), menuProc, IntPtr.Zero);
                }
            }
            catch (Exception ex)
            {
                Log("tick: " + ex.Message);
            }
        }

        private static bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

        private static bool Pressed(int vk, bool ctrl, bool shift, bool alt)
        {
            if (vk <= 0 || !Down(vk) || Down(0x11) != ctrl || Down(0x10) != shift || Down(0x12) != alt) return false;
            uint pid;
            GetWindowThreadProcessId(GetForegroundWindow(), out pid);
            return pid == (uint)System.Diagnostics.Process.GetCurrentProcess().Id;
        }

        private static void CheckKey()
        {
            bool down = Pressed(hotVk, hotCtrl, hotShift, hotAlt);
            if (down && !keyWasDown) ShowWindow();
            keyWasDown = down;
            Borderless.Check(Pressed(Borderless.Vk, Borderless.Ctrl, Borderless.Shift, Borderless.Alt));
        }

        // runs a action from BVE's message loop (a posted message: those still arrive while BVE renders)
        internal static void Later(MethodInvoker a)
        {
            Form f = MainForm();
            if (f != null && f.IsHandleCreated) f.BeginInvoke(new MethodInvoker(delegate { try { a(); } catch (Exception e) { Log("later: " + e.Message); } }));
            else a();
        }

        // The stand-alone window has a UI thread of its own. BVE's UI thread is also its render loop:
        // while a scenario runs it repaints its window without a pause, so its message queue is never
        // empty. With our window on that thread (until 2026-12-03)
        //  - the "save the changes?" message box was never shown: Windows shows a message box when the
        //    queue is empty, but had already disabled every window of the thread, so neither our window
        //    nor BVE's took a click any more - BVE looked frozen after the window was closed (2026-12-02),
        //  - building the window stopped the picture for a second, each tab shown for the first time for
        //    0.1-0.2 s,
        //  - timers never fired there (tool tips).
        // The window has no owner: an owner on another thread would tie the two threads' input together.
        private static readonly object windowLock = new object();
        private static Thread windowThread;
        private static Control windowQueue;   // a control of the window's thread: requests are posted to it
        private static Rectangle showOver;    // BVE's main window at the last request
        private static SettingsForm window;   // only used on the window's thread

        // Called on BVE's UI thread (the key, the menu item): only starts the thread or posts to it.
        internal static void ShowWindow()
        {
            try
            {
                Form main = MainForm();
                lock (windowLock)
                {
                    showOver = main != null ? main.Bounds : Rectangle.Empty;
                    if (windowThread == null)
                    {
                        windowThread = new Thread(WindowThread) { IsBackground = true, Name = "BveLightUESettings window" };
                        windowThread.SetApartmentState(ApartmentState.STA);
                        windowThread.Start();
                    }
                    else if (windowQueue != null) windowQueue.BeginInvoke(new MethodInvoker(OpenWindow));
                    // else the thread is just starting: it opens the window first thing
                }
            }
            catch (Exception e) { Log("cannot open the settings window: " + e.Message); }
        }

        private static void WindowThread()
        {
            try
            {
                // exceptions of the window's handlers go to the log (this event is per thread: BVE's own handler stays out of it)
                Application.ThreadException += delegate(object s, ThreadExceptionEventArgs e) { Log("settings window: " + e.Exception); };
                var queue = new Control();
                IntPtr h = queue.Handle;  // creates its window: BeginInvoke needs one
                lock (windowLock) windowQueue = queue;
                OpenWindow();
                Application.Run();  // stays for later requests; a background thread, it ends with BVE
            }
            catch (Exception e) { Log("settings window thread: " + e); }
            finally
            {
                // the message loop ended (it does not in normal use): the next request starts a new thread
                window = null;
                lock (windowLock)
                {
                    windowQueue = null;
                    windowThread = null;
                }
            }
        }

        // on the window's thread
        private static void OpenWindow()
        {
            try
            {
                if (window != null && !window.IsDisposed)
                {
                    window.ComeForward();
                    return;
                }
                Rectangle over;
                lock (windowLock) over = showOver;
                window = new SettingsForm(over);
                window.Show();
                window.Activate();  // a window shown by a thread that had no input yet does not always get the keyboard by itself
                Log("settings window opened");
            }
            catch (Exception e) { Log("cannot open the settings window: " + e.Message); }
        }

        internal static void WindowClosed(SettingsForm f)
        {
            if (ReferenceEquals(window, f)) window = null;
        }

        // an unowned window of BVE's UI thread (its main window), not one of its dialogs or tool windows
        internal static bool IsBveMainWindow(IntPtr h)
        {
            if (h == IntPtr.Zero || uiNativeThread == 0) return false;
            uint pid;
            return GetWindowThreadProcessId(h, out pid) == uiNativeThread && GetWindow(h, 4) == IntPtr.Zero;  // GW_OWNER
        }

        // BVE's main window: the largest visible form that is not ours
        internal static Form MainForm()
        {
            Form best = null;
            foreach (Form f in OpenForms())
            {
                if (f is SettingsForm || !f.Visible) continue;
                if (best == null || f.Width * f.Height > best.Width * best.Height) best = f;
            }
            return best;
        }

        private static List<Form> OpenForms()
        {
            // our own window opens and closes on its thread: the list can change while it is read
            for (int attempt = 0; ; attempt++)
            {
                var l = new List<Form>();
                try
                {
                    foreach (Form f in Application.OpenForms) l.Add(f);
                    return l;
                }
                catch (InvalidOperationException)
                {
                    if (attempt >= 3) return l;
                }
            }
        }

        private static bool Seen(Form f)
        {
            seen.RemoveAll(w => !w.IsAlive || ((Form)w.Target).IsDisposed);
            foreach (WeakReference w in seen) if (ReferenceEquals(w.Target, f)) return true;
            return false;
        }

        private static void ScanForms()
        {
            foreach (Form f in OpenForms())
            {
                if (f is SettingsForm || f.IsDisposed) continue;
                if (!f.Visible || Seen(f)) continue;
                seen.Add(new WeakReference(f));
                Log("window '" + f.Text + "'");
                TryEmbed(f);
            }
        }

        private static TabControl FindTabs(Control c)
        {
            TabControl best = null;
            foreach (Control ch in c.Controls)
            {
                var t = ch as TabControl ?? FindTabs(ch);
                if (t != null && (best == null || t.TabPages.Count > best.TabPages.Count)) best = t;
            }
            return best;
        }

        // BVE's settings window: a window whose title says settings / options and that has a tab control
        private static void TryEmbed(Form f)
        {
            string title = f.Text ?? "";
            if (!(title.Contains("設定") || title.Contains("オプション") || title.IndexOf("setting", StringComparison.OrdinalIgnoreCase) >= 0 ||
                  title.IndexOf("option", StringComparison.OrdinalIgnoreCase) >= 0)) return;
            TabControl tabs = FindTabs(f);
            if (tabs == null) { Log("'" + title + "' has no tab control: not embedded"); return; }
            foreach (TabPage p in tabs.TabPages) if (p.Name == MenuTag) return;
            var panel = new SettingsPanel();
            var page = new TabPage("BveLightUE") { Name = MenuTag, UseVisualStyleBackColor = true };
            page.Controls.Add(panel);
            tabs.TabPages.Add(page);
            // BVE's OK button saves our changes as well; Cancel drops them
            // (FormClosing, so that a save that fails keeps the window open with the reason instead of losing the changes)
            f.FormClosing += delegate(object sender, FormClosingEventArgs e)
            {
                if (f.DialogResult != DialogResult.OK || !panel.Dirty) return;
                string problem = null;
                try { if (!panel.Save()) problem = panel.LastError; }
                catch (Exception ex) { problem = ex.Message; }
                if (problem == null) return;
                e.Cancel = true;
                Log("save on OK failed: " + problem);
                MessageBox.Show(f, "BveLightUE の設定を保存できませんでした。\n" + problem, "BveLightUE", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            };
            Log("tab added to '" + title + "' (" + tabs.TabPages.Count + " tabs)");
        }

        private static bool MenuWindow(IntPtr h, IntPtr l)
        {
            try
            {
                if (!IsWindowVisible(h)) return true;
                var strip = Control.FromHandle(h) as ContextMenuStrip;
                if (strip != null) AddMenuItem(strip, "an open menu");
            }
            catch (Exception e) { Log("menu: " + e.Message); }
            return true;
        }

        // only a menu with BVE's own settings item ("設定...") gets ours, next to it
        private static void AddMenuItem(ContextMenuStrip strip, string where)
        {
            int at = -1;
            for (int i = 0; i < strip.Items.Count; i++)
            {
                if (strip.Items[i].Name == MenuTag) return;
                string text = strip.Items[i].Text ?? "";
                if (text.StartsWith("設定") || text.StartsWith("Setting", StringComparison.OrdinalIgnoreCase)) at = i;
            }
            if (at < 0) return;
            var item = new ToolStripMenuItem("BveLightUE の設定...") { Name = MenuTag, ShortcutKeyDisplayString = KeyText() };
            item.Click += delegate { ShowWindow(); };
            strip.Items.Insert(at + 1, item);
            Log("menu item added to the right-click menu (" + where + ")");
        }

        internal static void Log(string text)
        {
            if (logFailed) return;
            try { NativeLog(text); }
            catch { logFailed = true; }  // an older d3d9.dll without the export: no log
        }
    }
}
