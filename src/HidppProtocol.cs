using System;
using System.Collections.Generic;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace LogiLite
{
    public enum ChargingState
    {
        Unknown = -1,
        Discharging = 0,
        Recharging = 1,
        AlmostFull = 2,
        Full = 3,
        SlowCharging = 4
    }

    public sealed class MouseSnapshot
    {
        public bool Connected { get; set; }
        public string DeviceName { get; set; }
        public ushort ProductId { get; set; }
        public byte DeviceIndex { get; set; }
        public bool IsWired { get; set; }
        public string ProtocolVersion { get; set; }

        public bool HasBattery { get; set; }
        public int BatteryPercent { get; set; }
        public ChargingState ChargingState { get; set; }

        public bool HasDpi { get; set; }
        public int CurrentDpi { get; set; }
        public int DefaultDpi { get; set; }
        public int MinDpi { get; set; }
        public int MaxDpi { get; set; }
        public int DpiStep { get; set; }

        public bool HasReportRate { get; set; }
        public int CurrentReportRateHz { get; set; }
        public List<int> SupportedReportRatesHz { get; set; }

        public bool HasOnboardProfiles { get; set; }
        public bool IsOnboardMode { get; set; }
        public int CurrentProfileSlot { get; set; }
        public int OnboardProfileCount { get; set; }
        public int OnboardSectorSize { get; set; }
        public byte OnboardProfileFormat { get; set; }
        public int[] OnboardSlot1Dpis { get; set; }
        public int OnboardSlot1DefaultIndex { get; set; }
        public int OnboardSlot1ReportRateHz { get; set; }

        public DateTime UpdatedAt { get; set; }
        public string LastError { get; set; }

        public MouseSnapshot()
        {
            DeviceName = "未检测到罗技鼠标";
            ChargingState = ChargingState.Unknown;
            MinDpi = 100;
            MaxDpi = 25600;
            DpiStep = 50;
            SupportedReportRatesHz = new List<int>();
            UpdatedAt = DateTime.Now;
        }
    }

    public sealed class HidppClient
    {
        private const byte REPORT_LONG = 0x11;
        private const byte SW_ID = 0x0B; // Distinct software ID for matching replies

        private const ushort FEAT_ROOT = 0x0000;
        private const ushort FEAT_DEVICE_NAME = 0x0005;
        private const ushort FEAT_BATTERY_STATUS = 0x1000;
        private const ushort FEAT_BATTERY_VOLTAGE = 0x1001;
        private const ushort FEAT_UNIFIED_BATTERY = 0x1004;
        private const ushort FEAT_ADJUSTABLE_DPI = 0x2201;
        private const ushort FEAT_REPORT_RATE = 0x8060;
        private const ushort FEAT_ONBOARD_PROFILES = 0x8100;

        private readonly object _sync = new object();

        private string _cachedPath;
        private ushort _cachedPid;
        private byte _cachedDevIdx;
        private Dictionary<ushort, byte> _featureMap = new Dictionary<ushort, byte>();
        private string _cachedName;
        private string _cachedProtoVer;

        public MouseSnapshot ReadSnapshot()
        {
            lock (_sync)
            {
                var snap = new MouseSnapshot();
                try
                {
                    using (SafeFileHandle h = EnsureConnected())
                    {
                        if (h == null)
                        {
                            snap.Connected = false;
                            snap.LastError = "未检测到在线设备（可能处于休眠或未插入接收器）";
                            return snap;
                        }

                        snap.Connected = true;
                        snap.DeviceName = _cachedName ?? "Logitech Mouse";
                        snap.ProductId = _cachedPid;
                        snap.DeviceIndex = _cachedDevIdx;
                        snap.IsWired = (_cachedDevIdx == 0xFF);
                        snap.ProtocolVersion = _cachedProtoVer ?? "2.0+";

                        ReadBattery(h, snap);
                        ReadDpi(h, snap);
                        ReadReportRate(h, snap);
                        ReadOnboardInfo(h, snap);
                        snap.UpdatedAt = DateTime.Now;
                    }
                }
                catch (Exception ex)
                {
                    InvalidateConnection();
                    snap.Connected = false;
                    snap.LastError = ex.Message;
                }
                return snap;
            }
        }

        public bool SetDpi(int dpi, out string error)
        {
            error = null;
            lock (_sync)
            {
                try
                {
                    using (SafeFileHandle h = EnsureConnected())
                    {
                        if (h == null) { error = "鼠标未连接或正在休眠"; return false; }
                        byte fDpi = GetFeature(h, FEAT_ADJUSTABLE_DPI);
                        if (fDpi == 0) { error = "当前设备不支持 0x2201 可调 DPI"; return false; }

                        if (dpi < 100) dpi = 100;
                        if (dpi > 25600) dpi = 25600;
                        byte hi = (byte)((dpi >> 8) & 0xFF);
                        byte lo = (byte)(dpi & 0xFF);

                        byte[] resp = Command(h, _cachedDevIdx, fDpi, 3, 0x00, hi, lo);
                        if (resp == null) { error = "写入 DPI 超时或无响应"; return false; }
                        return true;
                    }
                }
                catch (Exception ex)
                {
                    InvalidateConnection();
                    error = ex.Message;
                    return false;
                }
            }
        }

        public bool SetReportRateHz(int hz, out string error)
        {
            error = null;
            lock (_sync)
            {
                try
                {
                    byte intervalMs;
                    switch (hz)
                    {
                        case 1000: intervalMs = 1; break;
                        case 500: intervalMs = 2; break;
                        case 250: intervalMs = 4; break;
                        case 125: intervalMs = 8; break;
                        default: error = "不支持的回报率: " + hz; return false;
                    }

                    using (SafeFileHandle h = EnsureConnected())
                    {
                        if (h == null) { error = "鼠标未连接或正在休眠"; return false; }
                        byte fRr = GetFeature(h, FEAT_REPORT_RATE);
                        if (fRr == 0) { error = "当前设备不支持 0x8060 回报率设置"; return false; }

                        byte[] resp = Command(h, _cachedDevIdx, fRr, 2, intervalMs);
                        if (resp == null) { error = "写入回报率失败或超时"; return false; }
                        return true;
                    }
                }
                catch (Exception ex)
                {
                    InvalidateConnection();
                    error = ex.Message;
                    return false;
                }
            }
        }

        public bool SetOnboardMode(bool onboard, out string error)
        {
            error = null;
            lock (_sync)
            {
                try
                {
                    using (SafeFileHandle h = EnsureConnected())
                    {
                        if (h == null) { error = "鼠标未连接或正在休眠"; return false; }
                        byte fOb = GetFeature(h, FEAT_ONBOARD_PROFILES);
                        if (fOb == 0) { error = "当前设备不支持 0x8100 板载配置"; return false; }

                        byte mode = onboard ? (byte)1 : (byte)2;
                        byte[] resp = Command(h, _cachedDevIdx, fOb, 1, mode);
                        if (resp == null) { error = "切换板载/主机模式失败"; return false; }
                        return true;
                    }
                }
                catch (Exception ex)
                {
                    InvalidateConnection();
                    error = ex.Message;
                    return false;
                }
            }
        }

        public bool SetCurrentOnboardSlot(int slot, out string error)
        {
            error = null;
            lock (_sync)
            {
                try
                {
                    if (slot < 1 || slot > 5) { error = "槽位必须在 1–5 之间"; return false; }
                    using (SafeFileHandle h = EnsureConnected())
                    {
                        if (h == null) { error = "鼠标未连接或正在休眠"; return false; }
                        byte fOb = GetFeature(h, FEAT_ONBOARD_PROFILES);
                        if (fOb == 0) { error = "当前设备不支持 0x8100 板载配置"; return false; }

                        byte[] resp = Command(h, _cachedDevIdx, fOb, 3, 0x00, (byte)slot);
                        if (resp == null) { error = "切换板载槽位失败"; return false; }
                        return true;
                    }
                }
                catch (Exception ex)
                {
                    InvalidateConnection();
                    error = ex.Message;
                    return false;
                }
            }
        }

        /// <summary>
        /// Safely updates DPI stages, default DPI index, and polling rate inside Onboard Profile Sector 1,
        /// preserving all existing button bindings & profile metadata, recomputing CRC16-CCITT,
        /// verifying the flash readback byte-for-byte, and optionally switching the mouse into Onboard Mode.
        /// </summary>
        public bool WriteOnboardSlot1(int[] dpiLevels, int defaultDpiIndex, int reportRateHz, bool enableOnboardMode, out string error)
        {
            error = null;
            lock (_sync)
            {
                try
                {
                    if (dpiLevels == null || dpiLevels.Length != 5)
                    {
                        error = "需要恰好 5 个 DPI 档位";
                        return false;
                    }
                    if (defaultDpiIndex < 0 || defaultDpiIndex > 4)
                    {
                        error = "默认 DPI 索引必须在 0–4 之间";
                        return false;
                    }

                    byte rateMs;
                    switch (reportRateHz)
                    {
                        case 1000: rateMs = 1; break;
                        case 500: rateMs = 2; break;
                        case 250: rateMs = 4; break;
                        case 125: rateMs = 8; break;
                        default: error = "不支持的回报率: " + reportRateHz; return false;
                    }

                    using (SafeFileHandle h = EnsureConnected())
                    {
                        if (h == null) { error = "鼠标未连接或正在休眠"; return false; }
                        byte fOb = GetFeature(h, FEAT_ONBOARD_PROFILES);
                        if (fOb == 0) { error = "当前设备不支持 0x8100 板载配置"; return false; }

                        byte[] desc = Command(h, _cachedDevIdx, fOb, 0);
                        if (desc == null) { error = "无法读取板载描述符"; return false; }

                        byte profFmt = desc[5];
                        int sectorSize = (desc[11] << 8) | desc[12];
                        if (profFmt != 0x04 || (sectorSize != 255 && sectorSize != 256))
                        {
                            error = string.Format("为保护硬件安全，仅支持 Format=0x04 且扇区=255/256 的设备（当前 Format=0x{0:X2}, Size={1}）", profFmt, sectorSize);
                            return false;
                        }

                        // 1. Read existing Sector 1 and verify its CRC before modifying anything
                        byte[] sector = ReadSector(h, fOb, 0x0001, sectorSize);
                        if (sector == null) { error = "读取现有板载扇区 1 失败"; return false; }

                        ushort origStored = (ushort)((sector[sectorSize - 2] << 8) | sector[sectorSize - 1]);
                        ushort origCalc = Crc16Ccitt(sector, sectorSize - 2);
                        if (origStored != origCalc)
                        {
                            error = string.Format("现有板载扇区 1 CRC 校验不匹配 (读取=0x{0:X4}, 计算=0x{1:X4})，已中止写入以保护硬件", origStored, origCalc);
                            return false;
                        }

                        // 2. Patch ONLY report rate, default DPI index, and 5 DPI stages (little-endian uint16)
                        sector[0] = rateMs;
                        sector[1] = (byte)defaultDpiIndex;
                        if (sector[2] > 4) sector[2] = 0;

                        for (int i = 0; i < 5; i++)
                        {
                            int d = dpiLevels[i];
                            if (d < 100) d = 100;
                            if (d > 25600) d = 25600;
                            d = ((d + 25) / 50) * 50; // Align to 50 DPI step
                            sector[3 + i * 2] = (byte)(d & 0xFF);
                            sector[4 + i * 2] = (byte)((d >> 8) & 0xFF);
                        }

                        // 3. Recompute CRC16-CCITT (big-endian in last 2 bytes)
                        ushort newCrc = Crc16Ccitt(sector, sectorSize - 2);
                        sector[sectorSize - 2] = (byte)((newCrc >> 8) & 0xFF);
                        sector[sectorSize - 1] = (byte)(newCrc & 0xFF);

                        // 4. Write Sector 1 via 0x8100: fn6 (memoryAddrWrite) -> fn7 (memoryWrite x N) -> fn8 (memoryWriteEnd)
                        byte[] startResp = Command(h, _cachedDevIdx, fOb, 6,
                            0x00, 0x01, // Sector 1
                            0x00, 0x00, // Offset 0
                            (byte)((sectorSize >> 8) & 0xFF), (byte)(sectorSize & 0xFF));
                        if (startResp == null) { error = "板载写入初始化 (fn6) 失败"; return false; }

                        for (int off = 0; off < sectorSize; off += 16)
                        {
                            byte[] chunk = new byte[16];
                            int take = Math.Min(16, sectorSize - off);
                            Array.Copy(sector, off, chunk, 0, take);
                            byte[] wrResp = Command(h, _cachedDevIdx, fOb, 7, chunk);
                            if (wrResp == null) { error = "板载数据块写入失败 (offset=" + off + ")"; return false; }
                        }

                        byte[] endResp = Command(h, _cachedDevIdx, fOb, 8);
                        if (endResp == null) { error = "板载写入提交校验 (fn8) 失败"; return false; }

                        // 5. Read back Sector 1 and verify byte-for-byte + CRC
                        byte[] verify = ReadSector(h, fOb, 0x0001, sectorSize);
                        if (verify == null) { error = "写入后回读校验失败"; return false; }
                        for (int i = 0; i < sectorSize; i++)
                        {
                            if (verify[i] != sector[i])
                            {
                                error = string.Format("回读字节不一致 (offset={0}: 写入=0x{1:X2}, 读回=0x{2:X2})", i, sector[i], verify[i]);
                                return false;
                            }
                        }

                        // 6. Optionally switch to Onboard Mode and activate Slot 1
                        if (enableOnboardMode)
                        {
                            Command(h, _cachedDevIdx, fOb, 1, 0x01);       // Onboard Mode
                            Command(h, _cachedDevIdx, fOb, 3, 0x00, 0x01); // Active Slot 1
                        }
                        return true;
                    }
                }
                catch (Exception ex)
                {
                    InvalidateConnection();
                    error = ex.Message;
                    return false;
                }
            }
        }

        private SafeFileHandle EnsureConnected()
        {
            // Fast path: reuse cached device path & index if still responsive
            if (!string.IsNullOrEmpty(_cachedPath))
            {
                SafeFileHandle h = NativeHid.OpenOverlapped(_cachedPath);
                if (h != null)
                {
                    byte[] ping = Command(h, _cachedDevIdx, 0, 1, 0x00, 0x00, 0x5A, 350);
                    if (ping != null && ping[2] == 0x00 && ping[6] == 0x5A)
                        return h;
                    h.Dispose();
                }
                InvalidateConnection();
            }

            // Full scan across all Logitech HID++ 2.0 long-report endpoints
            List<HidDeviceInfo> devices = NativeHid.EnumerateLogitechHidppLongDevices();
            foreach (HidDeviceInfo dev in devices)
            {
                SafeFileHandle h = NativeHid.OpenOverlapped(dev.Path);
                if (h == null) continue;

                // Wireless receivers (0xC5xx: LIGHTSPEED/Unifying/Bolt) use slots 1..6; wired mice use 0xFF
                bool looksLikeReceiver = ((dev.ProductId & 0xFF00) == 0xC500);
                byte[] candidateIndices = looksLikeReceiver
                    ? new byte[] { 1, 2, 3, 4, 5, 6, 0xFF }
                    : new byte[] { 0xFF, 1, 2, 3, 4, 5, 6 };
                foreach (byte idx in candidateIndices)
                {
                    byte[] ping = Command(h, idx, 0, 1, 0x00, 0x00, 0x5A, 350);
                    if (ping == null || ping[2] != 0x00 || ping[6] != 0x5A) continue;

                    // Verify this device supports Adjustable DPI (0x2201)
                    byte[] dpiQ = Command(h, idx, 0, 0, 0x22, 0x01);
                    if (dpiQ == null || dpiQ[4] == 0) continue;

                    _cachedPath = dev.Path;
                    _cachedPid = dev.ProductId;
                    _cachedDevIdx = idx;
                    _cachedProtoVer = string.Format("{0}.{1}", ping[4], ping[5]);
                    _featureMap.Clear();
                    _featureMap[FEAT_ADJUSTABLE_DPI] = dpiQ[4];
                    _cachedName = ReadDeviceName(h, idx);
                    return h;
                }
                h.Dispose();
            }
            return null;
        }

        private void InvalidateConnection()
        {
            _cachedPath = null;
            _cachedName = null;
            _cachedProtoVer = null;
            _featureMap.Clear();
        }

        private byte GetFeature(SafeFileHandle h, ushort featureId)
        {
            byte cached;
            if (_featureMap.TryGetValue(featureId, out cached))
                return cached;

            byte[] resp = Command(h, _cachedDevIdx, 0, 0, (byte)(featureId >> 8), (byte)(featureId & 0xFF));
            byte idx = (resp != null && resp[2] == 0x00) ? resp[4] : (byte)0;
            _featureMap[featureId] = idx;
            return idx;
        }

        private string ReadDeviceName(SafeFileHandle h, byte devIdx)
        {
            byte fName = GetFeature(h, FEAT_DEVICE_NAME);
            if (fName == 0) return "Logitech Mouse";

            byte[] rLen = Command(h, devIdx, fName, 0);
            if (rLen == null || rLen[4] == 0) return "Logitech Mouse";
            int len = rLen[4];
            var sb = new StringBuilder(len);
            for (int off = 0; off < len; off += 16)
            {
                byte[] rChunk = Command(h, devIdx, fName, 1, (byte)off);
                if (rChunk == null) break;
                int take = Math.Min(16, len - off);
                sb.Append(Encoding.ASCII.GetString(rChunk, 4, take));
            }
            string name = sb.ToString().Trim('\0', ' ');
            return string.IsNullOrEmpty(name) ? "Logitech Mouse" : name;
        }

        private void ReadBattery(SafeFileHandle h, MouseSnapshot snap)
        {
            // Preferred: 0x1004 Unified Battery (used by GPW2 & modern LIGHTSPEED mice)
            byte fUnified = GetFeature(h, FEAT_UNIFIED_BATTERY);
            if (fUnified != 0)
            {
                byte[] st = Command(h, _cachedDevIdx, fUnified, 1);
                if (st != null)
                {
                    snap.HasBattery = true;
                    snap.BatteryPercent = Math.Max(0, Math.Min(100, (int)st[4]));
                    snap.ChargingState = (st[6] <= 4) ? (ChargingState)st[6] : ChargingState.Unknown;
                    return;
                }
            }

            // Fallback: 0x1000 Legacy Battery Status
            byte fBat = GetFeature(h, FEAT_BATTERY_STATUS);
            if (fBat != 0)
            {
                byte[] st = Command(h, _cachedDevIdx, fBat, 0);
                if (st != null)
                {
                    snap.HasBattery = true;
                    snap.BatteryPercent = Math.Max(0, Math.Min(100, (int)st[4]));
                    snap.ChargingState = (st[6] == 1 || st[6] == 2) ? ChargingState.Recharging
                                       : (st[6] == 3 ? ChargingState.Full : ChargingState.Discharging);
                    return;
                }
            }

            // Fallback: 0x1001 Battery Voltage
            byte fVolt = GetFeature(h, FEAT_BATTERY_VOLTAGE);
            if (fVolt != 0)
            {
                byte[] st = Command(h, _cachedDevIdx, fVolt, 0);
                if (st != null)
                {
                    int mv = (st[4] << 8) | st[5];
                    snap.HasBattery = true;
                    snap.BatteryPercent = EstimatePercentFromVoltage(mv);
                    snap.ChargingState = ((st[6] & 0x80) != 0) ? ChargingState.Recharging : ChargingState.Discharging;
                }
            }
        }

        private static int EstimatePercentFromVoltage(int mv)
        {
            if (mv >= 4186) return 100;
            if (mv <= 3500) return 0;
            return Math.Max(0, Math.Min(100, (mv - 3500) * 100 / (4186 - 3500)));
        }

        private void ReadDpi(SafeFileHandle h, MouseSnapshot snap)
        {
            byte fDpi = GetFeature(h, FEAT_ADJUSTABLE_DPI);
            if (fDpi == 0) return;

            byte[] list = Command(h, _cachedDevIdx, fDpi, 1, 0x00);
            if (list != null)
            {
                // Format: [5..6]=min, [7..8]=(0xE000 | step), [9..10]=max
                int minDpi = (list[5] << 8) | list[6];
                int stepRaw = (list[7] << 8) | list[8];
                int maxDpi = (list[9] << 8) | list[10];
                if (minDpi > 0 && (stepRaw & 0xE000) == 0xE000 && maxDpi >= minDpi)
                {
                    snap.MinDpi = minDpi;
                    snap.DpiStep = stepRaw & 0x1FFF;
                    snap.MaxDpi = maxDpi;
                }
            }

            byte[] cur = Command(h, _cachedDevIdx, fDpi, 2, 0x00);
            if (cur != null)
            {
                snap.HasDpi = true;
                snap.CurrentDpi = (cur[5] << 8) | cur[6];
                snap.DefaultDpi = (cur[7] << 8) | cur[8];
            }
        }

        private void ReadReportRate(SafeFileHandle h, MouseSnapshot snap)
        {
            byte fRr = GetFeature(h, FEAT_REPORT_RATE);
            if (fRr == 0) return;

            byte[] list = Command(h, _cachedDevIdx, fRr, 0);
            if (list != null)
            {
                byte mask = list[4];
                if ((mask & 0x80) != 0) snap.SupportedReportRatesHz.Add(125);
                if ((mask & 0x08) != 0) snap.SupportedReportRatesHz.Add(250);
                if ((mask & 0x02) != 0) snap.SupportedReportRatesHz.Add(500);
                if ((mask & 0x01) != 0) snap.SupportedReportRatesHz.Add(1000);
            }

            byte[] cur = Command(h, _cachedDevIdx, fRr, 1);
            if (cur != null && cur[4] > 0)
            {
                snap.HasReportRate = true;
                snap.CurrentReportRateHz = 1000 / cur[4];
            }
        }

        private void ReadOnboardInfo(SafeFileHandle h, MouseSnapshot snap)
        {
            byte fOb = GetFeature(h, FEAT_ONBOARD_PROFILES);
            if (fOb == 0) return;

            byte[] desc = Command(h, _cachedDevIdx, fOb, 0);
            if (desc == null) return;

            snap.HasOnboardProfiles = true;
            snap.OnboardProfileFormat = desc[5];
            snap.OnboardProfileCount = desc[7];
            snap.OnboardSectorSize = (desc[11] << 8) | desc[12];

            byte[] mode = Command(h, _cachedDevIdx, fOb, 2);
            if (mode != null) snap.IsOnboardMode = (mode[4] == 1);

            byte[] curProf = Command(h, _cachedDevIdx, fOb, 4);
            if (curProf != null) snap.CurrentProfileSlot = (curProf[4] << 8) | curProf[5];

            if (snap.OnboardProfileFormat == 0x04 && (snap.OnboardSectorSize == 255 || snap.OnboardSectorSize == 256))
            {
                byte[] sec1 = ReadSector(h, fOb, 0x0001, snap.OnboardSectorSize);
                if (sec1 != null)
                {
                    if (sec1[0] > 0) snap.OnboardSlot1ReportRateHz = 1000 / sec1[0];
                    snap.OnboardSlot1DefaultIndex = sec1[1];
                    int[] dpis = new int[5];
                    for (int i = 0; i < 5; i++)
                        dpis[i] = sec1[3 + i * 2] | (sec1[4 + i * 2] << 8);
                    snap.OnboardSlot1Dpis = dpis;
                }
            }
        }

        private byte[] ReadSector(SafeFileHandle h, byte fOb, ushort sectorId, int sectorSize)
        {
            byte[] data = new byte[sectorSize];
            byte secHi = (byte)((sectorId >> 8) & 0xFF);
            byte secLo = (byte)(sectorId & 0xFF);

            int alignedEnd = (sectorSize / 16) * 16;
            for (int off = 0; off < alignedEnd; off += 16)
            {
                byte[] r = Command(h, _cachedDevIdx, fOb, 5, secHi, secLo, (byte)(off >> 8), (byte)(off & 0xFF));
                if (r == null) return null;
                Array.Copy(r, 4, data, off, 16);
            }

            if (alignedEnd < sectorSize)
            {
                // For 255-byte sectors, read overlapping 16 bytes starting at sectorSize - 16 (offset 239)
                int lastOff = sectorSize - 16;
                byte[] rLast = Command(h, _cachedDevIdx, fOb, 5, secHi, secLo, (byte)(lastOff >> 8), (byte)(lastOff & 0xFF));
                if (rLast == null) return null;
                Array.Copy(rLast, 4, data, lastOff, 16);
            }
            return data;
        }

        private byte[] Command(SafeFileHandle h, byte devIdx, byte featIdx, byte fnId, params byte[] args)
        {
            return CommandWithTimeout(h, devIdx, featIdx, fnId, 750, args);
        }

        private byte[] Command(SafeFileHandle h, byte devIdx, byte featIdx, byte fnId, byte a0, byte a1, byte a2, int timeoutMs)
        {
            return CommandWithTimeout(h, devIdx, featIdx, fnId, timeoutMs, new byte[] { a0, a1, a2 });
        }

        private byte[] CommandWithTimeout(SafeFileHandle h, byte devIdx, byte featIdx, byte fnId, int timeoutMs, byte[] args)
        {
            byte[] req = new byte[20];
            req[0] = REPORT_LONG;
            req[1] = devIdx;
            req[2] = featIdx;
            req[3] = (byte)(((fnId & 0x0F) << 4) | (SW_ID & 0x0F));
            if (args != null)
            {
                int copyLen = Math.Min(args.Length, 16);
                Array.Copy(args, 0, req, 4, copyLen);
            }

            if (!NativeHid.WriteReport(h, req, timeoutMs))
                return null;

            DateTime deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
            while (DateTime.UtcNow < deadline)
            {
                int remaining = (int)(deadline - DateTime.UtcNow).TotalMilliseconds;
                if (remaining <= 0) break;

                byte[] resp = NativeHid.ReadReport(h, 20, remaining);
                if (resp == null) return null;

                if (resp[0] != REPORT_LONG && resp[0] != 0x10) continue;
                if (resp[1] != devIdx) continue;

                // Exact match on feature index + function/swId byte
                if (resp[2] == featIdx && resp[3] == req[3])
                    return resp;

                // HID++ 2.0 error packet: [2]=0xFF, [3]=featIdx, [4]=fn|swId, [5]=errorCode
                if (resp[2] == 0xFF && resp[3] == featIdx && resp[4] == req[3])
                    return null;
            }
            return null;
        }

        public static ushort Crc16Ccitt(byte[] data, int length)
        {
            ushort crc = 0xFFFF;
            for (int i = 0; i < length; i++)
            {
                crc ^= (ushort)(data[i] << 8);
                for (int bit = 0; bit < 8; bit++)
                {
                    if ((crc & 0x8000) != 0)
                        crc = (ushort)((crc << 1) ^ 0x1021);
                    else
                        crc = (ushort)(crc << 1);
                }
            }
            return crc;
        }
    }
}
