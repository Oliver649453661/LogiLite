<p align="center">
  <img src="assets/LogiLite.png" width="96" alt="LogiLite Icon" />
</p>

<h1 align="center">LogiLite</h1>

<p align="center">
  <strong>A ~140 KB zero-bloat, Apple-inspired native Windows replacement for Logitech G HUB.</strong><br/>
  Pure HID++ 2.0 · Zero background services · Zero virtual drivers · Zero external runtime dependencies
</p>

<p align="center">
  <img src="assets/preview-light.png" width="320" alt="LogiLite Light Mode" />
  <img src="assets/preview-dark.png" width="320" alt="LogiLite Dark Mode" />
</p>

---

## Why LogiLite?

Logitech G HUB installs **~3.6 GB** of binaries and self-redownloading update caches, two background Windows services, four resident processes, and a virtual HID keyboard driver — just to check mouse battery and adjust DPI/polling rate.

**LogiLite** talks directly to your Logitech LIGHTSPEED wireless (or wired USB) mouse using the public **HID++ 2.0** standard over native Win32 HID I/O:

- **Single native executable (~140 KB with embedded multi-res icon)** — compiles in `< 1s` with Windows' built-in `.NET Framework 4.8` `csc.exe`, requiring zero external SDKs or installers.
- **Anti-cheat friendly** — pure user-mode `CreateFile` / `HidD_*` / `WriteFile` / `ReadFile`. No kernel drivers, no virtual input devices, no hooks.
- **Apple Control Center aesthetic** — pure WPF vector DIP layout (razor-sharp at 100%–200% DPI), auto-follows Windows Light/Dark mode, icon-first UI with hover tooltips, and a clean monochrome system-tray battery icon sized cleanly for Windows 11.
- **Verified Hardware Onboard Flash Writer** — safely writes 5 DPI stages, default boot DPI, and polling rate into hardware Onboard Profile Slot 1 with **CRC16-CCITT** verification and byte-for-byte readback check, preserving all existing button mappings.

> Hardware verified on **Logitech G PRO X SUPERLIGHT (`PRO X Wireless`, `VID_046D&PID_C547`, `HID++ 4.2`)**; dynamically queries HID++ 2.0 feature indices (`0x0000`–`0x8100`) for broad compatibility with modern Logitech G mice.

## Features

- **System Tray Monochrome Battery Icon**: Visual horizontal battery fill matching light/dark Windows taskbar themes (charging accent + bolt, low-battery red warning, sleep indicator).
- **Live DPI Switching**: 5 customizable segmented presets + smooth slider + exact input (`100–25600 DPI`, step `50`) + save-to-slot.
- **Polling Rate**: One-click `125 / 250 / 500 / 1000 Hz` switching.
- **Onboard Memory Control**: Toggle Hardware Onboard Mode vs. Host Mode, inspect Slot 1 flash values, and flash your presets directly into mouse hardware memory.
- **Portable Configuration**: Stores `config.json` next to `LogiLite.exe` (never pollutes `C:\AppData` or `C:\ProgramData`). Optional clean HKCU `Run` auto-start switch.
- **CLI Diagnostic Mode**:
  ```powershell
  LogiLite.exe --probe              # Print live JSON hardware snapshot
  LogiLite.exe --set-dpi 4800       # Set sensor DPI
  LogiLite.exe --set-rate 1000      # Set polling rate (Hz)
  LogiLite.exe --flash-onboard      # Flash config.json presets to Slot 1 & enable Onboard Mode
  ```

## Quick Build (Windows 10 / 11)

No Visual Studio or .NET SDK download needed — Windows includes `csc.exe` out of the box:

```powershell
git clone https://github.com/Oliver649453661/LogiLite.git
cd LogiLite
powershell -ExecutionPolicy Bypass -File .\build.ps1
Start-Process .\dist\LogiLite.exe
```

## Architecture & Protocol Notes

See [LogiLite_Architecture_Guide.md](LogiLite_Architecture_Guide.md) for the full module layout and HID++ 2.0 feature breakdown (`0x0005`, `0x1004`/`0x1000`/`0x1001`, `0x2201`, `0x8060`, `0x8100`).

## License

[MIT](LICENSE)
