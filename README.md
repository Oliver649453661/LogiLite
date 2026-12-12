<p align="center"><img src="assets/CheCore.png" width="88" height="88" alt="CheCore"></p>

<h1 align="center">CheCore 3.0</h1>

<p align="center">一个 Windows 托盘程序，管理鼠标、散热和灯光。<br>
C++20 · Win32 · Direct2D · 单个 EXE · 无需安装第三方内核驱动</p>

| 鼠标 | 散热 | 灯光 |
| :--: | :--: | :--: |
| [![鼠标灵敏度与板载配置](assets/preview-dark.png)](assets/preview-dark.png) | [![主板温度与风扇通道](assets/preview-cooling.png)](assets/preview-cooling.png) | [![主板灯效与内存同步](assets/preview-lighting.png)](assets/preview-lighting.png) |

[浅色鼠标页](assets/preview-light.png) · [浅色散热页](assets/preview-cooling-light.png) · [浅色灯光页](assets/preview-lighting-light.png) · [DPI 精调](assets/preview-dark-expanded.png) · [曲线预览](assets/preview-curve.png) · [独立内存灯](assets/preview-memory.png)

预览由原生面板渲染器生成，使用固定示例数据。实际设备的名称、电量、温度和可用控制项取决于硬件与权限。

## 从托盘开始

左键点击电量图标打开面板，右键打开快捷菜单。再次启动 CheCore 会唤起已有实例。切走焦点可关闭面板，托盘继续运行。右上角的电源按钮会退出整个程序。

- **鼠标**　查看连接方式、电量与充电状态。拖动滑块调整 400–6400 DPI，精调支持 100–25600、步进 50。可更改五个预设、选择设备支持的回报率，并在主机与板载模式之间切换。写入 S1 前会列出默认档、五档数值和回报率。
- **散热**　查看 CPU、主板、VRM 和 PCH 温度。点击风扇通道调整曲线，拖动时预览温度与占空比的关系，松开后写入。自动模式下带 `~` 的百分比是估算占空比，RPM 为测速读数。CPU、CPU OPT 和水泵仅允许硬件温控。
- **灯光**　主板和内存共用总开关。选择灯效、色块或输入 `#RRGGBB`，动态效果可调速度。取消同步后可单独设置 DDR5 内存灯的颜色与亮度。普通调节不写主板闪存，只有确认「写入闪存」才会持久化到硬件。

| 按键 | 操作 |
| --- | --- |
| `Ctrl+1 / 2 / 3` | 直达鼠标、散热、灯光 |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | 前后切页 |
| `Tab` / `Shift+Tab` | 在可用控件间移动 |
| 方向键、`Enter`、空格 | 调整滑块、选择或激活控件 |
| `Ctrl+A` / `Ctrl+V` | 选中或粘贴 DPI、色值 |
| `PageUp` / `PageDown`、`Home` / `End` | 在较小屏幕上滚动 |
| `F5` | 重新检测全部设备 |
| `Esc` | 依次取消拖动、编辑、确认或精调，最后关闭面板 |

## 设备与权限

已验证平台为 Windows 11 x64、Ryzen 7 7700、Gigabyte B650M AORUS ELITE AX ICE（BIOS F41）、Logitech PRO X Wireless 和两条阿斯加特女武神 DDR5。其他硬件需有相同协议支持。仅凭芯片型号不能确认主板寄存器布局兼容。

| 功能 | 接口 | 权限 |
| --- | --- | --- |
| 罗技鼠标 | HID++ 2.0，已验证接收器 `046D:C547` | 普通用户 |
| 主板灯光 | IT5701 / IT5702 USB HID | 普通用户 |
| 主板温度与风扇 | IT8689E，经主板 BIOS 的 `GSA1_ACPIMethod` | 管理员 |
| 内存灯 | ENE 6K5830，经 BIOS SMBus | 管理员 |
| 受保护的开机自启 | `CheCore_AutoStart` 计划任务 | 管理员 |

首次运行可选择是否提权。拒绝 UAC 后仍可使用普通权限功能。请避免同时运行其他会改写相同风扇、灯光或鼠标设置的软件。

