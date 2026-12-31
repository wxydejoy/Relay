# Relay

Windows 10/11 常驻小工具：监听指定的游戏/应用进程，进程运行时自动切换默认音频输出、按需禁用有线网卡改走 WiFi；附带「手机当电脑麦克风」和「向 K20 屏上报主机负载」两个附加能力。Qt 6 / C++17，单进程 + 系统托盘，界面无边框 420×620。

## 截图

| 麦克风 | 音频 | 网卡 |
| --- | --- | --- |
| <img src="docs/screenshots/mic.png" width="260"> | <img src="docs/screenshots/audio.png" width="260"> | <img src="docs/screenshots/network.png" width="260"> |

| 常规 | 状态 |
| --- | --- |
| <img src="docs/screenshots/general.png" width="260"> | <img src="docs/screenshots/status.png" width="260"> |

## 功能

- **进程触发音频切换**：内置常见游戏预设（无畏契约、英雄联盟、CS2、DOTA 2 等），支持自定义 exe 名，多选后任意命中即触发。进程启动切到指定输出设备，全部退出后恢复原设备（可关闭「退出时恢复」）。
- **进程触发网卡切换**：进程运行时先启用无线网卡并确认已联网（拿到非 169.254 的 IPv4 与默认网关，最长等 25 秒），确认后才禁用有线网卡；进程结束后自动恢复。确认失败或未获取管理员权限时**不会**禁用有线，并给出原因。
- **虚拟麦克风**：手机（Android，USB 调试）采集 → `adb forward` → 本机以 WASAPI 共享模式写入 `CABLE Input`，在其它软件里选 `CABLE Output (VB-Audio Virtual Cable)` 即可当麦克风使用。自带自适应抖动缓冲、断线重建 adb 转发、输出设备丢失自动重开。
- **K20 屏状态上报**：后台每 5 秒把主机 CPU/内存/GPU 用量上报到 K20 屏网关，主备双渠道自动切换（原独立程序 `k20-desk-rs` 已合并进 Relay）。
- **状态页**：只读总览，集中显示音频 / 网卡 / K20 状态、本机 CPU / 内存 / GPU 负载与程序信息；仅在页面可见时每 2 秒刷新，切走即停。
- **系统托盘**：关闭窗口只是收进托盘；托盘菜单可查看 K20 状态、手动恢复有线网卡、退出。全局热键 `Ctrl+Alt+H` 显示/隐藏窗口。
- **开机自启 / 静默启动**：开机自启优先注册登录触发的计划任务（以管理员权限启动、不弹 UAC），失败回退到启动项。

## 使用

1. 运行 `Relay.exe`，首次会弹出 UAC（网卡控制需要管理员权限）。界面顶部 5 个页签各管一块，互不干扰。
2. **麦克风**：手机开启 USB 调试并安装配套 App（组件 `com.weiekko.virtualmic/.MicService`），插上 USB 后在页面选择设备；手机在线且「启动时自动开麦」开启时会自动连接。接收端增益 `0–24 dB`，底部有电平条与 CLIP 指示。手机端服务由 ADB 前台服务保活，拔线或 adb 重启后自动重建转发。
3. **音频**：勾选要监听的进程，选择目标输出设备（点右上 `↻` 刷新设备列表），打开「进程触发音频切换」。
4. **网卡**：勾选要监听的进程，打开「进程运行时启用 WiFi 并禁用有线网卡」。有线网卡名默认「以太网」；无线网卡名留空自动检测（一般即 WLAN），也可手动填写。页面显示管理员权限状态，未获取时可点「获取权限」以管理员身份重启（会弹 UAC）。禁用前会确认还有其它在线网卡，否则拒绝执行。音频、网卡两页的进程列表各自独立、互不影响。
5. **常规**：退出时恢复、开机自启、静默启动、K20 屏状态上报开关。底部提示会说明当前自启方式和全局热键。
6. **状态**：查看各模块实时状态、主机负载，点日志行右侧「打开」可直接打开 `relay.log`。

命令行参数：`--show` 启动时显示主窗口（默认按「静默启动」设置决定），`--tab N` 启动后定位到第 N 个页签（`0` 麦克风、`1` 音频、`2` 网卡、`3` 常规、`4` 状态）。程序单实例运行，再次启动只会唤起已有实例。

## 网卡切换细节

