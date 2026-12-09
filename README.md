<p align="center">
  <img src="assets/CheCore.png" width="120" height="120" alt="CheCore Icon" />
</p>

<h1 align="center">CheCore</h1>

<p align="center">
  <strong>纯原生 C++20 零驱动 PC 硬件与外设轻量控制中心</strong><br/>
  集罗技 HID++ 2.0 鼠标 · 技嘉主板 ARGB (`IT5701`) · 主板风扇温控 (`IT8689E`) · DDR5 内存灯 (`ENE 6K5830`) 于一体<br/>
  <strong>后台常驻仅 ~0.21 MB Working Set · Windows 11 原生液态毛玻璃 · 单个 ~864 KB 独立可执行文件</strong>
</p>

---

**CheCore** 是 **Che 家族** 的轻量硬件控制核心（由早期的 `LogiLite` 与 `AorusLite` 整合演进并全面重写为纯原生 C++20），旨在彻底取代臃肿的 **Logitech G HUB** 与 **Gigabyte Control Center（GCC）**：

- **零第三方内核驱动（`.sys`）**：鼠标与主板灯直连 Win32 HID API，风扇与 DDR5 内存灯经技嘉出厂 BIOS 原生 `root\wmi -> GSA1_ACPIMethod` 控制。
- **零重型后台运行时**：采用**双角色单 EXE 架构**，常驻托盘守护进程完全不加载 `.NET`、WPF、Electron、Direct2D、DirectWrite、COM、WMI 或 DWM；仅在点击托盘时瞬态拉起 `--panel`，关闭即刻退出并 100% 归还系统内存。
- **单托盘高分图标**：托盘区域仅保留一个 4×4 超采样解析 SDF 绘制的**单色鼠标电量图标**（自动适配任务栏明暗、充电闪电、低电红警与休眠斜线）。

## 后台常驻内存实测对比

| 方案 | 后台常驻 Working Set | 后台常驻 Private Bytes | 后台加载重型 DLL / 运行时 | 关闭面板后内存回收 |
| :--- | :---: | :---: | :--- | :--- |
| 官方 GCC + Logitech G HUB | ~350–600 MB | ~300–550 MB | .NET / Electron / CEF / 多后台服务 | 长期驻留不释放 |
| 过渡版 C# / .NET 4.8 WPF | 62.02 MB（展开后 ~95 MB） | 43.34 MB | CLR + WPF + Direct3D + WMI | 长期滞留进程 |
| **CheCore 纯原生 C++20** | **0.207 MB（~212 KB）** | **2.023 MB** | **0 个**（零 D2D/DWrite/DWM/COM/WMI/CLR） | **100% 即刻归还系统**（回落至 ~212 KB） |

## 界面预览（Windows 11 液态毛玻璃 · 从下到上五段式单底盘）

实机自动启用 Windows 11 原生 GPU 级 **`DWMWA_SYSTEMBACKDROP_TYPE = DWMSBT_TRANSIENTWINDOW`** 实时毛玻璃模糊（旧系统优雅回退分层半透明），叠加 Direct2D 液态磨砂光学层（跟随主板灯色动态折射的内部极光焦散、128×128 蚀刻磨砂微颗粒、曲面顶部高光、半透明磨砂胶囊、发光渐变滑条与对角棱镜折射描边）。点击托盘图标后 `<20ms` 呈现，按右下角光标热区**从下到上**排布：

