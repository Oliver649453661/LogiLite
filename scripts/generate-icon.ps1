# Generates Che-family PC Hardware Driver multi-resolution CheCore.ico (16..256 px) and CheCore.png (512 px)
# Design: Liquid frosted-glass squircle + machined obsidian IC chip with 12 metallic pins + iconic aurora Che "C" cradling a precision micro-turbine.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$assetsDir = Join-Path $root 'assets'
New-Item -ItemType Directory -Path $assetsDir -Force | Out-Null

$pngOut = Join-Path $assetsDir 'CheCore.png'
$icoOut = Join-Path $assetsDir 'CheCore.ico'

$netDir = 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319'
$wpfDir = Join-Path $netDir 'WPF'
Add-Type -AssemblyName PresentationCore, PresentationFramework, WindowsBase

$cs = @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;

public static class CheCoreIconBuilder {
    private static UIElement BuildMasterVisual() {
        var root = new Grid { Width = 512, Height = 512, Background = Brushes.Transparent };

        // 1. Che-Family Liquid Frosted Crystal Squircle (448x448 centered, rx=104)
        var tileBg = new LinearGradientBrush {
            StartPoint = new Point(0.08, 0.0),
            EndPoint = new Point(0.92, 1.0)
        };
        tileBg.GradientStops.Add(new GradientStop(Color.FromRgb(255, 255, 255), 0.0));
        tileBg.GradientStops.Add(new GradientStop(Color.FromRgb(243, 246, 254), 0.55));
        tileBg.GradientStops.Add(new GradientStop(Color.FromRgb(233, 239, 252), 1.0));

        var squircle = new Border {
            Width = 448,
            Height = 448,
            CornerRadius = new CornerRadius(104),
            Background = tileBg,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Effect = new DropShadowEffect {
                Color = Color.FromRgb(24, 38, 72),
                BlurRadius = 26,
                ShadowDepth = 9,
                Opacity = 0.22,
                Direction = 270
            }
        };

        var inner = new Grid {
            Clip = new RectangleGeometry(new Rect(0, 0, 448, 448), 104, 104)
        };

        // Subtle cool arctic-cyan mist (bottom-left) + warm prism lavender-amber mist (top-right)
        var coolMist = new RadialGradientBrush {
            Center = new Point(0.18, 0.85),
            GradientOrigin = new Point(0.18, 0.85),
            RadiusX = 0.62,
            RadiusY = 0.62
        };
        coolMist.GradientStops.Add(new GradientStop(Color.FromArgb(88, 125, 211, 252), 0.0));
        coolMist.GradientStops.Add(new GradientStop(Color.FromArgb(0, 125, 211, 252), 1.0));
        inner.Children.Add(new Border { Background = coolMist });

        var warmMist = new RadialGradientBrush {
            Center = new Point(0.84, 0.16),
            GradientOrigin = new Point(0.84, 0.16),
            RadiusX = 0.58,
            RadiusY = 0.58
        };
        warmMist.GradientStops.Add(new GradientStop(Color.FromArgb(62, 232, 180, 255), 0.0));
        warmMist.GradientStops.Add(new GradientStop(Color.FromArgb(30, 253, 212, 160), 0.52));
        warmMist.GradientStops.Add(new GradientStop(Color.FromArgb(0, 253, 212, 160), 1.0));
        inner.Children.Add(new Border { Background = warmMist });

        // 2. Vector Canvas on 100x100 optical coordinate space (scaled cleanly to 448x448)
        var c = new Canvas { Width = 100, Height = 100 };

        // Subtle diagonal precision PCB corner traces with micro-via pads (clean, balanced, zero clash with pins)
        var traceBrush = new SolidColorBrush(Color.FromArgb(42, 71, 132, 232));
        string[] traces = new string[] {
            "M 23,23 L 16,16",
            "M 77,23 L 84,16",
            "M 23,77 L 16,84",
            "M 77,77 L 84,84"
        };
        foreach (string t in traces) {
            c.Children.Add(new System.Windows.Shapes.Path {
                Data = Geometry.Parse(t),
                Stroke = traceBrush,
                StrokeThickness = 1.25,
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round
            });
        }
        double[,] vias = new double[,] { {15.2, 15.2}, {84.8, 15.2}, {15.2, 84.8}, {84.8, 84.8} };
        for (int i = 0; i < 4; i++) {
            var via = new Ellipse {
                Width = 3.6, Height = 3.6,
                Stroke = new SolidColorBrush(Color.FromArgb(62, 71, 132, 232)),
                StrokeThickness = 1.15,
                Fill = new SolidColorBrush(Color.FromArgb(140, 255, 255, 255))
            };
            Canvas.SetLeft(via, vias[i, 0] - 1.8);
            Canvas.SetTop(via, vias[i, 1] - 1.8);
            c.Children.Add(via);
        }

        // 3. Unmistakable PC Driver / Hardware IC Metallic Pins (3 per side = 12 CNC satin-titanium pins)
        var pinVertBrush = new LinearGradientBrush {
            StartPoint = new Point(0, 0), EndPoint = new Point(1, 0)
        };
        pinVertBrush.GradientStops.Add(new GradientStop(Color.FromRgb(124, 140, 168), 0.0));
        pinVertBrush.GradientStops.Add(new GradientStop(Color.FromRgb(186, 198, 218), 0.42));
        pinVertBrush.GradientStops.Add(new GradientStop(Color.FromRgb(102, 118, 146), 1.0));

        var pinHorzBrush = new LinearGradientBrush {
            StartPoint = new Point(0, 0), EndPoint = new Point(0, 1)
        };
        pinHorzBrush.GradientStops.Add(new GradientStop(Color.FromRgb(186, 198, 218), 0.0));
        pinHorzBrush.GradientStops.Add(new GradientStop(Color.FromRgb(138, 154, 182), 0.52));
        pinHorzBrush.GradientStops.Add(new GradientStop(Color.FromRgb(96, 112, 140), 1.0));

        var pinStroke = new SolidColorBrush(Color.FromArgb(72, 255, 255, 255));
        double[] pinPos = new double[] { 34.5, 50.0, 65.5 };
        double pinW = 5.4;
        double pinLen = 10.8;
        foreach (double pos in pinPos) {
            var topPin = new Rectangle { Width = pinW, Height = pinLen, RadiusX = 2.5, RadiusY = 2.5, Fill = pinVertBrush, Stroke = pinStroke, StrokeThickness = 0.55 };
            Canvas.SetLeft(topPin, pos - pinW * 0.5);
            Canvas.SetTop(topPin, 13.0);
            c.Children.Add(topPin);

            var botPin = new Rectangle { Width = pinW, Height = pinLen, RadiusX = 2.5, RadiusY = 2.5, Fill = pinVertBrush, Stroke = pinStroke, StrokeThickness = 0.55 };
            Canvas.SetLeft(botPin, pos - pinW * 0.5);
            Canvas.SetTop(botPin, 100.0 - 13.0 - pinLen);
            c.Children.Add(botPin);

            var leftPin = new Rectangle { Width = pinLen, Height = pinW, RadiusX = 2.5, RadiusY = 2.5, Fill = pinHorzBrush, Stroke = pinStroke, StrokeThickness = 0.55 };
            Canvas.SetLeft(leftPin, 13.0);
            Canvas.SetTop(leftPin, pos - pinW * 0.5);
            c.Children.Add(leftPin);

            var rightPin = new Rectangle { Width = pinLen, Height = pinW, RadiusX = 2.5, RadiusY = 2.5, Fill = pinHorzBrush, Stroke = pinStroke, StrokeThickness = 0.55 };
            Canvas.SetLeft(rightPin, 100.0 - 13.0 - pinLen);
            Canvas.SetTop(rightPin, pos - pinW * 0.5);
            c.Children.Add(rightPin);
        }

        // 4. Machined Obsidian-Sapphire Hardware Chip Package (x=21..79, y=21..79, rx=13)
        var chipFill = new LinearGradientBrush {
            StartPoint = new Point(0.1, 0.0),
            EndPoint = new Point(0.9, 1.0)
        };
        chipFill.GradientStops.Add(new GradientStop(Color.FromRgb(30, 39, 58), 0.0));
        chipFill.GradientStops.Add(new GradientStop(Color.FromRgb(17, 23, 37), 0.55));
        chipFill.GradientStops.Add(new GradientStop(Color.FromRgb(10, 14, 24), 1.0));

        var chipBorder = new LinearGradientBrush {
            StartPoint = new Point(0, 0),
            EndPoint = new Point(1, 1)
        };
        chipBorder.GradientStops.Add(new GradientStop(Color.FromArgb(145, 255, 255, 255), 0.0));
        chipBorder.GradientStops.Add(new GradientStop(Color.FromArgb(65, 125, 211, 252), 0.45));
        chipBorder.GradientStops.Add(new GradientStop(Color.FromArgb(85, 167, 139, 250), 1.0));

        var chipRect = new Rectangle {
            Width = 58,
            Height = 58,
            RadiusX = 13.5,
            RadiusY = 13.5,
            Fill = chipFill,
            Stroke = chipBorder,
            StrokeThickness = 1.6,
            Effect = new DropShadowEffect {
                Color = Color.FromRgb(15, 28, 60),
                BlurRadius = 10,
                ShadowDepth = 2.8,
                Opacity = 0.36,
                Direction = 270
            }
        };
        Canvas.SetLeft(chipRect, 21);
        Canvas.SetTop(chipRect, 21);
        c.Children.Add(chipRect);

        // Subtle curved glass sheen inside top of silicon die
        var dieSheen = new LinearGradientBrush(Color.FromArgb(46, 255, 255, 255), Color.FromArgb(0, 255, 255, 255), 90);
        var dieSheenRect = new Rectangle { Width = 54, Height = 26, RadiusX = 11.5, RadiusY = 11.5, Fill = dieSheen };
        Canvas.SetLeft(dieSheenRect, 23);
        Canvas.SetTop(dieSheenRect, 22.8);
        c.Children.Add(dieSheenRect);

        // Ambient internal aurora glow behind the C inside the chip
        var coreAura = new RadialGradientBrush {
            Center = new Point(0.45, 0.5),
            GradientOrigin = new Point(0.45, 0.5),
            RadiusX = 0.55,
            RadiusY = 0.55
        };
        coreAura.GradientStops.Add(new GradientStop(Color.FromArgb(72, 56, 189, 248), 0.0));
        coreAura.GradientStops.Add(new GradientStop(Color.FromArgb(40, 168, 85, 247), 0.55));
        coreAura.GradientStops.Add(new GradientStop(Color.FromArgb(0, 168, 85, 247), 1.0));
        var auraEllipse = new Ellipse { Width = 50, Height = 50, Fill = coreAura };
        Canvas.SetLeft(auraEllipse, 25);
        Canvas.SetTop(auraEllipse, 25);
        c.Children.Add(auraEllipse);

        // 5. Iconic Che-Family Pill-Terminal "C" (optically balanced with inner turbine)
        string cPathData =
            "M 62.5,32.5 A 4.8,4.8 0 0 1 62.5,42.1 H 50.5 A 7.9,7.9 0 0 0 42.6,50.0 A 7.9,7.9 0 0 0 50.5,57.9 H 62.5 A 4.8,4.8 0 0 1 62.5,67.5 H 50.5 A 17.5,17.5 0 0 1 33.0,50.0 A 17.5,17.5 0 0 1 50.5,32.5 Z";

        var cGrad = new LinearGradientBrush {
            StartPoint = new Point(0.15, 0.95),
            EndPoint = new Point(0.85, 0.05)
        };
        // Unites Che brand aurora (indigo -> lavender -> rose -> warm amber) with Arctic Cyan hardware glow
        cGrad.GradientStops.Add(new GradientStop(Color.FromRgb(56, 189, 248), 0.00));   // Arctic Ice-Cyan
        cGrad.GradientStops.Add(new GradientStop(Color.FromRgb(99, 130, 246), 0.30));  // Cobalt-Indigo
        cGrad.GradientStops.Add(new GradientStop(Color.FromRgb(167, 126, 245), 0.62)); // Che Lavender
        cGrad.GradientStops.Add(new GradientStop(Color.FromRgb(236, 121, 169), 0.84)); // Che Rose
        cGrad.GradientStops.Add(new GradientStop(Color.FromRgb(250, 178, 108), 1.00)); // Che Warm Amber

        var cShape = new System.Windows.Shapes.Path {
            Data = Geometry.Parse(cPathData),
            Fill = cGrad,
            Effect = new DropShadowEffect {
                Color = Color.FromRgb(56, 189, 248),
                BlurRadius = 7,
                ShadowDepth = 0,
                Opacity = 0.42
            }
        };
        c.Children.Add(cShape);

        // Crisp subtle top specular bevel on the C letterform
        var cStroke = new LinearGradientBrush(Color.FromArgb(145, 255, 255, 255), Color.FromArgb(20, 255, 255, 255), 90);
        c.Children.Add(new System.Windows.Shapes.Path {
            Data = Geometry.Parse(cPathData),
            Fill = Brushes.Transparent,
            Stroke = cStroke,
            StrokeThickness = 0.75
        });

        // 6. Mathematically 120-degree Symmetric 3-Blade Cooling Turbine nestled cleanly inside the C cavity
        var rotorCanvas = new Canvas { Width = 24, Height = 24 };
        var rotorGrad = new LinearGradientBrush(Color.FromRgb(248, 252, 255), Color.FromRgb(125, 211, 252), 45);
        string singleBlade = "M 12.0,9.7 C 12.3,4.9 16.4,3.1 18.0,5.2 C 19.2,6.8 16.4,10.3 13.7,11.1 Z";
        for (int k = 0; k < 3; k++) {
            var bp = new System.Windows.Shapes.Path {
                Data = Geometry.Parse(singleBlade),
                Fill = rotorGrad,
                RenderTransform = new RotateTransform(k * 120.0, 12.0, 12.0)
            };
            rotorCanvas.Children.Add(bp);
        }
        rotorCanvas.Children.Add(new System.Windows.Shapes.Path {
            Data = Geometry.Parse("M 9.7,12 A 2.3,2.3 0 1 0 14.3,12 A 2.3,2.3 0 1 0 9.7,12 Z"),
            Fill = Brushes.White
        });

        var rotorBox = new Viewbox {
            Width = 15.6,
            Height = 15.6,
            Child = rotorCanvas,
            Effect = new DropShadowEffect {
                Color = Color.FromRgb(56, 189, 248),
                BlurRadius = 5,
                ShadowDepth = 0,
                Opacity = 0.58
            }
        };
        Canvas.SetLeft(rotorBox, 52.8);
        Canvas.SetTop(rotorBox, 42.2);
        c.Children.Add(rotorBox);

        var mainView = new Viewbox {
            Width = 448,
            Height = 448,
            Stretch = Stretch.Uniform,
            Child = c
        };
        inner.Children.Add(mainView);

        // Top liquid-glass dome specular sheen across outer squircle
        var topSheen = new RadialGradientBrush {
            Center = new Point(0.42, 0.08),
            GradientOrigin = new Point(0.42, 0.05),
            RadiusX = 0.72,
            RadiusY = 0.42
        };
        topSheen.GradientStops.Add(new GradientStop(Color.FromArgb(128, 255, 255, 255), 0.0));
        topSheen.GradientStops.Add(new GradientStop(Color.FromArgb(0, 255, 255, 255), 1.0));
        inner.Children.Add(new Border { CornerRadius = new CornerRadius(104), Background = topSheen });

        // Crisp Che-family double glass rim (inner white specular + subtle outer hairline)
        inner.Children.Add(new Border {
            CornerRadius = new CornerRadius(102),
            Margin = new Thickness(3.5),
            BorderBrush = new SolidColorBrush(Color.FromArgb(230, 255, 255, 255)),
            BorderThickness = new Thickness(3.5)
        });
        inner.Children.Add(new Border {
            CornerRadius = new CornerRadius(104),
            BorderBrush = new SolidColorBrush(Color.FromArgb(42, 74, 63, 122)),
            BorderThickness = new Thickness(2.8)
        });

        squircle.Child = inner;
        root.Children.Add(squircle);
        return root;
    }

