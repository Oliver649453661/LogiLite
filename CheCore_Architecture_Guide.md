# CheCore Native C++20 Architecture Guide

本文档记录 **CheCore** 纯原生 C++20 零驱动硬件控制中心（整合 Logitech HID++ 2.0 鼠标 + Gigabyte 主板灯/风扇 + Asgard DDR5 内存灯）的双角色极简内存架构、硬件协议、安全护栏与液态毛玻璃渲染管线。

## 1. 双角色单可执行文件架构（后台 ~0.21 MB WS 核心原理）

整个工程静态编译为单个可执行文件（`dist\CheCore.exe`，~864 KB），静态导入表（IAT）仅链接最底层 8 个系统库（`kernel32 / user32 / gdi32 / shell32 / advapi32 / hid / setupapi / psapi`），在运行期按需拆分两种进程角色：

1. **常驻微守护进程（默认启动 / `--startup`）**：
   - 绝不加载 `d2d1.dll`、`dwrite.dll`、`dwmapi.dll`、`windowscodecs.dll`、`ole32.dll`、`oleaut32.dll`、WMI 或任何托管运行时。
   - 使用 4×4 超采样解析 SDF 软光栅直接生成托盘鼠标电量 `HICON`，主消息循环通过 `MsgWaitForMultipleObjects` 零额外线程监听 `Local\CheCore_ShowFlyout_Event`，单条 64 KB 栈 Win32 线程低频轮询 HID++ 2.0 鼠标电量，并维护 `Local\CheCore_Snapshot_Shm` Seqlock 共享内存快照与定期 `SetProcessWorkingSetSize(-1, -1)` 裁剪。
   - 实测常驻占用：**`Working Set = 0.207 MB (~212 KB)`，`Private = 2.023 MB`，重型 DLL = 0**。
2. **瞬态液态毛玻璃面板进程（`--panel`，及 `--apply-saved` / `--restore-safe` / CLI）**：
   - 点击托盘图标时由守护进程通过 `AllowSetForegroundWindow` 拉起，以 `Local\CheCore_Panel_Mutex` 防重入，读取共享内存后 `<20ms` 绘制首帧并并行异步刷新主板与鼠标状态。
   - 仅在 `--panel` 与 CLI 内通过 `LoadLibraryW` 动态加载 `dwmapi.dll`、`d2d1.dll`、`dwrite.dll`、`ole32.dll`、`oleaut32.dll`。
   - 失焦或按 `Esc` 关闭时，淡出窗口、排空双隔离硬件写队列、写回共享内存并通知守护进程后**立即退出进程**，将 100% 图形与 WMI 内存瞬时归还操作系统。

## 2. 源码模块布局（`src/`）