1. **鼠标电量与状态**（最下，紧贴托盘）：设备名、无线/有线/休眠状态、等宽实时电量百分比与矢量电池胶囊，附带开机静默自启、状态回显、刷新、明暗切换与退出工具条。
2. **DPI 拖动条与预设**（倒数第二）：400–6400 像素级对齐刻度滑块、5 档预设快捷切换、可展开的 100–25600 精确输入与存入槽位。
3. **反馈**（中间）：125 / 250 / 500 / 1000 Hz 回报率、硬件板载/主机模式切换、以及带 CRC16-CCITT 全扇区回读校验的板载槽位 1 写入。
4. **主板风扇**（次上）：`CPU / 主板 / VRM / PCH` 实时温度、`BIOS / 静音 / 标准 / 性能 / 满速` 档位与 2 列在线风扇卡片（内嵌 2px 负载细条）；点击任意通道展开硬件智能温控曲线 / 机箱定速精调抽屉（`CPU / CPU OPT / Pump` 强制自主温控保护，下限 25%）。
5. **主板灯光**（最上）：`IT5701` 5 种灯效模式、8 枚色块 + 行内 `#RRGGBB` 胶囊输入、亮度/动态速度调节、总开关、闪存写入，以及 DDR5 内存条同步/独立调色与独立开关。

| Obsidian Liquid Glass（深色） | Porcelain Crystal Glass（浅色） | 精调抽屉展开态 |
| :---: | :---: | :---: |
| ![Dark Preview](assets/preview-dark.png) | ![Light Preview](assets/preview-light.png) | ![Expanded Preview](assets/preview-dark-expanded.png) |

## 已实机核验硬件

- **鼠标**：Logitech `PRO X Wireless`（`VID_046D&PID_C547`，纯用户态 HID++ 2.0 20 字节异步报告）
- **主板灯光**：`Gigabyte B650M AORUS ELITE AX ICE` — `ITE IT5701-GIGABYTE V4.0.30.2`（`VID_048D&PID_5702`，HID Feature Report 64B）
- **主板风扇**：`ITE IT8689E`（EC `0x0A45/0x0A46`，经 BIOS 原生 `root\wmi -> GSA1_ACPIMethod` 读写）
- **内存条灯光**：阿斯加特女武神 DDR5 ×2（`GSA1` Bus `2`，`0x71 / 0x73`，`AUDA0-E6K5-0101` / `ENE 6K5830`）

## 构建与运行

需要 Windows 10/11 (x64) 与 MinGW-w64 GCC 13+（支持 C++20，脚本自动检索 `PATH`、`rtools45` 或 `msys64`）：

```powershell
# 编译单个静态链接原生可执行文件 -> .\dist\CheCore.exe
.\build.ps1

# 启动桌面托盘控制中心（首次运行建议同意 UAC 以启用风扇与内存灯控制）
.\dist\CheCore.exe
```

> **开机静默自启**：点击面板左下角「自启」开关后，应用会将自身部署到受管理员 NTFS ACL 保护的 `runtime\CheCore.exe` 并注册 `HIGHEST` 计划任务 `CheCore_AutoStart`，开机静默驻留且无 UAC 弹窗。

## CLI 命令

```powershell
.\dist\CheCore.exe --probe [--out probe.json]           # 探测鼠标、主板灯光、风扇与 DDR5 内存
.\dist\CheCore.exe --set-dpi 4800                       # 设置鼠标 DPI (100..25600, 步进 50)
.\dist\CheCore.exe --set-rate 1000                      # 设置鼠标回报率 (125|250|500|1000)
.\dist\CheCore.exe --lights-off | --lights-on           # 一键关闭/开启主板与内存全部灯光
.\dist\CheCore.exe --rgb Static "#DCEEFF" 85 [--save]   # 设置灯效（--save 写入主板闪存）
.\dist\CheCore.exe --fan-profile Standard               # 切换风扇档位 (Bios|Silent|Standard|Turbo|Full)
.\dist\CheCore.exe --diag-ram "#FF9F0A"                 # 诊断并验证 ENE DDR5 内存灯写入回读
.\dist\CheCore.exe --render-preview out.png dark [--expanded]
```

## 架构文档与许可

- 详细硬件协议、并发安全不变量与内存架构请参阅 [CheCore_Architecture_Guide.md](CheCore_Architecture_Guide.md)。
- 基于 [MIT License](LICENSE) 开源。
