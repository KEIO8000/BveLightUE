// The heading window: a scenario without BveLightUE.Heading leaves the sun where the route's light is
// (docs/SUN.md). After such a load d3d9.dll has a question (BveLightUE_HeadingAsk, see publishHeadingAsk in
// src\BveLightUE\src\uelink_sun.cpp): this window asks the player for the direction the train faces at the
// start, writes it into the scenario's .bvelightue.ini - the scenario file itself is never changed - and
// hands it to d3d9.dll (BveLightUE_HeadingAnswer), which takes it over at once, while BVE runs.
// "Do not ask for this route" writes AskHeading = no next to the map instead.
// The window runs on a thread of its own, like the settings window (Entry.ShowWindow says why), and
// BVE never waits for it. No exception may reach BVE.
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace BveLightUESettings
{
    internal static class Heading
    {
        [DllImport("d3d9.dll", CharSet = CharSet.Unicode, EntryPoint = "BveLightUE_HeadingAsk")]
        private static extern uint NativeAsk(StringBuilder buf, int size);
        [DllImport("d3d9.dll", EntryPoint = "BveLightUE_HeadingAnswer")]
        private static extern void NativeAnswer(uint serial, int give, double deg);

        private static uint shown;      // the scenario load a window was opened for
        private static bool missing;    // an older d3d9.dll without the exports

        // The question d3d9.dll has now: the scenario load (0 = none) and its key=value lines.
        internal static uint Ask(out Dictionary<string, string> info)
        {
            info = new Dictionary<string, string>();
            if (missing) return 0;
            var sb = new StringBuilder(16384);
            uint serial;
            try { serial = NativeAsk(sb, sb.Capacity); }
            catch (EntryPointNotFoundException) { missing = true; return 0; }
            foreach (string line in sb.ToString().Split('\n'))
            {
                int eq = line.IndexOf('=');
                if (eq > 0) info[line.Substring(0, eq)] = line.Substring(eq + 1);
            }
            return serial;
        }

        internal static void Answer(uint serial, bool give, double deg)
        {
            try { NativeAnswer(serial, give ? 1 : 0, deg); }
            catch (Exception e) { Entry.Log("heading window: no answer to d3d9.dll: " + e.Message); }
        }

        // On BVE's UI thread, about once a second: opens the window for a new question.
        internal static void Check(Rectangle over)
        {
            try
            {
                Dictionary<string, string> info;
                uint serial = Ask(out info);
                if (serial == 0 || serial == shown) return;
                shown = serial;
                var t = new Thread(delegate()
                {
                    try
                    {
                        Application.ThreadException += delegate(object s, ThreadExceptionEventArgs e) { Entry.Log("heading window: " + e.Exception); };
                        Application.Run(new HeadingForm(serial, info, over));
                    }
                    catch (Exception e) { Entry.Log("heading window thread: " + e); }
                }) { IsBackground = true, Name = "BveLightUESettings heading" };
                t.SetApartmentState(ApartmentState.STA);
                t.Start();
                Entry.Log("heading window opened for scenario load " + serial + " (" + Get(info, "scenario") + ")");
            }
            catch (Exception e) { Entry.Log("heading window: " + e.Message); }
        }

        internal static string Get(Dictionary<string, string> info, string key)
        {
            string v;
            return info.TryGetValue(key, out v) ? v : "";
        }

        // Adds "key = value" to a BveLightUE settings file (a new one gets a comment line first). Only ASCII
        // is written, so that an existing file keeps whatever encoding it has (d3d9.dll reads UTF-8,
        // Shift-JIS and UTF-16; an appended ASCII line is the same in the first two). A UTF-16 file gets
        // the line in UTF-16. When the file's folder cannot be written to, BveLightUE's own fallback file is
        // used (d3d9.dll reads that one as well). Returns the file written, or null with the reason.
        internal static string AddSetting(string file, string fallback, string line, out string error)
        {
            error = null;
            foreach (string path in new[] { file, fallback })
            {
                if (string.IsNullOrEmpty(path)) continue;
                try
                {
                    if (path == fallback) Directory.CreateDirectory(Path.GetDirectoryName(path));
                    if (!File.Exists(path))
                    {
                        File.WriteAllText(path, "; BveLightUE settings for this scenario (docs/SUN.md), written by the heading window\r\n" + line + "\r\n",
                                          Encoding.ASCII);
                        return path;
                    }
                    byte[] old = File.ReadAllBytes(path);
                    bool utf16 = old.Length >= 2 && old[0] == 0xFF && old[1] == 0xFE;
                    bool newline = old.Length == 0 || old[old.Length - 1] == '\n' || (utf16 && old.Length >= 2 && old[old.Length - 2] == '\n');
                    string add = (newline ? "" : "\r\n") + line + "\r\n";
                    using (var f = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.Read))
                    {
                        byte[] b = (utf16 ? Encoding.Unicode : Encoding.ASCII).GetBytes(add);
                        f.Write(b, 0, b.Length);
                    }
                    return path;
                }
                catch (Exception e)
                {
                    error = (error == null ? "" : error + " / ") + path + ": " + e.Message;
                }
            }
            return null;
        }
    }

    // A compass rose: click or drag to set the direction (degrees clockwise from north).
    internal sealed class CompassControl : Control
    {
        private double deg;
        public event EventHandler Changed;

        public CompassControl()
        {
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
            Cursor = Cursors.Hand;
        }

        public double Degrees
        {
            get { return deg; }
            set
            {
                double v = ((value % 360) + 360) % 360;
                if (v == deg) return;
                deg = v;
                Invalidate();
            }
        }

        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); Pick(e); }
        protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); if (e.Button == MouseButtons.Left) Pick(e); }

        private void Pick(MouseEventArgs e)
        {
            double dx = e.X - Width / 2.0, dy = e.Y - Height / 2.0;
            if (dx * dx + dy * dy < 9) return;
            Degrees = Math.Round(Math.Atan2(dx, -dy) * 180 / Math.PI);
            if (Changed != null) Changed(this, EventArgs.Empty);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            float cx = Width / 2f, cy = Height / 2f, r = Math.Min(Width, Height) / 2f - 18;
            using (var pen = new Pen(SystemColors.ControlDark, 1.5f))
                g.DrawEllipse(pen, cx - r, cy - r, 2 * r, 2 * r);
            for (int a = 0; a < 360; a += 30)
            {
                double t = a * Math.PI / 180;
                float l = a % 90 == 0 ? 10 : 5;
                g.DrawLine(SystemPens.ControlDark, cx + (float)Math.Sin(t) * (r - l), cy - (float)Math.Cos(t) * (r - l),
                           cx + (float)Math.Sin(t) * r, cy - (float)Math.Cos(t) * r);
            }
            string[] names = { "北", "東", "南", "西" };
            for (int i = 0; i < 4; i++)
            {
                double t = i * Math.PI / 2;
                SizeF sz = g.MeasureString(names[i], Font);
                g.DrawString(names[i], Font, i == 0 ? Brushes.Firebrick : SystemBrushes.ControlText,
                             cx + (float)Math.Sin(t) * (r + 10) - sz.Width / 2, cy - (float)Math.Cos(t) * (r + 10) - sz.Height / 2);
            }
            // the train's direction: an arrow from the centre
            double d = deg * Math.PI / 180;
            float tx = cx + (float)Math.Sin(d) * (r - 4), ty = cy - (float)Math.Cos(d) * (r - 4);
            using (var pen = new Pen(Color.RoyalBlue, 3f) { CustomEndCap = new AdjustableArrowCap(4, 5) })
                g.DrawLine(pen, cx, cy, tx, ty);
            g.FillEllipse(Brushes.RoyalBlue, cx - 3, cy - 3, 6, 6);
        }
    }

    internal sealed class HeadingForm : Form
    {
        private readonly uint serial;
        private readonly Dictionary<string, string> info;
        private readonly CompassControl compass;
        private readonly NumericUpDown number;
        private readonly System.Windows.Forms.Timer watch;
        private bool answered;

        public HeadingForm(uint serial, Dictionary<string, string> info, Rectangle over)
        {
            this.serial = serial;
            this.info = info;
            Text = "BveLightUE - 出発駅の方角";
            Font = new Font("Yu Gothic UI", 9f);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = MinimizeBox = false;
            ShowInTaskbar = true;
            TopMost = true;  // BVE may cover the whole screen (borderless)
            AutoScaleMode = AutoScaleMode.Dpi;
            ClientSize = new Size(520, 400);

            string scenario = Heading.Get(info, "scenario"), title = Heading.Get(info, "title"), station = Heading.Get(info, "station");
            string name = scenario.Length > 0 ? Path.GetFileName(scenario) : Path.GetFileName(Heading.Get(info, "map"));
            var intro = new Label
            {
                Location = new Point(12, 10), Size = new Size(496, 52),
                Text = "このシナリオには、出発駅で列車が向いている方角（Heading）が書かれていません。" +
                       "方角を入れると、時刻に合わせて太陽が動きます。入れない場合は、路線の光の向きのままです。"
            };
            var what = new Label
            {
                Location = new Point(12, 64), Size = new Size(496, 40), AutoEllipsis = true,
                Text = "シナリオ: " + (title.Length > 0 ? title + "（" + name + "）" : name) + (station.Length > 0 ? "\n出発駅: " + station : "")
            };
            compass = new CompassControl { Location = new Point(12, 108), Size = new Size(190, 190) };
            number = new NumericUpDown { Location = new Point(220, 130), Width = 80, Minimum = -1, Maximum = 360, DecimalPlaces = 0, Increment = 1 };
            var unit = new Label { Location = new Point(306, 133), AutoSize = true, Text = "度" };
            var scale = new Label { Location = new Point(220, 162), Size = new Size(288, 20), Text = "北 = 0、東 = 90、南 = 180、西 = 270" };
            var hint = new Label
            {
                Location = new Point(220, 188), Size = new Size(288, 110),
                Text = "地図で出発駅のホームを見て、列車が進む向きを真北から時計回りに測ります。円をクリックしても選べます。" +
                       "厳密でなくて構いません（10° ずれても、太陽が 10° ずれるだけです）。"
            };
            var where = new Label
            {
                Location = new Point(12, 306), Size = new Size(496, 36), AutoEllipsis = true, ForeColor = SystemColors.GrayText,
                Text = "保存先: " + Heading.Get(info, "file") + "\n（シナリオのファイルそのものは変えません）"
            };
            var save = new Button { Text = "保存して使う", Location = new Point(12, 352), Size = new Size(130, 32) };
            var later = new Button { Text = "今回は使わない", Location = new Point(150, 352), Size = new Size(130, 32) };
            var never = new Button { Text = "この路線では聞かない", Location = new Point(288, 352), Size = new Size(160, 32) };
            save.Click += delegate { Save(); };
            later.Click += delegate { Finish(false, 0, "not now"); };
            never.Click += delegate { Never(); };
            compass.Changed += delegate { number.Value = (decimal)compass.Degrees; };
            number.ValueChanged += delegate
            {
                // wraps around: 360 is 0, -1 is 359
                if (number.Value >= 360) { number.Value = 0; return; }
                if (number.Value < 0) { number.Value = 359; return; }
                compass.Degrees = (double)number.Value;
            };
            Controls.AddRange(new Control[] { intro, what, compass, number, unit, scale, hint, where, save, later, never });
            AcceptButton = save;
            CancelButton = later;

            StartPosition = FormStartPosition.Manual;
            Rectangle screen = over.Width > 0 ? Screen.FromRectangle(over).WorkingArea : Screen.PrimaryScreen.WorkingArea;
            Rectangle centre = over.Width > 0 ? over : screen;
            Location = new Point(Math.Max(screen.Left, centre.Left + (centre.Width - Width) / 2), Math.Max(screen.Top, centre.Top + (centre.Height - Height) / 2));

            // another scenario loaded, or [Sun] AskHeading turned off: the question is gone, so is the window
            watch = new System.Windows.Forms.Timer { Interval = 1000 };
            watch.Tick += delegate
            {
                Dictionary<string, string> now;
                if (Heading.Ask(out now) != serial && !answered)
                {
                    answered = true;
                    Entry.Log("heading window: the question for scenario load " + serial + " is gone - closed");
                    Close();
                }
            };
            watch.Start();
        }

        protected override void OnShown(EventArgs e)
        {
            base.OnShown(e);
            Activate();
            number.Select();
        }

        protected override void OnFormClosed(FormClosedEventArgs e)
        {
            watch.Stop();
            Finish(false, 0, "closed", false);  // the close box: not now
            base.OnFormClosed(e);
            Application.ExitThread();
        }

        private void Save()
        {
            double deg = (double)number.Value;
            string error;
            string line = "Heading = " + deg.ToString("0.#", CultureInfo.InvariantCulture);
            string file = Heading.AddSetting(Heading.Get(info, "file"), Heading.Get(info, "fallback"), line, out error);
            if (file == null)
            {
                Entry.Log("heading window: cannot write the heading: " + error);
                MessageBox.Show(this, "方角を保存できませんでした。今回の走行だけ使います。\n" + error, "BveLightUE", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
            else Entry.Log("heading window: " + line + " written to " + file);
            Finish(true, deg, "heading " + deg.ToString(CultureInfo.InvariantCulture));
        }

        private void Never()
        {
            string error;
            string file = Heading.AddSetting(Heading.Get(info, "route"), Heading.Get(info, "fallback"), "AskHeading = no", out error);
            if (file == null)
            {
                Entry.Log("heading window: cannot write AskHeading = no: " + error);
                MessageBox.Show(this, "設定を保存できませんでした。\n" + error, "BveLightUE", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
            else Entry.Log("heading window: AskHeading = no written to " + file);
            Finish(false, 0, "never for this route");
        }

        private void Finish(bool give, double deg, string what, bool close = true)
        {
            if (answered) return;
            answered = true;
            Heading.Answer(serial, give, deg);
            Entry.Log("heading window: answered for scenario load " + serial + ": " + what);
            if (close) Close();
        }
    }
}