    private static byte[] RenderPngBytes(UIElement visual, int size) {
        double dpi = 96.0 * (size / 512.0);
        visual.Measure(new Size(512, 512));
        visual.Arrange(new Rect(0, 0, 512, 512));
        visual.UpdateLayout();

        var rtb = new RenderTargetBitmap(size, size, dpi, dpi, PixelFormats.Pbgra32);
        rtb.Render(visual);

        var enc = new PngBitmapEncoder();
        enc.Frames.Add(BitmapFrame.Create(rtb));
        using (var ms = new MemoryStream()) {
            enc.Save(ms);
            return ms.ToArray();
        }
    }

    public static void Build(string pngPath, string icoPath) {
        UIElement visual = BuildMasterVisual();
        byte[] png512 = RenderPngBytes(visual, 512);
        File.WriteAllBytes(pngPath, png512);

        int[] sizes = new int[] { 16, 24, 32, 48, 64, 128, 256 };
        var frames = new List<byte[]>();
        foreach (int sz in sizes) {
            frames.Add(RenderPngBytes(visual, sz));
        }

        using (var fs = File.Create(icoPath))
        using (var bw = new BinaryWriter(fs)) {
            bw.Write((ushort)0);
            bw.Write((ushort)1);
            bw.Write((ushort)sizes.Length);

            int offset = 6 + sizes.Length * 16;
            for (int i = 0; i < sizes.Length; i++) {
                int sz = sizes[i];
                byte dim = sz >= 256 ? (byte)0 : (byte)sz;
                bw.Write(dim);
                bw.Write(dim);
                bw.Write((byte)0);
                bw.Write((byte)0);
                bw.Write((ushort)1);
                bw.Write((ushort)32);
                bw.Write((uint)frames[i].Length);
                bw.Write((uint)offset);
                offset += frames[i].Length;
            }
            for (int i = 0; i < frames.Count; i++) {
                bw.Write(frames[i]);
            }
        }
    }
}
'@

Add-Type -TypeDefinition $cs -ReferencedAssemblies @(
  "$wpfDir\PresentationCore.dll",
  "$wpfDir\PresentationFramework.dll",
  "$wpfDir\WindowsBase.dll",
  "$netDir\System.Xaml.dll"
)

[CheCoreIconBuilder]::Build($pngOut, $icoOut)
Write-Host "Generated Che-family hardware driver icon: $pngOut, $icoOut" -ForegroundColor Green
