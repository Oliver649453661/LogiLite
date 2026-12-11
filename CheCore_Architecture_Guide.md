# CheCore Native C++20 Architecture Guide

本文档记录 **CheCore** 纯原生 C++20 零驱动硬件控制中心（整合 Logitech HID++ 2.0 鼠标 + Gigabyte 主板灯/风扇 + DDR5 内存灯）的双角色极简内存架构、硬件协议、无损性能优化、Liquid Glass 渲染管线与安全护栏。

## 1. 双角色单可执行文件架构

整个工程采用 `-std=c++20 -O3 -flto=auto -fno-rtti -static` 静态编译为单个可执行文件（`dist\CheCore.exe`，~910 KB），静态导入表（IAT）仅链接最底层 8 个系统库（`kernel32 / user32 / gdi32 / shell32 / advapi32 / hid / setupapi / psapi`），在运行期按需拆分两种进程角色：

1. **常驻微守护进程（默认启动 / `--startup`）**：
   - 绝不加载 `d2d1.dll`、`dwrite.dll`、`dwmapi.dll`、`windowscodecs.dll`、`ole32.dll`、`oleaut32.dll`、WMI 或任何托管运行时。
   - 使用 4×4 超采样解析 SDF 软光栅直接生成托盘鼠标电量 `HICON`（按签名脏检测防冗余图标重绘），主消息循环通过 `MsgWaitForMultipleObjects` 零额外线程监听 `Local\CheCore_ShowFlyout_Event`，单条 64 KB 栈 Win32 线程低频轮询 HID++ 2.0 鼠标电量并首次缓存计划任务自启状态到共享内存；面板打开期间自动避让后台鼠标轮询。
   - 实测常驻占用：**`Working Set ≈ 280 KB`，`Private ≈ 2.07 MB`，重型 DLL = 0**。
2. **瞬态液态毛玻璃面板进程（`--panel`，及 `--apply-saved` / `--refresh-mb` / `--restore-safe` / CLI）**：
   - 点击托盘图标时由守护进程通过 `AllowSetForegroundWindow` 拉起，以 `Local\CheCore_Panel_Mutex` 防重入。首帧直接从 `Local\CheCore_Snapshot_Shm` 渲染（含缓存的 `autoStartState`，无需阻塞运行 `schtasks.exe`）。
   - 采用单一 `ID2D1DCRenderTarget(D2D1_RENDER_TARGET_TYPE_SOFTWARE)` 永久绑定 `224 px` 固定瓦片 DIB（彻底规避重复 `BindDC` 导致的 `D3D10Warp` 暂存堆增长与 WIC/COM 依赖），配合 18 组预缓存光学渐变笔刷、`IconGeometryCache`、256 槽 O(1) 哈希 `TextLayoutCache` 与 16 字形 `MonoDigitFontCache`，以及直接像素光标闪烁与像素移位滚动。
   - 空闲后执行两级内存回收：`1.5s` 释放 RenderTarget 并裁剪工作集（`~196 KB WS`，`<5 ms` 唤醒）；`30s` 深度休眠卸载 `d2d1.dll` / `dwrite.dll`（`~192 KB WS`，`GfxDlls = NONE`）。失焦或按 `Esc` 立即关闭窗口、同线程释放 WMI COM、排空硬件队列并退出，100% 归还系统内存。

## 2. 源码模块布局（`src/` & `scripts/`）

