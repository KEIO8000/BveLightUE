// Borderless window mode ([Render] Borderless / BorderlessKey): BVE's main window loses its caption and
// frame and covers the whole monitor it is on (the monitor's full rectangle, so the task bar is covered
// too); switching back restores the old border, size and position. It is done through the window's own
// WinForms properties (FormBorderStyle, Bounds, WindowState): changing the Win32 style behind WinForms'
// back made BVE reset its device in an endless loop, because WinForms still believed in the old frame.
using System;
using System.Drawing;
using System.Windows.Forms;

namespace BveLightUESettings
{
    internal static class Borderless
    {
        public const string DefaultKey = "Ctrl+Shift+F11";
        public static int Vk;
        public static bool Ctrl, Shift, Alt;

        private static bool want, on, wasDown;
        private static Form target;
        private static FormBorderStyle savedStyle;
        private static FormWindowState savedState;
        private static Rectangle savedBounds;
        private static int lastCheck;
        private static string lastStartOn, lastKey;  // as read from bvelightue.ini last time

        public static void Init(string startOn, string key)
        {
            lastStartOn = startOn == null ? "" : startOn.Trim();
            lastKey = key ?? DefaultKey;
            want = lastStartOn == "1";
            if (!KeyNames.ParseHotkey(key ?? DefaultKey, out Vk, out Ctrl, out Shift, out Alt))
                KeyNames.ParseHotkey(DefaultKey, out Vk, out Ctrl, out Shift, out Alt);
            Entry.Log("borderless: key " + (Ctrl ? "Ctrl+" : "") + (Shift ? "Shift+" : "") + (Alt ? "Alt+" : "") + KeyNames.Name(Vk) +
                      (want ? ", on at the start" : ""));
        }

        // bvelightue.ini changed while BVE runs: a new key at once; [Render] Borderless acts like the key
        // when its value changes (the window goes borderless or back)
        public static void Reconfigure(string startOn, string key)
        {
            string s = startOn == null ? "" : startOn.Trim();
            string k = key ?? DefaultKey;
            if (k != lastKey)
            {
                lastKey = k;
                if (!KeyNames.ParseHotkey(k, out Vk, out Ctrl, out Shift, out Alt))
                    KeyNames.ParseHotkey(DefaultKey, out Vk, out Ctrl, out Shift, out Alt);
                Entry.Log("borderless: key now " + (Ctrl ? "Ctrl+" : "") + (Shift ? "Shift+" : "") + (Alt ? "Alt+" : "") + KeyNames.Name(Vk));
            }
            if (s != lastStartOn)
            {
                lastStartOn = s;
                want = s == "1";
                Entry.Log("borderless: [Render] Borderless=" + s + " - switching " + (want ? "on" : "off"));
                Entry.Later(Apply);
            }
        }

        // called about ten times a second on BVE's UI thread (possibly from inside Present: changes go through Later)
        public static void Check(bool keyDown)
        {
            if (keyDown && !wasDown)
            {
                want = !on;
                Entry.Later(Apply);
            }
            wasDown = keyDown;
            if (unchecked(Environment.TickCount - lastCheck) < 1000) return;
            lastCheck = Environment.TickCount;
            if (want && !on && Entry.MainForm() != null) Entry.Later(Apply);  // [Render] Borderless=1 at the start
            else if (want && on && target != null && !target.IsDisposed)
            {
                // BVE may size its window again (loading a scenario, its own settings): cover the monitor again
                Rectangle m = Screen.FromControl(target).Bounds;
                if (target.WindowState != FormWindowState.Minimized && (target.FormBorderStyle != FormBorderStyle.None || target.Bounds != m))
                {
                    Entry.Log("borderless: the window was changed to " + target.Bounds + " - covering the monitor again");
                    Entry.Later(Cover);
                }
            }
        }

        private static void Cover()
        {
            if (target == null || target.IsDisposed) return;
            if (target.WindowState != FormWindowState.Normal) target.WindowState = FormWindowState.Normal;
            target.FormBorderStyle = FormBorderStyle.None;
            target.Bounds = Screen.FromControl(target).Bounds;
        }

        private static void Apply()
        {
            if (want == on) return;
            if (want)
            {
                Form f = Entry.MainForm();
                if (f == null) return;
                target = f;
                savedStyle = f.FormBorderStyle;
                savedState = f.WindowState;
                savedBounds = f.WindowState == FormWindowState.Normal ? f.Bounds : f.RestoreBounds;
                Cover();
                f.Activate();
                on = true;
                Entry.Log("borderless: on, " + f.Bounds + " (was " + savedBounds + ", " + savedStyle + ", " + savedState + ")");
            }
            else
            {
                if (target != null && !target.IsDisposed)
                {
                    target.FormBorderStyle = savedStyle;
                    target.Bounds = savedBounds;
                    if (savedState == FormWindowState.Maximized) target.WindowState = savedState;
                    Entry.Log("borderless: off, " + target.Bounds);
                }
                on = false;
                target = null;
            }
        }
    }
}
