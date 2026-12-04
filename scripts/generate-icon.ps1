# Generates Apple macOS-style multi-resolution LogiLite.ico (16..256 px) and LogiLite.png (256 px)
# Uses pure WPF vector rendering (zero external dependencies).
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$assetsDir = Join-Path $root 'assets'
New-Item -ItemType Directory -Path $assetsDir -Force | Out-Null

$pngOut = Join-Path $assetsDir 'LogiLite.png'
$icoOut = Join-Path $assetsDir 'LogiLite.ico'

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

public static class IconBuilder {
    private static UIElement BuildMasterVisual() {
        var root = new Grid { Width = 512, Height = 512, Background = Brushes.Transparent };

        // Subtle ambient macOS icon shadow + luminous Apple Sapphire Blue squircle
        var bgGrad = new LinearGradientBrush {
            StartPoint = new Point(0.2, 0.0),
            EndPoint = new Point(0.8, 1.0)
        };
        bgGrad.GradientStops.Add(new GradientStop(Color.FromRgb(46, 163, 255), 0.0));
        bgGrad.GradientStops.Add(new GradientStop(Color.FromRgb(10, 132, 255), 0.48));
        bgGrad.GradientStops.Add(new GradientStop(Color.FromRgb(0, 88, 214), 1.0));

        var squircle = new Border {
            Width = 444,
            Height = 444,
            CornerRadius = new CornerRadius(104),
            Background = bgGrad,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Effect = new DropShadowEffect {
                Color = Color.FromRgb(0, 42, 110),
                BlurRadius = 28,
                ShadowDepth = 10,
                Opacity = 0.28,
                Direction = 270
            }
        };

        var innerGrid = new Grid();

        // Top radial silk specular highlight (Apple glass sheen)
        var sheenGrad = new RadialGradientBrush {
            Center = new Point(0.5, 0.14),
            GradientOrigin = new Point(0.5, 0.08),
            RadiusX = 0.65,
            RadiusY = 0.50
        };
        sheenGrad.GradientStops.Add(new GradientStop(Color.FromArgb(72, 255, 255, 255), 0.0));
        sheenGrad.GradientStops.Add(new GradientStop(Color.FromArgb(0, 255, 255, 255), 1.0));
        innerGrid.Children.Add(new Border {
            CornerRadius = new CornerRadius(104),
            Background = sheenGrad
        });

        // Subtle 2px inner glass rim
        innerGrid.Children.Add(new Border {
            CornerRadius = new CornerRadius(104),
            BorderBrush = new SolidColorBrush(Color.FromArgb(76, 255, 255, 255)),
            BorderThickness = new Thickness(3)
        });

        // Sculpted GPW2 / Apple Wireless Mouse center emblem (24x24 scaled crisply to 272x272)
        var mouseCanvas = new Canvas { Width = 24, Height = 24 };
        string bodyGeom = "M 12,2.2 C 7.7,2.2 5.2,5.1 5.2,9.2 L 5.2,15.0 C 5.2,19.2 8.0,21.8 12,21.8 C 16.0,21.8 18.8,19.2 18.8,15.0 L 18.8,9.2 C 18.8,5.1 16.3,2.2 12,2.2 Z";

        // Frosted inner mouse fill
        mouseCanvas.Children.Add(new System.Windows.Shapes.Path {
            Data = Geometry.Parse(bodyGeom),
            Fill = new SolidColorBrush(Color.FromArgb(56, 255, 255, 255))
        });

        // Pure white outer shell contour
        mouseCanvas.Children.Add(new System.Windows.Shapes.Path {
            Data = Geometry.Parse(bodyGeom),
            Stroke = Brushes.White,
            StrokeThickness = 1.65,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round,
            Fill = Brushes.Transparent
        });

        // Subtle button split hairline
        mouseCanvas.Children.Add(new System.Windows.Shapes.Path {
            Data = Geometry.Parse("M 12,2.5 L 12,6.1"),
            Stroke = new SolidColorBrush(Color.FromArgb(145, 255, 255, 255)),
            StrokeThickness = 1.15,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round
        });

        // Luminous floating scroll wheel capsule
        mouseCanvas.Children.Add(new System.Windows.Shapes.Path {
            Data = Geometry.Parse("M 10.75,6.8 C 10.75,6.1 11.3,5.55 12,5.55 C 12.7,5.55 13.25,6.1 13.25,6.8 L 13.25,10.2 C 13.25,10.9 12.7,11.45 12,11.45 C 11.3,11.45 10.75,10.9 10.75,10.2 Z"),
            Fill = Brushes.White
        });

        var emblem = new Viewbox {
            Width = 276,
            Height = 276,
            Stretch = Stretch.Uniform,
            Child = mouseCanvas,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Effect = new DropShadowEffect {
                Color = Color.FromRgb(0, 48, 128),
                BlurRadius = 18,
                ShadowDepth = 6,
                Opacity = 0.28,
                Direction = 270
            }
        };
        innerGrid.Children.Add(emblem);
        squircle.Child = innerGrid;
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

        // Save crisp 256x256 PNG for README & preview
        byte[] png256 = RenderPngBytes(visual, 256);
        File.WriteAllBytes(pngPath, png256);

        // Build multi-resolution PNG-in-ICO (16, 24, 32, 48, 64, 128, 256)
        int[] sizes = new int[] { 16, 24, 32, 48, 64, 128, 256 };
        var frames = new List<byte[]>();
        foreach (int sz in sizes) {
            frames.Add(sz == 256 ? png256 : RenderPngBytes(visual, sz));
        }

        using (var fs = File.Create(icoPath))
        using (var bw = new BinaryWriter(fs)) {
            bw.Write((ushort)0);              // Reserved
            bw.Write((ushort)1);              // Type: ICO
            bw.Write((ushort)sizes.Length);   // Image count

            int offset = 6 + sizes.Length * 16;
            for (int i = 0; i < sizes.Length; i++) {
                int sz = sizes[i];
                byte dim = sz >= 256 ? (byte)0 : (byte)sz;
                bw.Write(dim);                // Width
                bw.Write(dim);                // Height
                bw.Write((byte)0);            // Color palette
                bw.Write((byte)0);            // Reserved
                bw.Write((ushort)1);          // Planes
                bw.Write((ushort)32);         // Bits per pixel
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

$netDir = 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319'
$wpfDir = Join-Path $netDir 'WPF'
Add-Type -TypeDefinition $cs -ReferencedAssemblies @(
  "$wpfDir\PresentationCore.dll",
  "$wpfDir\PresentationFramework.dll",
  "$wpfDir\WindowsBase.dll",
  "$netDir\System.Xaml.dll"
)

[IconBuilder]::Build($pngOut, $icoOut)
Get-Item $pngOut, $icoOut | Select-Object Name, @{N='KB';E={[math]::Round($_.Length/1KB,1)}} | Format-Table -AutoSize
