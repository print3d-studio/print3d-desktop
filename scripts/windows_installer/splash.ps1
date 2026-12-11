# PRINT3D installer splash: a borderless dark window with the PRINT3D mark and a moving bar,
# shown while the installer copies files. Once the installer deletes the flag file it stays up
# until PRINT3D's window is showing (at most 90 s more; 10 minutes in all). The installer runs it hidden; if it fails, the install still runs.
param([string]$Image, [string]$Image2, [string]$Flag, [string]$Icon)

Add-Type -IgnoreWarnings -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @"
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public class P3DSplash : Form {
    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
    [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

    Image img;
    readonly Image img2;
    readonly float s;
    readonly DateTime start = DateTime.Now;
    readonly Timer timer = new Timer();
    DateTime released = DateTime.MinValue;
    DateTime lastLook = DateTime.MinValue;

    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);

    static bool AppShowing() {
        foreach (System.Diagnostics.Process p in System.Diagnostics.Process.GetProcessesByName("PRINT3D")) {
            try { if (p.MainWindowHandle != IntPtr.Zero && IsWindowVisible(p.MainWindowHandle)) return true; } catch { }
        }
        return false;
    }

    void Done() { timer.Stop(); Close(); }
    RectangleF track;

    public static void Run(string image, string image2, string flag, string icon) {
        try { SetProcessDPIAware(); } catch { }
        Application.EnableVisualStyles();
        Application.Run(new P3DSplash(image, image2, flag, icon));
    }

    P3DSplash(string image, string image2, string flag, string icon) {
        img = new Bitmap(new MemoryStream(File.ReadAllBytes(image)));  // not locked, so the installer can clean up
        try { if (File.Exists(image2)) img2 = new Bitmap(new MemoryStream(File.ReadAllBytes(image2))); } catch { }
        using (Graphics g = CreateGraphics()) s = g.DpiX / 96f;
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size((int)(520 * s), (int)(320 * s));
        BackColor = Color.FromArgb(13, 15, 17);
        Text = "PRINT3D";
        TopMost = true;
        DoubleBuffered = true;
        try { if (File.Exists(icon)) Icon = new Icon(icon); } catch { }
        track = new RectangleF(200 * s, 274 * s, 120 * s, 4 * s);
        timer.Interval = 16;
        timer.Tick += delegate {
            Invalidate(Rectangle.Inflate(Rectangle.Round(track), 2, 2));
            if ((DateTime.Now - start).TotalMinutes > 10) { Done(); return; }
            if (File.Exists(flag)) return;
            // Installed: stay up until PRINT3D's own window is on screen (at most 90 s more).
            // Files are in: "Opening PRINT3D" while it starts (it shows no loading window of its own).
            if (released == DateTime.MinValue) { released = DateTime.Now; if (img2 != null) { img = img2; Invalidate(); } }
            if ((DateTime.Now - lastLook).TotalMilliseconds < 250) return;
            lastLook = DateTime.Now;
            if (AppShowing() || (DateTime.Now - released).TotalSeconds > 90) Done();
        };
        timer.Start();
    }

    // A soft shadow, and rounded corners on Windows 11.
    protected override CreateParams CreateParams {
        get { CreateParams cp = base.CreateParams; cp.ClassStyle |= 0x20000; return cp; }
    }

    protected override void OnHandleCreated(EventArgs e) {
        base.OnHandleCreated(e);
        try { int round = 2; DwmSetWindowAttribute(Handle, 33, ref round, 4); } catch { }
    }

    static GraphicsPath Pill(RectangleF r) {
        GraphicsPath p = new GraphicsPath();
        float d = r.Height;
        p.AddArc(r.X, r.Y, d, d, 90, 180);
        p.AddArc(r.Right - d, r.Y, d, d, 270, 180);
        p.CloseFigure();
        return p;
    }

    protected override void OnPaint(PaintEventArgs e) {
        Graphics g = e.Graphics;
        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
        g.PixelOffsetMode = PixelOffsetMode.HighQuality;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.DrawImage(img, 0, 0, ClientSize.Width, ClientSize.Height);
        using (GraphicsPath p = Pill(track)) {
            using (SolidBrush b = new SolidBrush(Color.FromArgb(40, 44, 48))) g.FillPath(b, p);
            double t = (DateTime.Now - start).TotalSeconds % 1.4 / 1.4;
            float ease = (float)(t * t * (3 - 2 * t));
            float seg = 44 * s;
            float x = track.X - seg + (track.Width + seg) * ease;
            g.SetClip(p);
            using (SolidBrush b = new SolidBrush(Color.FromArgb(91, 227, 138)))
            using (GraphicsPath q = Pill(new RectangleF(x, track.Y, seg, track.Height)))
                g.FillPath(b, q);
            g.ResetClip();
        }
    }
}
"@

[P3DSplash]::Run($Image, $Image2, $Flag, $Icon)
