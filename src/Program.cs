using System;
using System.Runtime.InteropServices;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows;

namespace LogiLite
{
    internal static class Program
    {
        [DllImport("user32.dll")]
        private static extern bool SetProcessDpiAwarenessContext(IntPtr dpiContext);

        [DllImport("user32.dll")]
        private static extern bool SetProcessDPIAware();

        [DllImport("kernel32.dll")]
        private static extern bool AttachConsole(int dwProcessId);

        private static readonly IntPtr DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = new IntPtr(-4);

        [STAThread]
        private static int Main(string[] args)
        {
            EnableHiDpi();

            if (args != null && args.Length > 0)
            {
                if (!Console.IsOutputRedirected) AttachConsole(-1);
                return RunCli(args);
            }

            bool createdNew;
            using (var mutex = new Mutex(true, "Local\\LogiLite_SingleInstance_Mutex", out createdNew))
            {
                if (!createdNew)
                {
                    // Signal existing instance to pop open its flyout instead of silently doing nothing
                    try
                    {
                        using (var showEvent = EventWaitHandle.OpenExisting("Local\\LogiLite_ShowFlyout_Event"))
                            showEvent.Set();
                    }
                    catch { }
                    return 0;
                }

                var app = new Application
                {
                    ShutdownMode = ShutdownMode.OnExplicitShutdown
                };

                app.DispatcherUnhandledException += (s, e) =>
                {
                    LogCrash("UI", e.Exception);
                    e.Handled = true;
                };
                AppDomain.CurrentDomain.UnhandledException += (s, e) =>
                {
                    LogCrash("BG", e.ExceptionObject as Exception);
                };

                using (var controller = new TrayAppController())
                {
                    app.Run();
                }
            }
            return 0;
        }

        private static void LogCrash(string scope, Exception ex)
        {
            if (ex == null) return;
            try
            {
                string dir = System.IO.Path.GetDirectoryName(typeof(Program).Assembly.Location) ?? AppDomain.CurrentDomain.BaseDirectory;
                string path = System.IO.Path.Combine(dir, "LogiLite.err.log");
                System.IO.File.AppendAllText(path,
                    string.Format("[{0:yyyy-MM-dd HH:mm:ss}] [{1}] {2}\r\n\r\n", DateTime.Now, scope, ex),
                    new System.Text.UTF8Encoding(false));
            }
            catch { }
        }

        private static void EnableHiDpi()
        {
            try
            {
                if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
                    SetProcessDPIAware();
            }
            catch
            {
                try { SetProcessDPIAware(); } catch { }
            }
        }

        private static int RunCli(string[] args)
        {
            try { Console.OutputEncoding = new System.Text.UTF8Encoding(false); } catch { }
            var client = new HidppClient();
            string cmd = args[0].ToLowerInvariant();

            if (cmd == "--probe" || cmd == "-p")
            {
                MouseSnapshot snap = client.ReadSnapshot();
                var serializer = new JavaScriptSerializer();
                Console.WriteLine(serializer.Serialize(snap));
                return snap.Connected ? 0 : 1;
            }

            if (cmd == "--render-preview" && args.Length >= 2)
            {
                string pngPath = args[1];
                string forceTheme = args.Length >= 3 ? args[2].ToLowerInvariant() : "auto";
                bool allowFallbackSample = args.Length >= 4 && args[3].Equals("sample", StringComparison.OrdinalIgnoreCase);
                AppConfig cfg = AppConfig.Load();
                if (forceTheme == "light" || forceTheme == "dark") cfg.Theme = forceTheme;
                MouseSnapshot snap = client.ReadSnapshot();
                if (!snap.Connected && allowFallbackSample)
                {
                    snap = new MouseSnapshot
                    {
                        Connected = true,
                        DeviceName = "PRO X Wireless",
                        ProductId = 0xC547,
                        ProtocolVersion = "4.2",
                        HasBattery = true,
                        BatteryPercent = 68,
                        ChargingState = ChargingState.Discharging,
                        HasDpi = true,
                        CurrentDpi = 4800,
                        HasReportRate = true,
                        CurrentReportRateHz = 1000,
                        HasOnboardProfiles = true,
                        IsOnboardMode = true,
                        OnboardProfileFormat = 0x04,
                        OnboardSlot1Dpis = new int[] { 1200, 1800, 3000, 4000, 4800 },
                        OnboardSlot1DefaultIndex = 4,
                        OnboardSlot1ReportRateHz = 1000
                    };
                }

                var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
                var win = new FlyoutWindow(client, cfg, () => { }, () => { });
                win.RenderOffscreenToPng(pngPath, snap, 144.0); // 150% DPI exact render
                Console.WriteLine("RENDERED_OK: " + pngPath);
                return 0;
            }

            if (cmd == "--set-dpi" && args.Length >= 2)
            {
                int dpi;
                if (!int.TryParse(args[1], out dpi))
                {
                    Console.Error.WriteLine("Invalid DPI value: " + args[1]);
                    return 2;
                }
                string err;
                if (client.SetDpi(dpi, out err))
                {
                    Console.WriteLine("OK: DPI set to " + dpi);
                    return 0;
                }
                Console.Error.WriteLine("ERR: " + err);
                return 1;
            }

            if (cmd == "--set-rate" && args.Length >= 2)
            {
                int hz;
                if (!int.TryParse(args[1], out hz))
                {
                    Console.Error.WriteLine("Invalid report rate: " + args[1]);
                    return 2;
                }
                string err;
                if (client.SetReportRateHz(hz, out err))
                {
                    Console.WriteLine("OK: Report rate set to " + hz + " Hz");
                    return 0;
                }
                Console.Error.WriteLine("ERR: " + err);
                return 1;
            }

            if (cmd == "--flash-onboard")
            {
                AppConfig cfg = AppConfig.Load();
                string err;
                if (client.WriteOnboardSlot1(cfg.DpiPresets, cfg.DefaultDpiIndex, cfg.PreferredReportRateHz, true, out err))
                {
                    client.SetDpi(cfg.DpiPresets[cfg.DefaultDpiIndex], out err);
                    Console.WriteLine("OK: Flashed config.json presets to Onboard Slot 1 and enabled Onboard Mode.");
                    return 0;
                }
                Console.Error.WriteLine("ERR: " + err);
                return 1;
            }

            Console.WriteLine("Usage: LogiLite.exe [--probe | --set-dpi <100..25600> | --set-rate <125|250|500|1000> | --flash-onboard | --render-preview <png> [light|dark]]");
            return 0;
        }
    }
}
