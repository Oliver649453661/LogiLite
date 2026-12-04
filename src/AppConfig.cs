using System;
using System.IO;
using System.Text;
using System.Web.Script.Serialization;
using Microsoft.Win32;

namespace LogiLite
{
    public sealed class AppConfig
    {
        public int[] DpiPresets { get; set; }
        public int DefaultDpiIndex { get; set; }
        public int PreferredReportRateHz { get; set; }
        public int PollIntervalSeconds { get; set; }
        public int LowBatteryThreshold { get; set; }
        public string Theme { get; set; } // "auto" | "light" | "dark"

        public AppConfig()
        {
            DpiPresets = new int[] { 1200, 1800, 3000, 4000, 4800 };
            DefaultDpiIndex = 4; // 4800 DPI
            PreferredReportRateHz = 1000;
            PollIntervalSeconds = 60;
            LowBatteryThreshold = 20;
            Theme = "auto";
        }

        public static string ConfigPath
        {
            get
            {
                string dir = Path.GetDirectoryName(typeof(AppConfig).Assembly.Location);
                if (string.IsNullOrEmpty(dir)) dir = AppDomain.CurrentDomain.BaseDirectory;
                return Path.Combine(dir, "config.json");
            }
        }

        public static AppConfig Load()
        {
            try
            {
                if (File.Exists(ConfigPath))
                {
                    string json = File.ReadAllText(ConfigPath, Encoding.UTF8);
                    var serializer = new JavaScriptSerializer();
                    var cfg = serializer.Deserialize<AppConfig>(json);
                    if (cfg != null)
                    {
                        cfg.Normalize();
                        return cfg;
                    }
                }
            }
            catch { }

            var def = new AppConfig();
            def.Save();
            return def;
        }

        public void Normalize()
        {
            if (DpiPresets == null || DpiPresets.Length != 5)
                DpiPresets = new int[] { 1200, 1800, 3000, 4000, 4800 };
            for (int i = 0; i < 5; i++)
            {
                int d = DpiPresets[i];
                if (d < 100) d = 100;
                if (d > 25600) d = 25600;
                DpiPresets[i] = ((d + 25) / 50) * 50;
            }
            if (DefaultDpiIndex < 0 || DefaultDpiIndex > 4) DefaultDpiIndex = 4;
            if (PreferredReportRateHz != 125 && PreferredReportRateHz != 250 && PreferredReportRateHz != 500 && PreferredReportRateHz != 1000)
                PreferredReportRateHz = 1000;
            if (PollIntervalSeconds < 10) PollIntervalSeconds = 10;
            if (PollIntervalSeconds > 600) PollIntervalSeconds = 600;
            if (LowBatteryThreshold < 5) LowBatteryThreshold = 5;
            if (LowBatteryThreshold > 50) LowBatteryThreshold = 50;
            if (Theme != "auto" && Theme != "light" && Theme != "dark") Theme = "auto";
        }

        public bool ResolveIsDarkTheme()
        {
            if (Theme == "dark") return true;
            if (Theme == "light") return false;
            return !IsWindowsLightTheme("AppsUseLightTheme");
        }

        public static bool IsWindowsLightTheme(string valueName)
        {
            try
            {
                using (RegistryKey key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize", false))
                {
                    if (key != null)
                    {
                        object v = key.GetValue(valueName);
                        if (v is int) return ((int)v) != 0;
                    }
                }
            }
            catch { }
            return true;
        }

        public void Save()
        {
            try
            {
                Normalize();
                var serializer = new JavaScriptSerializer();
                string raw = serializer.Serialize(this);
                File.WriteAllText(ConfigPath, FormatSimpleJson(raw), new UTF8Encoding(false));
            }
            catch { }
        }

        private static string FormatSimpleJson(string json)
        {
            var sb = new StringBuilder();
            bool inString = false;
            bool inArray = false;
            int indent = 0;
            for (int i = 0; i < json.Length; i++)
            {
                char c = json[i];
                if (c == '"' && (i == 0 || json[i - 1] != '\\')) inString = !inString;
                if (!inString)
                {
                    if (c == '[') { inArray = true; sb.Append('['); }
                    else if (c == ']') { inArray = false; sb.Append(']'); }
                    else if (c == '{')
                    {
                        sb.Append("{\r\n");
                        indent += 2;
                        sb.Append(' ', indent);
                    }
                    else if (c == '}')
                    {
                        sb.Append("\r\n");
                        indent = Math.Max(0, indent - 2);
                        sb.Append(' ', indent).Append('}');
                    }
                    else if (c == ',' && indent > 0 && !inArray)
                    {
                        sb.Append(",\r\n").Append(' ', indent);
                    }
                    else if (c == ',' && inArray)
                    {
                        sb.Append(", ");
                    }
                    else if (c == ':')
                    {
                        sb.Append(": ");
                    }
                    else
                    {
                        sb.Append(c);
                    }
                }
                else
                {
                    sb.Append(c);
                }
            }
            return sb.ToString();
        }

        private const string RunKeyPath = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private const string RunValueName = "LogiLite";

        public static bool IsAutoStartEnabled()
        {
            try
            {
                using (RegistryKey key = Registry.CurrentUser.OpenSubKey(RunKeyPath, false))
                {
                    if (key == null) return false;
                    object val = key.GetValue(RunValueName);
                    return val != null && !string.IsNullOrEmpty(val.ToString());
                }
            }
            catch { return false; }
        }

        public static bool SetAutoStart(bool enable)
        {
            try
            {
                using (RegistryKey key = Registry.CurrentUser.OpenSubKey(RunKeyPath, true))
                {
                    if (key == null) return false;
                    if (enable)
                    {
                        string exe = System.Reflection.Assembly.GetExecutingAssembly().Location;
                        key.SetValue(RunValueName, "\"" + exe + "\"");
                    }
                    else
                    {
                        key.DeleteValue(RunValueName, false);
                    }
                    return true;
                }
            }
            catch { return false; }
        }
    }
}
