# Relay

监听一个或多个自定义进程：任意进程运行时自动把 Windows 默认音频输出切换到指定设备；进程退出后自动恢复。可选在进程运行期间禁用指定有线网卡，让流量走其他已连接的网卡（WiFi 等）。

## 核心功能

- **通用进程监控**：内置常见游戏/应用预设，支持自定义 exe 名，多选后同时监控，任意命中即触发
- **音频切换**：进程启动切换到目标设备；退出后恢复原设备（可关闭）
- **网卡切换**：进程启动时先启用无线网卡并确认网络可用，随后禁用有线网卡（流量走 WiFi）；进程结束后自动恢复有线网卡
- **K20 屏状态上报**：后台每 5 秒把主机 CPU/内存/GPU 用量上报到 K20 屏网关（主备双渠道自动切换），原独立的 k20-desk-rs 已合并进 Relay
- **系统托盘**：后台常驻，托盘菜单可手动恢复网卡或退出
- **状态页**：只读总览页，集中显示音频/网卡/K20 当前状态、本机 CPU/内存/GPU 负载与运行信息（每 2 秒刷新，切走即停；「打开」可直接查看 relay.log）
- **全局热键**：`Ctrl+Alt+H` 显示/隐藏主窗口
- **开机自启 / 静默启动**

## 网卡切换说明

- 在设置中开启「进程运行时启用 WiFi 并禁用有线网卡」
- 程序内置管理员权限清单，启动时会弹出 UAC；网卡页显示管理员权限状态，未获取时可点「获取权限」重新提权
- 默认有线网卡名为「以太网」；无线网卡名称留空自动检测（如 WLAN），也可在设置中手动填写
- 进程启动时：先启用无线网卡并确认已连接、拿到 IPv4 与默认网关（最长等待 25 秒），确认后才禁用有线网卡；超时或 WiFi 未就绪则不禁用有线，并给出原因
- 进程结束后自动恢复有线网卡
- 安全防护：程序异常退出后重启先恢复网卡；托盘菜单「恢复有线网卡」可手动兜底；正常退出自动恢复

## K20 屏状态上报

- 原为独立后台程序 `k20-desk-rs`（Rust，计划任务 `k20-desk-watchdog` 常驻）；已合并进 Relay，与音频/网卡功能共用同一个常驻进程和托盘图标
- 配置沿用 `%APPDATA%\k20-desk\desk.json`（`url` / `alt_url` / `token` / `interval_sec`），令牌不写入 Relay 自身设置
- 上报字段与原实现一致：`online`、`cpu.percent`、`memory.{percent,used_gb,total_gb}`，有 N 卡时附带 `gpu.{name,percent,temp_celsius,vram_percent}`
- 渠道策略与原实现一致：主渠道 P-5G 有线（3 秒超时）失败当轮立即切备渠道科盛-5G 无线（URL 追加 `?token=`，仍带 Bearer 头）；处于备渠道时每 12 轮主动探测主渠道；连续失败 3 次后间隔拉长到 5–15 秒
- 请求绕开系统代理直连局域网网关；正常退出时向主渠道发送一次 `{"online": false}`
- 开关：常规页「后台向 K20 屏上报主机状态」，默认开启；状态（在线/渠道、上报失败原因、未配置）显示在常规页与托盘菜单/tooltip
- 日志：网卡/上报关键事件统一写到 `%LOCALAPPDATA%\Relay\relay.log`（`[K20]` 前缀）
- 旧程序退场：禁用计划任务 `k20-desk-watchdog` 并结束 `k20-desk-rs` 进程；如需回滚，重新启用该任务并启动 `%LOCALAPPDATA%\k20-desk\k20-desk-rs.exe`（并关闭 Relay 里的 K20 开关，避免双边重复上报）
- 开发自测：`k20_selftest.exe`（构建产物，不参与发布）读取真实 desk.json 发若干次心跳后退出

## 开发环境

- Qt 6.5+、C++ 17、CMake 3.16+、Windows 10/11

## 编译

```powershell
.\scripts\build.ps1
```

或：

```bash
mkdir build && cd build
cmake .. && cmake --build . --config Release
```

## 项目结构

- `AudioManager.*` — Windows 音频设备枚举与默认输出切换
- `ProcessMonitor.*` — 多进程同时监控
- `AudioSwitchController.*` — 音频切换与恢复逻辑
- `NetworkAdapterController.*` — 网卡状态读写、WiFi 就绪确认、连接安全闸门、崩溃恢复
- `K20Reporter.*` — K20 屏状态上报（CPU/内存/GPU 采样、主备渠道、offline 通知）
- `StatusPage.*` — 状态页（运行状态 / 主机负载 / 程序信息）
- `AdminUtils.*` — 管理员权限检查与 UAC 提权重启
- `SettingsManager.*` — 配置持久化（监控进程、开关、快捷键等）
- `MainWindow.*` — 主界面
- `ui/style.qss` — 界面样式
