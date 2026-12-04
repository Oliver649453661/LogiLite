using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Shapes;

namespace LogiLite
{
    /// <summary>
    /// Hand-crafted dual-layer SF-Symbols-inspired vector icons on a crisp 24x24 geometric grid.
    /// Every stroke uses uniform optical weight with round caps/joins for razor-sharp HiDPI rendering.
    /// </summary>
    public static class AppleIcons
    {
        private static Viewbox Wrap(Canvas c, double size)
        {
            c.Width = 24;
            c.Height = 24;
            return new Viewbox
            {
                Width = size,
                Height = size,
                Stretch = Stretch.Uniform,
                Child = c,
                SnapsToDevicePixels = true
            };
        }

        private static Path Stroke(string geom, Brush stroke, double thickness = 1.85)
        {
            return new Path
            {
                Data = Geometry.Parse(geom),
                Stroke = stroke,
                StrokeThickness = thickness,
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round,
                StrokeLineJoin = PenLineJoin.Round,
                Fill = Brushes.Transparent
            };
        }

        private static Path Fill(string geom, Brush fill, double opacity = 1.0)
        {
            return new Path
            {
                Data = Geometry.Parse(geom),
                Fill = fill,
                Opacity = opacity
            };
        }

        /// <summary>Sculpted GPW2 / ergonomic wireless mouse silhouette (dual-layer).</summary>
        public static UIElement MouseHero(Brush primary, double size = 24)
        {
            var c = new Canvas();
            // Soft tinted body fill
            c.Children.Add(Fill("M 12,2.4 C 7.9,2.4 5.4,5.2 5.4,9.2 L 5.4,15.0 C 5.4,19.1 8.1,21.8 12,21.8 C 15.9,21.8 18.6,19.1 18.6,15.0 L 18.6,9.2 C 18.6,5.2 16.1,2.4 12,2.4 Z", primary, 0.14));
            // Outer sculpted shell
            c.Children.Add(Stroke("M 12,2.4 C 7.9,2.4 5.4,5.2 5.4,9.2 L 5.4,15.0 C 5.4,19.1 8.1,21.8 12,21.8 C 15.9,21.8 18.6,19.1 18.6,15.0 L 18.6,9.2 C 18.6,5.2 16.1,2.4 12,2.4 Z", primary, 1.75));
            // Subtle top button divider hairline
            var split = Stroke("M 12,2.6 L 12,6.2", primary, 1.25);
            split.Opacity = 0.45;
            c.Children.Add(split);
            // Floating scroll wheel pill
            c.Children.Add(Fill("M 10.9,6.8 C 10.9,6.2 11.4,5.7 12,5.7 C 12.6,5.7 13.1,6.2 13.1,6.8 L 13.1,10.0 C 13.1,10.6 12.6,11.1 12,11.1 C 11.4,11.1 10.9,10.6 10.9,10.0 Z", primary, 0.95));
            return Wrap(c, size);
        }

        /// <summary>Wireless LIGHTSPEED signal waves (concentric arcs + core dot).</summary>
        public static UIElement Wireless(Brush primary, double size = 14)
        {
            var c = new Canvas();
            c.Children.Add(Stroke("M 3.2,9.2 C 8.0,4.6 16.0,4.6 20.8,9.2", primary, 1.9));
            c.Children.Add(Stroke("M 6.4,12.8 C 9.5,9.8 14.5,9.8 17.6,12.8", primary, 1.9));
            c.Children.Add(Stroke("M 9.4,16.1 C 10.8,14.7 13.2,14.7 14.6,16.1", primary, 1.9));
            c.Children.Add(Fill("M 10.7,19.2 A 1.3,1.3 0 1 0 13.3,19.2 A 1.3,1.3 0 1 0 10.7,19.2 Z", primary, 1.0));
            return Wrap(c, size);
        }

