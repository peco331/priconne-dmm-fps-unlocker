# pcr-dmm-fps

公主连结 Re:Dive 日服 DMM 端（x64 IL2CPP / Unity 6）帧率解锁插件，以原生代理 `dxgi.dll` 形式加载。

## 功能

- 拦截 Unity 引擎层 `Application.set_targetFrameRate` 与 `QualitySettings.set_vSyncCount`，解除非战斗界面 30fps 限制。
- 支持 `always`（全局高帧，默认）、`smart`（切页防抖 + 持续高帧回落战斗帧率）、`cap60`（全局 60fps）与 `off`（原版透传）四种模式。
- 在游戏窗口标题栏显示基于 `Time.renderedFrameCount` 与高精度计时器采样的实时帧率及当前模式。
- 支持后台失焦自动降帧与配置热重载。

## 安装

运行构建与安装脚本，将 `dist\dxgi.dll` 与 `pcr_fps.ini` 部署到日服 DMM 游戏目录（包含 `PrincessConnectReDive.exe` 的目录）：

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

卸载运行 `.\uninstall.ps1`（加 `-RemoveConfig` 一并移除 `pcr_fps.ini`），或手动删除游戏目录中的 `dxgi.dll`。

## 热键

游戏窗口处于前台时生效：

| 按键 | 作用 |
|---|---|
| `F9` | 循环切换模式（`always` → `cap60` → `off` → `smart`） |
| `F10` | 开启或关闭插件 |
| `F11` | 热重载 `pcr_fps.ini` |

## 配置

编辑游戏目录下的 `pcr_fps.ini` 后按 `F11` 生效：

| 键名 | 默认值 | 说明 |
|---|---|---|
| `enabled` | `1` | 总开关（`1` 启用，`0` 关闭） |
| `mode` | `always` | `always` / `smart` / `cap60` / `off` |
| `menu_fps` | `144` | 目标帧率（`0` 跟随主显示器刷新率，`-1` 无上限） |
| `battle_fps` | `60` | `smart` 模式下确认进入战斗后的帧率 |
| `battle_threshold` | `55` | `smart` 模式判定游戏请求高帧的阈值 |
| `battle_delay_ms` | `3000` | `smart` 模式持续请求高帧超过该毫秒数后才切换为 `battle_fps` |
| `disable_vsync` | `1` | 强制关闭垂直同步（`vSyncCount = 0`） |
| `background_fps` | `0` | 窗口失焦时降帧目标（`0` 表示不降帧） |
| `show_fps_in_title` | `1` | 在窗口标题栏显示实时帧率与状态 |
| `mode_key` / `toggle_key` / `reload_key` | `0x78` / `0x79` / `0x7A` | 虚拟键码（`0` 禁用） |
| `log` | `1` | 输出运行日志至 `pcr_fps.log` |

## 构建

需要 Windows x64 与 Visual Studio 2022 C++ Build Tools（含 `ml64`、`cl`、`link`）。执行 `.\build.ps1` 后在 `dist\` 输出静态链接的 `dxgi.dll`。

## 说明

- 仅适用于日服 DMM PC 客户端，不涉及 Android 模拟器。
- 进程内代理 DLL 加载属于非官方修改行为，使用需自行评估账号合规风险。
- 第三方依赖：[MinHook](third_party/minhook/LICENSE.txt)（BSD-2-Clause）。
