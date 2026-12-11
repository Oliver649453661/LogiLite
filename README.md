<p align="center">
  <img src="assets/CheCore.png" width="120" height="120" alt="CheCore Icon" />
</p>

<h1 align="center">CheCore</h1>

<p align="center">
  <strong>纯原生 C++20 零驱动 PC 硬件与外设轻量控制中心</strong><br/>
  集罗技 HID++ 2.0 鼠标 · 技嘉主板 ARGB (<code>IT5701</code>) · 主板风扇温控 (<code>IT8689E</code>) · DDR5 内存灯 (<code>ENE 6K5830</code>) 于一体<br/>
  <strong>常驻仅 ~280 KB Working Set · Liquid Glass 液态毛玻璃动效 · 单个 ~910 KB 独立可执行文件</strong>
</p>

---

**CheCore** 是 **Che 家族** 的轻量硬件控制核心（由 `LogiLite` 与 `AorusLite` 整合演进并全面重写为纯原生 C++20），彻底取代臃肿的 **Logitech G HUB** 与 **Gigabyte Control Center（GCC）**：

- **零第三方内核驱动（`.sys`）**：鼠标与主板灯直连 Win32 HID API，风扇与 DDR5 内存灯经技嘉出厂 BIOS 原生 `root\wmi -> GSA1_ACPIMethod` 控制，全程遵循 Fail-Closed 系统总线互斥锁与 SPD/PMIC 写地址硬拦截。
- **双角色单 EXE 零重型常驻**：常驻托盘守护进程静态导入表仅链接 8 个最底层系统库，绝不加载 `.NET`、WPF、Electron、Direct2D、DirectWrite、COM、WMI 或 DWM；点击托盘时瞬态拉起 `--panel`，失焦或按 `Esc` 立即退出并 100% 归还系统内存。
- **Liquid Glass 光学控件与极速渲染**：采用 Windows 11 原生 DWM Acrylic + 固定 `224 px` 零重绑 `ID2D1DCRenderTarget(SOFTWARE)` 渲染管线、阻尼谐振弹簧物理动效、18 组光学渐变笔刷缓存、16 字形零分配等宽数字缓存、直接像素光标与像素移位滚动，局部交互达 **2,500–3,500 FPS**，面板空闲自动两级休眠卸载全部图形 DLL。
- **硬件自主平滑温控与双总线并行**：针对 `ITE IT8689E` 保留 BIOS `Bank 2 0x1C` 硬件 PWM 平滑时钟并配合 `Delta` 迟滞与静默高温平台；WMI 采用 `IWbemObjectAccess` 属性句柄直写、`PIOWrite8` 免输出对象与 `NtQuerySystemInformation` 微秒级启动会话校验；主板 USB HID 与内存 SMBus 双总线并行刷灯。

## 性能与内存实测

| 维度 | 实测指标（Windows 11 x64 · 144 DPI） |
| :--- | :--- |
| 官方 GCC + Logitech G HUB（对比参考） | 后台常驻 ~350–600 MB Working Set，多服务常驻不释放 |
| **CheCore 常驻托盘守护进程** | **`~280 KB Working Set` / `~2.07 MB Private`**，重型图形/COM/WMI DLL = **0 个** |
| **面板进程空闲休眠** | `1.5s` 软裁剪 **`~196 KB WS`**（`<5 ms` 唤醒）；`30s` 深度休眠 **`~192 KB WS`**（`GfxDlls = NONE`）；关闭即刻退出 100% 归还 |
| **UI 局部渲染响应** | 滑块 `335–395 us`（`2,530–2,990 FPS`）、分段胶囊 `338 us`（`2,960 FPS`）、快速滚动 `349 us`（`2,865 FPS`）、光标闪烁 `0.043 us` |
| **零驱动硬件总线** | 内核 `BootSessionId` `0.8 us`；EC 热轮询 ~24 次 WMI RPC（原 208 次）；HID++ 觉醒态 `--probe` `~159 ms`、双总线并行热轮询 `~37 ms` |

## 界面预览（Windows 11 液态毛玻璃 · 从下到上五段式单底盘）

Windows 11 使用 **`DWMWA_SYSTEMBACKDROP_TYPE = DWMSBT_TRANSIENTWINDOW`** 提供实时桌面模糊，旧系统自动回退分层半透明窗口。面板从 Seqlock 共享内存首帧直出（含缓存自启状态，零启动阻塞），按右下角托盘光标热区**从下到上**排布：