        /// <summary>USB wired plug icon.</summary>
        public static UIElement WiredUsb(Brush primary, double size = 14)
        {
            var c = new Canvas();
            c.Children.Add(Fill("M 7.5,7.5 L 16.5,7.5 L 16.5,13.5 C 16.5,15.4 15.0,17.0 13.0,17.0 L 11.0,17.0 C 9.0,17.0 7.5,15.4 7.5,13.5 Z", primary, 0.16));
            c.Children.Add(Stroke("M 9.2,3.5 L 9.2,7.5 M 14.8,3.5 L 14.8,7.5", primary, 1.85));
            c.Children.Add(Stroke("M 7.2,7.5 L 16.8,7.5 L 16.8,13.2 C 16.8,15.4 15.0,17.2 12.8,17.2 L 11.2,17.2 C 9.0,17.2 7.2,15.4 7.2,13.2 Z", primary, 1.8));
            c.Children.Add(Stroke("M 12,17.2 L 12,21.2", primary, 1.85));
            return Wrap(c, size);
        }

        /// <summary>Sleep / offline crescent moon (exact two-arc Apple SF geometry).</summary>
        public static UIElement SleepMoon(Brush primary, double size = 14)
        {
            const string moonPath = "M 12.2,4.2 A 7.8,7.8 0 1 0 19.8,11.8 A 6.2,6.2 0 0 1 12.2,4.2 Z";
            var c = new Canvas();
            c.Children.Add(Fill(moonPath, primary, 0.18));
            c.Children.Add(Stroke(moonPath, primary, 1.8));
            return Wrap(c, size);
        }

        /// <summary>SF-style circular refresh arrow.</summary>
        public static UIElement Refresh(Brush primary, double size = 14)
        {
            var c = new Canvas();
            c.Children.Add(Stroke("M 19.2,8.4 A 7.8,7.8 0 1 0 19.6,14.6", primary, 1.9));
            c.Children.Add(Stroke("M 19.6,4.0 L 19.6,8.8 L 14.8,8.8", primary, 1.9));
            return Wrap(c, size);
        }

        /// <summary>Precision optical DPI sensor reticle (dual-layer target).</summary>
        public static UIElement DpiReticle(Brush primary, double size = 18)
        {
            var c = new Canvas();
            c.Children.Add(Fill("M 5.6,12 A 6.4,6.4 0 1 0 18.4,12 A 6.4,6.4 0 1 0 5.6,12 Z", primary, 0.14));
            c.Children.Add(Stroke("M 5.6,12 A 6.4,6.4 0 1 0 18.4,12 A 6.4,6.4 0 1 0 5.6,12 Z", primary, 1.75));
            c.Children.Add(Stroke("M 12,2.6 L 12,6.0 M 12,18.0 L 12,21.4 M 2.6,12 L 6.0,12 M 18.0,12 L 21.4,12", primary, 1.8));
            c.Children.Add(Fill("M 10.3,12 A 1.7,1.7 0 1 0 13.7,12 A 1.7,1.7 0 1 0 10.3,12 Z", primary, 1.0));
            return Wrap(c, size);
        }

        /// <summary>Fine-tune precision dial / slider icon.</summary>
        public static UIElement FineTune(Brush primary, double size = 15)
        {
            var c = new Canvas();
            c.Children.Add(Stroke("M 3.5,7.5 L 20.5,7.5 M 3.5,16.5 L 20.5,16.5", primary, 1.75));
            c.Children.Add(Fill("M 7.3,7.5 A 2.2,2.2 0 1 0 11.7,7.5 A 2.2,2.2 0 1 0 7.3,7.5 Z", primary, 1.0));
            c.Children.Add(Fill("M 13.3,16.5 A 2.2,2.2 0 1 0 17.7,16.5 A 2.2,2.2 0 1 0 13.3,16.5 Z", primary, 1.0));
            return Wrap(c, size);
        }