- 触发顺序：检查管理员权限 → 解析/自动检测无线网卡 → 若无线被禁用先启用 → 校验 WiFi 已连接且拿到 IPv4 与默认网关 → 才禁用有线网卡。
- 异常防护：程序崩溃或异常退出后，下次启动先恢复有线网卡；托盘菜单「恢复有线网卡」可手动兜底；正常退出自动恢复。
- 有线网卡名默认「以太网」（可在设置项 `networkAdapterName` 修改）。

## K20 屏状态上报

- 配置沿用 `%APPDATA%\k20-desk\desk.json`（`url` / `alt_url` / `token` / `interval_sec`），令牌不写入 Relay 自身设置：

  ```json
  {
    "url": "http://<主渠道网关地址>",
    "alt_url": "http://<备渠道网关地址>",
    "token": "<访问令牌>",
    "interval_sec": 5
  }
  ```

- 上报字段：`online`、`cpu.percent`、`memory.{percent,used_gb,total_gb}`，检测到 N 卡时附带 `gpu.{name,percent,temp_celsius,vram_percent}`。
- 渠道策略：主渠道（有线，3 秒超时）失败当轮立即切备渠道（追加 `?token=`，仍带 Bearer 头）；处于备渠道时每 12 轮主动探测主渠道；连续失败 3 次后间隔拉长至 5–15 秒。请求绕开系统代理直连局域网网关。正常退出时向主渠道发送一次 `{"online": false}`。
- 状态显示在常规页卡片、托盘菜单首项与托盘 tooltip；日志统一写入 `%LOCALAPPDATA%\Relay\relay.log`（`[K20]` 前缀）。
- 旧版独立程序退场：禁用计划任务 `k20-desk-watchdog` 并结束 `k20-desk-rs` 进程，避免与 Relay 双边重复上报；需要回滚时重新启用该任务并启动 `%LOCALAPPDATA%\k20-desk\k20-desk-rs.exe`，同时关闭 Relay 里的 K20 开关。

## 构建

依赖：Qt 6.5+（Widgets / Gui / Core / Network）、CMake 3.16+、MinGW 64 位（仓库脚本默认 Qt 6.8.0 MinGW 与 QtCreator 构建目录 `build/Desktop_Qt_6_8_0_MinGW_64_bit-Release`）。

```powershell
# 编译 Release 并自动 windeployqt
.\scripts\build.ps1

# 打包目录版：dist\Relay\ 与 dist\Relay-win64.zip
.\scripts\package.ps1

# 打包单文件版：dist\Relay.exe（自解压启动器，静态链接运行库）
.\scripts\package-single.ps1
```

也可手动：

```bash
cmake -S . -B build && cmake --build build --config Release
```

开发自测目标（不参与发布打包）：

- `vmic_selftest`：不开界面验证 adb 转发 + WASAPI 渲染链路。
- `k20_selftest`：读取真实 `desk.json` 向网关发若干次心跳后退出。

## 项目结构

```text
src/
├─ main.cpp                 # 入口：单实例、日志、QSS、提权切换
├─ app/                     # 主窗口与页面：MainWindow / StatusPage / TrayIcon / ProcessSelectorCard
├─ audio/                   # AudioManager / AudioSwitchController
├─ core/                    # SettingsManager / ProcessMonitor / ShortcutManager
├─ k20/                     # K20Reporter（采样 + 主备渠道上报）
├─ mic/                     # VirtualMicEngine / VirtualMicPage（adb + WASAPI）
├─ network/                 # NetworkAdapterController / AdminUtils
├─ launcher/                # SingleExeLauncher.cpp
└─ resources/               # app.rc / launcher.rc / app.manifest / relay.ico / resources.qrc
   └─ ui/                   # style.qss / relay.png
tests/                      # 开发自测（vmic_selftest / k20_selftest）
scripts/                    # build / package / package-single / 虚拟声卡清理脚本
docs/screenshots/           # README 界面截图
```

- 跨模块引用统一从 `src/` 根写起（如 `#include "core/SettingsManager.h"`），CMake 为所有目标设置 `src/` 为 include 目录。
- `src/resources/resources.qrc` 内仍以 `ui/style.qss`、`ui/relay.png` 引用资源，Qt 资源路径保持 `:/ui/...` 不变。

## 数据与日志

- 设置：`HKCU\Software\Relay\Relay`（QSettings 注册表）。
- 运行日志：`%LOCALAPPDATA%\Relay\relay.log`；虚拟麦克风线程另写 `%LOCALAPPDATA%\Relay\vmic.log`。
- K20 配置：`%APPDATA%\k20-desk\desk.json`。