1. **鼠标状态与工具栏**（最下，紧贴托盘）：设备名、无线/有线/休眠状态、实时电量与矢量电池胶囊；下方集成开机静默自启开关、状态回显与三联液态玻璃按钮组（重探刷新 / 深浅外观 / 退出）。
2. **精密 DPI 控制**（倒数第二）：400–6400 像素级刻度滑块、5 档预设快捷切换（乐观即时滑轨反馈）、可展开的 100–25600 精确输入与存入预设槽位。
3. **反馈与板载内存**（中间）：125 / 250 / 500 / 1000 Hz 回报率、板载/主机模式切换，以及带 CRC16-CCITT 全扇区回读校验的板载槽位 1 写入。
4. **主板风扇**（次上）：`CPU / 主板 / VRM / PCH` 实时温度、`BIOS / 静音 / 标准 / 性能 / 满速` 档位与 2 列风扇卡片；点击任意通道展开硬件曲线 / 机箱定速精调抽屉（`CPU / CPU OPT / Pump` 强制硬件自主温控，下限 `25%`、满速上限 `≤ 80°C`）。
5. **主板灯光与 DDR5 内存灯**（最上）：`IT5701` 5 种灯效、8 枚色块 + 行内 `#RRGGBB` 输入、亮度/动态速度调节、一键总开关、闪存写入，以及 DDR5 内存条同步/独立调色与独立开关。

| Obsidian Liquid Glass（深色） | Porcelain Crystal Glass（浅色） | 精调抽屉展开态 |
| :---: | :---: | :---: |
| ![Dark Preview](assets/preview-dark.png) | ![Light Preview](assets/preview-light.png) | ![Expanded Preview](assets/preview-dark-expanded.png) |

## 已实机核验硬件

- **平台**：AMD Ryzen 7 7700 + `Gigabyte B650M AORUS ELITE AX ICE`（BIOS `F41`）+ AMD Radeon RX 7900 XT
- **鼠标**：Logitech `PRO X Wireless`（`VID_046D&PID_C547`，纯用户态 HID++ 2.0 20 字节异步报告 + LIGHTSPEED 静止态二次 Ping 唤醒）
- **主板灯光**：`ITE IT5701-GIGABYTE V4.0.30.2`（`VID_048D&PID_5702`，HID Feature Report 64B）
- **主板风扇**：`ITE IT8689E`（EC `0x0A45/0x0A46`，经 BIOS 原生 `root\wmi -> GSA1_ACPIMethod` 读写）
- **内存条灯光**：阿斯加特女武神 DDR5 ×2（`GSA1` Bus `2`，`0x71 / 0x73`，`AUDA0-E6K5-0101` / `ENE 6K5830`）

## 构建、运行与安全部署

需要 Windows 10/11 (x64) 与 MinGW-w64 GCC 13+（支持 C++20，构建脚本自动检索 `rtools45`、`msys64` 或 `PATH`）：

```powershell
# 1. 编译单个静态链接原生可执行文件 (-O3 -flto -fno-rtti) -> .\dist\CheCore.exe
.\build.ps1

# 2. 直接运行测试
.\dist\CheCore.exe

# 3. 安全升级替换受管理员 ACL 保护的 runtime\CheCore.exe（自动优雅退出旧守护进程、备份、校验 SHA-256 并通过计划任务拉起）
.\scripts\deploy-runtime.ps1
```

> **开机静默自启**：点击面板左下角「自启」开关后，应用会将自身部署到受管理员 NTFS ACL 保护的 `runtime\CheCore.exe`（`Users:(RX)`、`Administrators/SYSTEM:(F)`）并注册 `HIGHEST` 计划任务 `CheCore_AutoStart`，开机静默驻留且无 UAC 弹窗。

## CLI 与基准命令

```powershell
.\dist\CheCore.exe --probe [--out probe.json]           # 探测鼠标、主板灯光、风扇与 DDR5 内存
.\dist\CheCore.exe --set-dpi 4800                       # 设置鼠标 DPI (100..25600, 步进 50)
.\dist\CheCore.exe --set-rate 1000                      # 设置鼠标回报率 (125|250|500|1000)
.\dist\CheCore.exe --lights-off | --lights-on           # 一键关闭/开启主板与内存全部灯光
.\dist\CheCore.exe --rgb Static "#DCEEFF" 85 [--save]   # 设置灯效（--save 写入主板闪存）
.\dist\CheCore.exe --fan-profile Standard               # 切换风扇档位 (Bios|Silent|Standard|Turbo|Full)
.\dist\CheCore.exe --diag-ram "#FF9F0A"                 # 诊断并验证 ENE DDR5 内存灯写入回读
.\dist\CheCore.exe --render-preview out.png dark [--expanded]
.\dist\CheCore.exe --bench-ui                           # 运行 UI 帧率、滚动、光标与两级休眠内存基准
.\dist\CheCore.exe --bench-backend                      # 运行内核启动时间、HID++ 与主板总线延迟基准
```

## 架构文档与许可

- 详细硬件协议、渲染与休眠管线、并发安全不变量请参阅 [CheCore_Architecture_Guide.md](CheCore_Architecture_Guide.md)。
- 基于 [MIT License](LICENSE) 开源。
