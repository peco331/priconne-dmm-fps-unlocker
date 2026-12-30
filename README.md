# Priconne DMM FPS Unlocker

[![Release](https://img.shields.io/github/v/release/peco331/priconne-dmm-fps-unlocker)](https://github.com/peco331/priconne-dmm-fps-unlocker/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform: Windows x64](https://img.shields.io/badge/Platform-Windows%20x64-lightgrey.svg)](#安装)

《公主连结 Re:Dive》日服 DMM PC 客户端（x64 IL2CPP / Unity 6）帧率解锁插件，以原生代理 `dxgi.dll` 形式加载。

> [!WARNING]
> 本工具属于非官方进程内代理插件，理论上不符合 Cygames / DMM 用户协议，存在账号风控或后续客户端更新导致失效的风险，请自行评估后使用。

## 功能

- 解除日服 DMM 客户端默认 30fps / 60fps 帧率上限，默认自动按主显示器刷新率解锁，开箱即用。
- 内置多档帧率一键切换（`60` → `120` → 主显示器刷新率自动去重 → `无限制`），切档后自动保存，下次启动沿用。
- 在游戏窗口标题栏显示实时渲染帧率与当前档位（如 `[144 FPS | Cap 144]`、`[MAX]`、`[OFF]`）。
- 支持窗口失焦自动降帧与配置热重载。

## 安装

1. 从 [Releases](https://github.com/peco331/priconne-dmm-fps-unlocker/releases/latest) 下载 `PriconneDmmFpsUnlocker-vX.Y.Z-win64.zip` 并解压。
2. 关闭正在运行的游戏，双击运行 `install.bat`（自动识别 DMM 客户端安装目录并复制 `dxgi.dll`；也可直接把 `dxgi.dll` 复制到包含 `PrincessConnectReDive.exe` 的目录）。

卸载双击 `uninstall.bat`（或直接删除游戏目录中的 `dxgi.dll`）。

## 热键

游戏窗口处于前台时生效：

| 按键 | 作用 |
|---|---|
| `F9` | 循环切换帧率档位（`60` → `120` → 显示器刷新率 → `无限制`，自动保存到 `pcr_fps.ini`） |
| `F10` | 开启或关闭解锁（与原版帧率实时对比） |
| `F11` | 手动修改 `pcr_fps.ini` 后热重载 |

## 配置

首次启动游戏会在游戏目录自动生成 `pcr_fps.ini`，无特殊需求可不改动：

| 键名 | 默认值 | 说明 |
|---|---|---|
| `fps` | `0` | 目标帧率（`0` 自动跟随主显示器刷新率，`-1` 无限制，或具体数值） |
| `presets` | `60, 120, 0, -1` | `F9` 循环档位列表（`0` 代表主显示器刷新率并自动去重，`-1` / `max` 代表无限制） |
| `enabled` | `1` | 默认开启解锁（`1` 开启，`0` 关闭） |
| `background_fps` | `0` | 窗口切后台时降帧目标（`0` 表示不降帧） |
| `show_fps_in_title` | `1` | 在游戏窗口标题栏显示实时 FPS 与档位 |
| `cycle_key` / `toggle_key` / `reload_key` | `0x78` / `0x79` / `0x7A` | 虚拟键码（`0` 禁用） |
| `log` | `0` | 排查问题时设为 `1` 写入同目录 `pcr_fps.log` |

## 从源码构建

需要 Windows x64 与 Visual Studio 2022 C++ Build Tools（含 `ml64`、`cl`、`link`）：

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
powershell -ExecutionPolicy Bypass -File .\tests\run_tests.ps1
```

产物输出至 `dist\dxgi.dll`。

## 兼容性与许可

- 仅适用于日服 DMM PC 客户端（已在 `12.10.0` / Unity `6000.0.75f1` 验证），不适用于 Android 模拟器。
- 部分依赖 30fps 的活动小游戏若出现速度异常，按 `F10` 临时关闭插件。
- 本项目基于 [MIT License](LICENSE) 开源；内置 [MinHook](third_party/minhook/LICENSE.txt) 采用 BSD-2-Clause 许可。