| 文件 | 职责 |
| :--- | :--- |
| `types.hpp` | 全量硬件快照、`AppConfig` 与 `#pragma pack(push, 4)` 跨进程 Seqlock 共享内存结构 `SharedSnapshotShm`（Magic `'CHC1'`，含 `autoStartState` 缓存与 `fanManualOverrideActive` 动态状态）。 |
| `util.hpp` / `util.cpp` | UTF-8/UTF-16 转换、零依赖递归下降 JSON 解析/序列化、缓存 `IsAdministrator()`/`GetExeDir()`、`Local\CheCore_Config_Mutex` + `ReplaceFileW` 原子配置落盘与损坏备份、管理员 ACL 加固的 `runtime\CheCore.exe` 计划任务 `CheCore_AutoStart` 校验、`SnapshotShmClient` 与 `TrimProcessMemory()`。 |
| `native_hid.hpp` / `native_hid.cpp` | 统一 Win32 HID 传输：同步 Feature Report（`VID_048D` 主板灯）与异步 Overlapped Interrupt Report（`VID_046D` 罗技 HID++ 2.0 20B 长报文，按 `OVERLAPPED` 精准 `CancelIoEx`），复用线程本地 `Event` 消除句柄抖动，并在枚举阶段按 `vid_` 字符串预过滤。 |
| `hidpp_mouse.hpp` / `hidpp_mouse.cpp` | 罗技 HID++ 2.0 客户端：跨进程 `Local\CheCore_Mouse_Hid_Mutex` 防护、持久句柄免多余 Ping、LIGHTSPEED 静止态二次 Ping 唤醒、单包 Slot 1 头部缓存、统一电量（`0x1004/0x1000/0x1001`）、DPI（`0x2201` + `0x8100 fn12`）、回报率（`0x8060`）与带 CRC16-CCITT 全扇区回读校验的板载槽 1 烧录（`0x8100`）。 |
| `it5702_rgb.hpp` / `it5702_rgb.cpp` | 技嘉 `IT5701/IT5702` 64 字节 HID Feature Report 灯控：持久句柄、状态去重跳过、4 次重试校验 `0xCC` 与 `"IT"` 固件签名、8 区域 `0x20..0x27` 写色、`0x28` 应用、显式 `0x5E` 写入闪存与瞬态重试。 |
| `acpi_wmi.hpp` / `acpi_wmi.cpp` | 动态加载 COM/WMI 的 BIOS 原生 `root\wmi -> GSA1_ACPIMethod` 桥接：同线程 COM 亲和退出（`ShutdownOnCurrentThread()`）、`NtQuerySystemInformation(3)` 亚微秒启动会话 ID、预缓存 BSTR/方法输入实例与 `IWbemObjectAccess` 属性句柄直写、`PIOWrite8` 免输出对象；Fail-Closed 全局总线互斥锁（`Global\Access_ISABUS.HTP.Method` / `Global\Access_SMBUS.HTP.Method`），严格校验 `SMBWriteByte/Word == 1` 并拦截 SPD/PMIC 写地址。 |
| `fan_controller.hpp` / `fan_controller.cpp` | `ITE IT8689E` 温控与 6 路风扇管理：RAII `ScopedPnpExit` 与 `EcBankSession` 追踪式 Bank 切换、同启动周期 `bios_baseline.json` 快速附着、30s 寄存器状态缓存（常规遥测仅 ~24 次 WMI RPC）、保存/恢复 Bank 2/3 Extra Vectors、保留 `Bank 2 0x1C` 低 4 位硬件平滑时钟并强制清 `sg+4` bit7 + 回读校验、多通道失败自动回滚、`CPU/CPU OPT/Pump` 仅允许硬件自主曲线（`>=25%`, `FullTemp<=80°C`）与 `RestoreSafeOnExit()`。 |
| `ram_rgb.hpp` / `ram_rgb.cpp` | DDR5 `ENE 6K5830`（`GSA1` Bus `2`，`0x71/0x73`）内存灯控：无 `QuickProbe` 安全识别 `AUDA0-E6K5`、`0x1C02` 读灯珠数、状态去重、白名单寄存器与 SPD（`0x50..0x57`）/PMIC（`0x48..0x4F`）硬拦截、栈缓冲逐字节 `SMBWriteWord(0x00)` + `SMBWriteByte(0x01)` 与 `R,B,G` 线序映射。 |
| `hardware_hub.hpp` / `hardware_hub.cpp` | 统一硬件协调器：鼠标与主板并行探测（`ReadFullSnapshot`）、主板 USB HID 与内存 SMBus 双总线并行刷灯（`ApplyLighting`）、`ShutdownWmi()` 同线程收尾与 `--probe` JSON 诊断汇总。 |
| `tray_icon.hpp` / `tray_icon.cpp` | 零 GDI+/D2D 依赖的 4×4 超采样解析 SDF 软光栅托盘电池图标生成器（自动适配任务栏深/浅主题）。 |
| `tray_daemon.hpp` / `tray_daemon.cpp` | 极简常驻守护进程：`WM_TASKBARCREATED` 重建、`WM_SETTINGCHANGE` 实时切图标、安全 `WM_TIMER` 2.2s 休眠恢复、`WM_ENDSESSION` 安全风扇恢复、原生右键快捷菜单与瞬态 `--panel` 调度。 |
| `d2d_icons.hpp` | 19 枚统一 24×24 网格 Direct2D 双层矢量图标与预构建几何缓存（`IconGeometryCache`，零 Emoji）。 |
| `d2d_panel.hpp` / `d2d_panel.cpp` | Windows 11 DWM Acrylic 与旧系统分层窗口，固定瓦片 Direct2D 渲染、阻尼弹簧物理动效、乐观状态与代次防回盖、局部脏区动画保护、两级空闲休眠、自绘 `#HEX`/DPI 输入框、HiDPI PNG 导出与 `--bench-ui`。 |
| `main.cpp` / `resource.rc` / `CheCore.manifest` | Per-Monitor DPI v2、单实例优先唤起、`--wait-pid` 提权交接及全套 CLI 与基准工具。 |
| `scripts/deploy-runtime.ps1` | 管理员 UAC 安全部署脚本：向常驻进程发送 `WM_APP_EXIT_DAEMON` 优雅退出、备份旧版、校验 `SHA-256` 替换 `runtime\CheCore.exe` 并通过计划任务脱离父 Job Object 拉起。 |
| `scripts/generate-icon.ps1` | 生成 Che 家族 PC 硬件驱动多分辨率图标（`assets/CheCore.ico` 16–256px + `assets/CheCore.png` 512px）。 |

## 3. 并发、线程亲和与安全不变量

1. **零第三方内核驱动**：全程仅调用 Win32 HID API 与技嘉主板出厂 BIOS 自带 ACPI WMI 方法。
2. **总线隔离、跨进程互斥与 Fail-Closed**：`--panel` 内主板 `GSA1` 写队列与鼠标 USB HID 写队列完全隔离串行；ISA/SMBus 总线拿不到系统锁时直接中止；多进程访问罗技接收器统一经 `Local\CheCore_Mouse_Hid_Mutex` 串行保护。
3. **COM 线程亲和安全**：`AcpiWmiBridge` 严禁跨线程释放 WMI 代理或调用 `CoUninitialize()`；`MbWorkerLoop()` 退出前必须同线程执行 `ShutdownWmi()`，杜绝面板关闭时 `0xC0000005` 闪退。
4. **散热红线与退出保护**：`CPU / CPU OPT / Pump` 严禁定速，`sg+4` 强制清 bit7 并做回读校验；若会话内曾对机箱风扇启用过定速，守护进程退出或系统关机（`WM_ENDSESSION`）时自动调用 `--restore-safe` 恢复硬件自主温控曲线。
5. **提权自启防篡改**：`HIGHEST` 计划任务 `CheCore_AutoStart` 强制指向仅 `SYSTEM/Administrators` 可写的 `runtime\CheCore.exe`，并在注册前后执行 NTFS DACL 与计划任务 XML 双重校验。