## 编译、检查和升级

在 Windows x64 安装支持 C++20 的 MinGW-w64 GCC 和 binutils。脚本会查找 Rtools45、MSYS2 或 `PATH` 上的工具。以下命令在仓库根目录执行。

```powershell
.\build.ps1                          # 增量构建 dist\CheCore.exe
.\build.ps1 -Rebuild -Jobs 4         # 可选，全量构建并限制并行度
.\scripts\check.ps1                  # 离线测试、图标、预览与图形库检查
.\dist\CheCore.exe                   # 启动或唤起托盘
```

开启「开机自启」时，CheCore 将程序部署到管理员保护的 `runtime` 目录。日常配置保存在运行程序旁的 `config.json`，本次系统启动的风扇基线为 `bios_baseline.json`。保留这两个文件。已有常驻实例时，重新编译不会切换正在运行的程序。

```powershell
.\scripts\deploy-runtime.ps1 -CheckOnly       # 只检查已安装的 runtime 和计划任务
.\scripts\deploy-runtime.ps1                  # UAC、正常退出、备份、替换、启动和校验
.\scripts\deploy-runtime.ps1 -VerifyHardware  # 升级时额外对前后版本做硬件探测
```

升级脚本适用于已有受保护部署。每次升级在 `runtime\backups\<时间戳>` 保留程序、已有配置与基线以及日志。旧进程未能正常退出时不强杀。替换后启动或校验失败会尝试回滚程序。计划任务以 `--startup` 启动时按 `ApplyOnStartup` 恢复已保存的灯光与风扇设置。

## 性能

在同一台 Windows 11 x64 电脑、144 DPI、同一编译链下，对 `cd864b8` 和 3.0 交替运行九轮 `--bench-ui`。表中为中位数。新面板一次绘制一个页面，旧面板一次绘制所有分区。耗时只计绘图，未计显示器刷新、窗口呈现或硬件通信。

| 项目 | 旧版 | 3.0 |
| --- | ---: | ---: |
| EXE 大小 | 911.0 KiB | 839.0 KiB |
| 初始化图形并绘制首帧 | 50.13 ms | 39.00 ms |
| DWM 布局整页重绘 | 5.714 ms | 3.620 ms |
| DPI 拖动 | 434.2 µs | 326.5 µs |
| 亮度拖动 | 378.1 µs | 194.8 µs |
| 回报率分段选择 | 387.1 µs | 281.5 µs |
| 色值输入 | 313.7 µs | 191.7 µs |
| 受限视口往返滚动 | 386.4 µs | 150.6 µs |
| 活跃面板私有内存 | 27.49 MiB | 17.25 MiB |
| 深度休眠面板工作集 | 180 KiB | 128 KiB |

工作集与私有内存是两项不同的指标。后台托盘与面板也属于不同进程。面板关闭后退出，托盘继续工作。复测脚本会将原始输出、样本和中位数写到 `dist\bench`。

```powershell
.\scripts\benchmark.ps1 -Baseline 'D:\path\to\previous\CheCore.exe' -Rounds 9
.\dist\CheCore.exe --bench-backend | Out-String    # 实机探测，结果受权限和无线休眠影响
.\dist\CheCore.exe --probe --out probe_result.json
.\dist\CheCore.exe --render-preview example.png dark --page cooling --expanded --dpi 144
```

## 命令行控制

以下命令会改变硬件状态。`--rgb` 的亮度范围为 0–100，速度为 1–6，追加 `--save` 才写主板闪存。诊断选项 `--diag-ram` 包含实际写入和回读。

```powershell
.\dist\CheCore.exe --set-dpi 4800
.\dist\CheCore.exe --set-rate 1000
.\dist\CheCore.exe --lights-off
.\dist\CheCore.exe --lights-on
.\dist\CheCore.exe --rgb Static "#DCEEFF" 85
.\dist\CheCore.exe --fan-profile Standard
```

更多实现细节见 [架构、测试与硬件保护](CheCore_Architecture_Guide.md)。项目采用 [MIT License](LICENSE)。