        /// <summary>Crisp checkmark (apply / confirm).</summary>
        public static UIElement Check(Brush primary, double size = 14)
        {
            var c = new Canvas();
            c.Children.Add(Stroke("M 5.0,12.6 L 9.8,17.4 L 19.2,7.2", primary, 2.25));
            return Wrap(c, size);
        }

        /// <summary>Crisp X close / cancel mark.</summary>
        public static UIElement Cross(Brush primary, double size = 13)
        {
            var c = new Canvas();
            c.Children.Add(Stroke("M 6.5,6.5 L 17.5,17.5 M 17.5,6.5 L 6.5,17.5", primary, 2.1));
            return Wrap(c, size);
        }

        /// <summary>Bookmark / pin preset to current DPI slot (dual-layer).</summary>
        public static UIElement SavePreset(Brush primary, double size = 15)
        {
            var c = new Canvas();
            c.Children.Add(Fill("M 6.5,4.2 C 6.5,3.4 7.2,2.8 8.0,2.8 L 16.0,2.8 C 16.8,2.8 17.5,3.4 17.5,4.2 L 17.5,20.6 L 12.0,16.4 L 6.5,20.6 Z", primary, 0.16));
            c.Children.Add(Stroke("M 6.5,4.4 C 6.5,3.5 7.2,2.8 8.1,2.8 L 15.9,2.8 C 16.8,2.8 17.5,3.5 17.5,4.4 L 17.5,20.4 L 12.0,16.4 L 6.5,20.4 Z", primary, 1.8));
            return Wrap(c, size);
        }

        /// <summary>High-frequency polling rate pulse waveform (dual-layer).</summary>
        public static UIElement PollingPulse(Brush primary, double size = 18)
        {
            var c = new Canvas();
            c.Children.Add(Fill("M 3.0,12 A 9.0,9.0 0 1 0 21.0,12 A 9.0,9.0 0 1 0 3.0,12 Z", primary, 0.12));
            c.Children.Add(Stroke("M 3.2,12.5 L 7.0,12.5 L 9.4,6.4 L 13.0,17.8 L 15.6,10.2 L 17.4,12.5 L 20.8,12.5", primary, 1.9));
            return Wrap(c, size);
        }

        /// <summary>Hardware onboard memory microchip (dual-layer IC package + pins).</summary>
        public static UIElement Microchip(Brush primary, double size = 18)
        {
            var c = new Canvas();
            // Outer IC package
            c.Children.Add(Fill("M 6.5,6.5 L 17.5,6.5 L 17.5,17.5 L 6.5,17.5 Z", primary, 0.15));
            c.Children.Add(Stroke("M 8.2,6.2 L 15.8,6.2 C 16.9,6.2 17.8,7.1 17.8,8.2 L 17.8,15.8 C 17.8,16.9 16.9,17.8 15.8,17.8 L 8.2,17.8 C 7.1,17.8 6.2,16.9 6.2,15.8 L 6.2,8.2 C 6.2,7.1 7.1,6.2 8.2,6.2 Z", primary, 1.75));
            // Inner silicon die
            c.Children.Add(Fill("M 9.8,9.8 L 14.2,9.8 L 14.2,14.2 L 9.8,14.2 Z", primary, 0.72));
            // 8 symmetric IC pins
            c.Children.Add(Stroke("M 9.6,3.0 L 9.6,6.0 M 14.4,3.0 L 14.4,6.0 M 9.6,18.0 L 9.6,21.0 M 14.4,18.0 L 14.4,21.0 M 3.0,9.6 L 6.0,9.6 M 3.0,14.4 L 6.0,14.4 M 18.0,9.6 L 21.0,9.6 M 18.0,14.4 L 21.0,14.4", primary, 1.7));
            return Wrap(c, size);
        }