| 文件 | 职责 |
| :--- | :--- |
| `types.hpp` | 全量硬件快照、`AppConfig` 与 `#pragma pack(push, 1)` 跨进程 Seqlock 共享内存结构 `SharedSnapshotShm`（Magic `'CHC1'`）。 |
| `util.hpp` / `util.cpp` | UTF-8/UTF-16 转换、零依赖递归下降 JSON 解析/序列化、互斥锁（`Local\CheCore_Config_Mutex`）+ `ReplaceFileW` 原子配置落盘与损坏备份、管理员 ACL 加固的 `runtime\CheCore.exe` 计划任务 `CheCore_AutoStart` 校验、`SnapshotShmClient` 与 `TrimProcessMemory()`。 |
| `native_hid.hpp` / `native_hid.cpp` | 统一 Win32 HID 传输：同时支持同步 Feature Report（`VID_048D` 主板灯）与异步 Overlapped Interrupt Report（`VID_046D` 罗技 HID++ 2.0 20B 长报文，按 `OVERLAPPED` 精准 `CancelIoEx`），严格校验 `HidP_GetCaps == HIDP_STATUS_SUCCESS`。 |
| `hidpp_mouse.hpp` / `hidpp_mouse.cpp` | 罗技 HID++ 2.0 客户端：统一电量（`0x1004/0x1000/0x1001`）、DPI（`0x2201` + `0x8100 fn12` 板载档位索引同步）、回报率（`0x8060`）、带 CRC16-CCITT 全扇区回读校验的板载槽 1 烧录（`0x8100`）。 |
| `it5702_rgb.hpp` / `it5702_rgb.cpp` | 技嘉 `IT5701/IT5702` 64 字节 HID Feature Report 灯控：4 次重试校验 `0xCC` 与 `"IT"` 固件签名、8 区域 `0x20..0x27` 写色、`0x28` 应用、显式 `0x5E` 写入闪存与瞬态重试。 |
| `acpi_wmi.hpp` / `acpi_wmi.cpp` | 动态加载 COM/WMI 的 BIOS 原生 `root\wmi -> GSA1_ACPIMethod` 桥接与 `LastBootUpTime` 读取；Fail-Closed 全局总线互斥锁（`Global\Access_ISABUS.HTP.Method` / `Global\Access_SMBUS.HTP.Method`），严格校验 `SMBWriteByte/Word == 1` 并拦截 SPD/PMIC 写地址。 |
| `fan_controller.hpp` / `fan_controller.cpp` | `ITE IT8689E` 温控与 6 路风扇管理：RAII `ScopedPnpExit` 与 `ScopedEcBank` 保障退出复位、按 `LastBootUpTime` 持久化 `bios_baseline.json`、保存/恢复 Bank 2/3 Extra Vectors、多通道失败回滚、`CPU/CPU OPT/Pump` 仅允许硬件自主曲线（`>=25%`, `FullTemp<=80°C`）与 `RestoreSafeOnExit()`。 |
| `ram_rgb.hpp` / `ram_rgb.cpp` | DDR5 `ENE 6K5830`（`GSA1` Bus `2`，`0x71/0x73`）内存灯控：无 `QuickProbe` 安全识别 `AUDA0-E6K5`、`0x1C02` 读灯珠数、白名单寄存器与 SPD（`0x50..0x57`）/PMIC（`0x48..0x4F`）硬拦截、逐字节 `SMBWriteWord(0x00)` + `SMBWriteByte(0x01)`（规避 BIOS `SMBBlockWrite` 长度头不兼容）与 `R,B,G` 线序映射。 |
| `hardware_hub.hpp` / `hardware_hub.cpp` | 统一硬件协调器与 `--probe` JSON 诊断汇总。 |
| `tray_icon.hpp` / `tray_icon.cpp` | 零 GDI+/D2D 依赖的 4×4 超采样解析 SDF 软光栅托盘电池图标生成器（自动适配任务栏深/浅主题）。 |
| `tray_daemon.hpp` / `tray_daemon.cpp` | 极简常驻守护进程：`WM_TASKBARCREATED` 重建、`WM_SETTINGCHANGE` 实时切图标、安全 `WM_TIMER` 2.2s 休眠恢复、`WM_ENDSESSION` 安全风扇恢复、原生右键快捷菜单与瞬态 `--panel` 调度。 |
| `d2d_icons.hpp` | 19 枚统一 24×24 网格 Direct2D 双层矢量图标（1.75px 圆头描边，零 Emoji）。 |
| `d2d_panel.hpp` / `d2d_panel.cpp` | Windows 11 原生 DWM Acrylic（`DwmExtendFrameIntoClientArea(-1)` + `DWMSBT_TRANSIENTWINDOW` + `DWMWCP_ROUND` + 实时明暗联动，旧系统回退 `UpdateLayeredWindow`）叠加 Direct2D + DirectWrite **液态毛玻璃光学层**（RGB 联动内部极光焦散、128×128 蚀刻微颗粒、顶部曲面高光、磨砂玻璃胶囊控件、发光渐变滑条、对角棱镜折射描边、自绘 `#HEX`/DPI 输入框、双隔离硬件写队列与退出排空、离屏 HiDPI PNG 导出）。 |
| `main.cpp` / `resource.rc` / `CheCore.manifest` | Per-Monitor DPI v2、单实例优先唤起、`--wait-pid` 提权交接及全套 CLI 工具。 |
| `scripts/generate-icon.ps1` | 生成 Che 家族 PC 硬件驱动多分辨率图标（`assets/CheCore.ico` 16–256px + `assets/CheCore.png` 512px）。 |

## 3. 并发与安全不变量

1. **零第三方内核驱动**：全程仅调用 Win32 HID API 与技嘉主板出厂 BIOS 自带 ACPI WMI 方法。
2. **总线隔离与 Fail-Closed**：`--panel` 内主板 `GSA1` 写队列与鼠标 USB HID 写队列完全隔离串行；拿不到系统总线互斥锁时直接中止报错，绝不裸奔读写寄存器。
3. **散热红线与退出保护**：`CPU / CPU OPT / Pump` 严禁定速；若会话内曾对机箱风扇启用过定速，守护进程退出或系统关机（`WM_ENDSESSION`）时自动调用 `--restore-safe` 恢复硬件自主温控曲线。
4. **提权自启防篡改**：`HIGHEST` 计划任务 `CheCore_AutoStart` 强制指向仅 `SYSTEM/Administrators` 可写的 `runtime\CheCore.exe`，并在注册前后执行 NTFS DACL 与计划任务 XML 双重校验。
