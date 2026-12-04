using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;

namespace LogiLite
{
    /// <summary>
    /// Renders a large, razor-sharp Apple macOS menu-bar style horizontal battery icon
    /// sized to fill the Windows system tray slot cleanly at any DPI (100%–200%).
    /// Pure monochrome ink matching the taskbar theme — no digits, no green border box.
    /// </summary>
    public static class TrayIconRenderer
    {
        private const int SM_CXSMICON = 49;

        [DllImport("user32.dll", SetLastError = true)]
        private static extern bool DestroyIcon(IntPtr hIcon);

        [DllImport("user32.dll")]
        private static extern int GetSystemMetrics(int nIndex);

        public static Bitmap RenderBatteryBitmap(MouseSnapshot snap, int lowThreshold, int sizePx, bool lightTaskbar)
        {
            var bmp = new Bitmap(sizePx, sizePx, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
            using (var g = Graphics.FromImage(bmp))
            {
                g.SmoothingMode = SmoothingMode.HighQuality;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                g.Clear(Color.Transparent);

                // Scale factor relative to 24px reference grid (150% DPI native tray icon size)
                float s = sizePx / 24f;

                Color ink = lightTaskbar ? Color.FromArgb(245, 29, 29, 31) : Color.FromArgb(245, 245, 245, 247);
                Color mutedInk = lightTaskbar ? Color.FromArgb(140, 29, 29, 31) : Color.FromArgb(145, 245, 245, 247);
                Color lowRed = Color.FromArgb(255, 255, 59, 48);
                Color chargeAccent = lightTaskbar ? Color.FromArgb(255, 0, 122, 255) : Color.FromArgb(255, 45, 148, 255);

                bool connected = snap != null && snap.Connected && snap.HasBattery;
                bool charging = connected && (snap.ChargingState == ChargingState.Recharging
                                           || snap.ChargingState == ChargingState.SlowCharging
                                           || snap.ChargingState == ChargingState.AlmostFull);
                int pct = connected ? Math.Max(0, Math.Min(100, snap.BatteryPercent)) : 0;
                bool isLow = connected && !charging && pct <= lowThreshold;

                Color frameColor = connected ? ink : mutedInk;
                Color fillColor = !connected ? Color.Transparent
                                : charging ? chargeAccent
                                : isLow ? lowRed
                                : ink;

                // Maximize battery footprint across the 24x24 tray slot:
                // Body spans x=[0.8 .. 20.8] (width 20.0), y=[4.2 .. 19.8] (height 15.6 -> chunky & legible!)
                // Positive terminal nub spans x=[21.6 .. 23.5], y=[8.6 .. 15.4]
                float strokeW = Math.Max(1.45f, 1.7f * s);
                RectangleF bodyRect = new RectangleF(0.8f * s, 4.2f * s, 19.9f * s, 15.6f * s);
                float bodyRadius = 3.4f * s;

                // Subtle translucent interior cavity so empty battery portion stays clearly legible
                using (GraphicsPath bodyPath = RoundedRect(bodyRect, bodyRadius))
                {
                    Color cavityTint = lightTaskbar ? Color.FromArgb(18, 0, 0, 0) : Color.FromArgb(26, 255, 255, 255);
                    using (var cavityBrush = new SolidBrush(cavityTint))
                        g.FillPath(cavityBrush, bodyPath);

                    // Crisp outer battery chassis outline
                    using (var pen = new Pen(frameColor, strokeW))
                        g.DrawPath(pen, bodyPath);
                }

                // Rounded positive terminal nub on the right edge
                RectangleF nubRect = new RectangleF(21.6f * s, 8.6f * s, 1.9f * s, 6.8f * s);
                using (GraphicsPath nubPath = RightRoundedRect(nubRect, 1.0f * s))
                using (var nubBrush = new SolidBrush(frameColor))
                {
                    g.FillPath(nubBrush, nubPath);
                }

                // Proportional inner charge bar (inset cleanly from chassis stroke)
                if (connected && pct > 0)
                {
                    float inset = 2.6f * s;
                    float maxFillW = bodyRect.Width - inset * 2f;
                    float fillH = bodyRect.Height - inset * 2f;
                    float fillW = Math.Max(2.2f * s, maxFillW * (pct / 100f));
                    RectangleF fillRect = new RectangleF(bodyRect.X + inset, bodyRect.Y + inset, fillW, fillH);
                    float fillRadius = Math.Min(1.6f * s, fillW / 2f);

                    using (GraphicsPath fillPath = RoundedRect(fillRect, fillRadius))
                    using (var fillBrush = new SolidBrush(fillColor))
                    {
                        g.FillPath(fillBrush, fillPath);
                    }
                }

                // When charging, draw a crisp miniature lightning bolt with theme-safe contrast
                if (charging)
                {
                    PointF[] bolt = new PointF[]
                    {
                        new PointF(11.6f * s, 6.2f * s),
                        new PointF(7.8f * s, 12.2f * s),
                        new PointF(10.6f * s, 12.2f * s),
                        new PointF(9.9f * s, 17.8f * s),
                        new PointF(13.8f * s, 11.6f * s),
                        new PointF(11.0f * s, 11.6f * s)
                    };
                    Color boltFill = lightTaskbar ? Color.FromArgb(250, 29, 29, 31) : Color.White;
                    Color boltHalo = lightTaskbar ? Color.FromArgb(220, 245, 245, 247) : Color.FromArgb(220, 24, 24, 28);
                    using (var haloPen = new Pen(boltHalo, 1.6f * s) { LineJoin = LineJoin.Round })
                    using (var boltBrush = new SolidBrush(boltFill))
                    {
                        g.DrawPolygon(haloPen, bolt);
                        g.FillPolygon(boltBrush, bolt);
                    }
                }
                else if (!connected)
                {
                    // Subtle clean diagonal slash for sleep / disconnected state
                    using (var slashPen = new Pen(mutedInk, 1.5f * s) { StartCap = LineCap.Round, EndCap = LineCap.Round })
                    {
                        g.DrawLine(slashPen, 6.2f * s, 16.0f * s, 15.4f * s, 8.0f * s);
                    }
                }
            }
            return bmp;
        }

        public static Icon CreateBatteryIcon(MouseSnapshot snap, int lowThreshold)
        {
            bool lightTaskbar = AppConfig.IsWindowsLightTheme("SystemUsesLightTheme");
            // Render at exact Windows small-icon pixel metric (24px at 150% DPI, 32px at 200%, 16px at 100%)
            // clamped to at least 24px for crispness
            int metric = GetSystemMetrics(SM_CXSMICON);
            int sizePx = metric >= 24 ? metric : 24;

            using (Bitmap bmp = RenderBatteryBitmap(snap, lowThreshold, sizePx, lightTaskbar))
            {
                IntPtr hIcon = bmp.GetHicon();
                try
                {
                    return (Icon)Icon.FromHandle(hIcon).Clone();
                }
                finally
                {
                    DestroyIcon(hIcon);
                }
            }
        }

        private static GraphicsPath RoundedRect(RectangleF bounds, float radius)
        {
            float d = Math.Min(radius * 2f, Math.Min(bounds.Width, bounds.Height));
            var path = new GraphicsPath();
            if (d <= 0.1f)
            {
                path.AddRectangle(bounds);
                return path;
            }
            path.AddArc(bounds.X, bounds.Y, d, d, 180, 90);
            path.AddArc(bounds.Right - d, bounds.Y, d, d, 270, 90);
            path.AddArc(bounds.Right - d, bounds.Bottom - d, d, d, 0, 90);
            path.AddArc(bounds.X, bounds.Bottom - d, d, d, 90, 90);
            path.CloseFigure();
            return path;
        }

        private static GraphicsPath RightRoundedRect(RectangleF bounds, float radius)
        {
            float d = Math.Min(radius * 2f, Math.Min(bounds.Width * 2f, bounds.Height));
            var path = new GraphicsPath();
            path.AddLine(bounds.X, bounds.Y, bounds.Right - d / 2f, bounds.Y);
            path.AddArc(bounds.Right - d, bounds.Y, d, d, 270, 90);
            path.AddArc(bounds.Right - d, bounds.Bottom - d, d, d, 0, 90);
            path.AddLine(bounds.Right - d / 2f, bounds.Bottom, bounds.X, bounds.Bottom);
            path.CloseFigure();
            return path;
        }
    }
}
