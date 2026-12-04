# LogiLite Architecture & HID++ 2.0 Protocol Guide

## Overview

`LogiLite` is a zero-dependency, single-file native Windows utility (~140 KB including embedded multi-resolution icon) written in C# (WPF + Win32 P/Invoke) and compiled directly with Windows' built-in `.NET Framework 4.8` compiler (`csc.exe`).

## Repository Layout

```text
LogiLite/
├── build.ps1                      # One-command native x64 build (csc.exe + embedded .ico)
├── README.md                      # Project overview and usage
├── LogiLite_Architecture_Guide.md # This architecture & protocol reference
├── LICENSE                        # MIT License
├── assets/
│   ├── LogiLite.ico               # 7-layer PNG-in-ICO (16, 24, 32, 48, 64, 128, 256 px)
│   ├── LogiLite.png               # 256x256 master emblem
│   ├── preview-light.png          # 150% DPI Light Mode screenshot
│   └── preview-dark.png           # 150% DPI Dark Mode screenshot
├── scripts/
│   └── generate-icon.ps1          # Reproducible pure-WPF icon generator
└── src/
    ├── AssemblyInfo.cs            # Win32 executable version & product metadata
    ├── NativeHid.cs               # Win32 SetupAPI / HID / overlapped async I/O
    ├── HidppProtocol.cs           # HID++ 2.0 feature discovery, telemetry, DPI/rate & onboard flash
    ├── AppConfig.cs               # Portable config.json & optional HKCU Run startup entry
    ├── AppleIcons.cs              # 24x24 dual-layer SF-Symbols-inspired vector icon library
    ├── TrayIconRenderer.cs        # Monochrome DPI-matched horizontal taskbar battery icon
    ├── FlyoutWindow.cs            # Pure WPF Apple Control Center popover (auto Light/Dark)
    ├── TrayAppContext.cs          # Tray controller, polling, power-resume recovery & alerts
    └── Program.cs                 # Single-instance entry point + headless CLI commands
```

## HID++ 2.0 Protocol Implementation

All device communication uses standard user-mode Win32 HID (`CreateFile` with `FILE_SHARE_READ | FILE_SHARE_WRITE`, `HidD_*`, and `FILE_FLAG_OVERLAPPED` `WriteFile`/`ReadFile`) on Logitech's vendor-defined long-report endpoint (`VID_046D`, `UsagePage = 0xFF00`, 20-byte report ID `0x11`):

| Feature ID | Feature Name | Usage in LogiLite |
| :---: | :--- | :--- |
| `0x0000` | `IRoot` | Protocol version ping & dynamic feature index lookup |
| `0x0005` | `DeviceName` | Reads hardware model name (e.g. `PRO X Wireless`) |
| `0x1004` | `UnifiedBattery` | Exact battery percentage (`0–100%`) & charging state (with `0x1000` / `0x1001` fallbacks) |
| `0x2201` | `AdjustableDpi` | Dynamic min/max/step discovery + live sensor DPI read/write |
| `0x8060` | `ReportRate` | Supported polling-rate bitmask + live `125 / 250 / 500 / 1000 Hz` switching |
| `0x8100` | `OnboardProfiles` | Hardware Onboard vs. Host mode toggle + safe Slot 1 read-modify-write |

### Safe Onboard Profile Flash Sequence (`0x8100`)

Before touching onboard flash memory (Format `0x04`, 255/256-byte sectors):
1. Reads the entire existing Sector 1 (handling 255-byte sectors via overlapping final 16-byte read at offset `239`) and verifies its existing big-endian **CRC16-CCITT** (`poly = 0x1021`, `init = 0xFFFF`). Aborts immediately if mismatched.
2. Patches **only** Byte `0` (report rate ms), Byte `1` (default DPI index), and Bytes `3..12` (5 little-endian uint16 DPI levels), preserving all existing button mappings and metadata untouched.
3. Recomputes CRC16-CCITT into the final 2 bytes, writes via `fn6` (`memoryAddrWrite`) → `fn7` (`memoryWrite`) → `fn8` (`memoryWriteEnd`), and verifies the flash sector byte-for-byte via readback before enabling Onboard Mode.