        /// <summary>Host PC display icon (for Host Software mode segment).</summary>
        public static UIElement HostDisplay(Brush primary, double size = 16)
        {
            var c = new Canvas();
            c.Children.Add(Fill("M 3.6,5.0 L 20.4,5.0 L 20.4,15.6 L 3.6,15.6 Z", primary, 0.14));
            c.Children.Add(Stroke("M 5.2,4.6 L 18.8,4.6 C 19.8,4.6 20.6,5.4 20.6,6.4 L 20.6,14.2 C 20.6,15.2 19.8,16.0 18.8,16.0 L 5.2,16.0 C 4.2,16.0 3.4,15.2 3.4,14.2 L 3.4,6.4 C 3.4,5.4 4.2,4.6 5.2,4.6 Z", primary, 1.75));
            c.Children.Add(Stroke("M 12,16.2 L 12,19.4 M 8.4,19.6 L 15.6,19.6", primary, 1.8));
            return Wrap(c, size);
        }

        /// <summary>Write / flash profile into hardware memory icon (download arrow into tray).</summary>
        public static UIElement FlashToChip(Brush primary, double size = 16)
        {
            var c = new Canvas();
            c.Children.Add(Fill("M 4.4,14.5 L 19.6,14.5 L 19.6,19.4 L 4.4,19.4 Z", primary, 0.16));
            c.Children.Add(Stroke("M 12,3.4 L 12,14.2 M 8.0,10.6 L 12,14.6 L 16.0,10.6", primary, 1.95));
            c.Children.Add(Stroke("M 4.4,15.2 L 4.4,18.0 C 4.4,19.1 5.3,20.0 6.4,20.0 L 17.6,20.0 C 18.7,20.0 19.6,19.1 19.6,18.0 L 19.6,15.2", primary, 1.85));
            return Wrap(c, size);
        }

        /// <summary>Auto-start at login icon (minimalist launch bolt / play-on-boot glyph).</summary>
        public static UIElement AutoStart(Brush primary, double size = 15)
        {
            var c = new Canvas();
            c.Children.Add(Stroke("M 12,3.4 L 12,11.4", primary, 1.95));
            c.Children.Add(Stroke("M 7.2,6.4 A 7.4,7.4 0 1 0 16.8,6.4", primary, 1.85));
            return Wrap(c, size);
        }

        /// <summary>Sun icon (switch to Light mode).</summary>
        public static UIElement Sun(Brush primary, double size = 15)
        {
            var c = new Canvas();
            c.Children.Add(Fill("M 7.8,12 A 4.2,4.2 0 1 0 16.2,12 A 4.2,4.2 0 1 0 7.8,12 Z", primary, 0.22));
            c.Children.Add(Stroke("M 7.8,12 A 4.2,4.2 0 1 0 16.2,12 A 4.2,4.2 0 1 0 7.8,12 Z", primary, 1.75));
            c.Children.Add(Stroke("M 12,2.6 L 12,4.8 M 12,19.2 L 12,21.4 M 2.6,12 L 4.8,12 M 19.2,12 L 21.4,12 M 5.4,5.4 L 6.9,6.9 M 17.1,17.1 L 18.6,18.6 M 18.6,5.4 L 17.1,6.9 M 6.9,17.1 L 5.4,18.6", primary, 1.75));
            return Wrap(c, size);
        }

        /// <summary>Moon icon (switch to Dark mode).</summary>
        public static UIElement Moon(Brush primary, double size = 14)
        {
            return SleepMoon(primary, size);
        }

        /// <summary>Exit / quit icon (minimalist door + outward arrow).</summary>
        public static UIElement Quit(Brush primary, double size = 15)
        {
            var c = new Canvas();
            c.Children.Add(Stroke("M 10.6,4.2 L 6.6,4.2 C 5.4,4.2 4.4,5.2 4.4,6.4 L 4.4,17.6 C 4.4,18.8 5.4,19.8 6.6,19.8 L 10.6,19.8", primary, 1.8));
            c.Children.Add(Stroke("M 10.2,12 L 20.0,12 M 16.4,8.2 L 20.2,12 L 16.4,15.8", primary, 1.85));
            return Wrap(c, size);
        }
    }
}
