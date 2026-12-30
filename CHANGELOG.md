# Changelog

## Unreleased

## 0.1.0 (2026-12-30)

- 通过原生 x64 `dxgi.dll` 代理拦截 Unity 引擎层 `Application.set_targetFrameRate` 与 `QualitySettings.set_vSyncCount`，解除日服 DMM 客户端帧率上限。
- 默认按主显示器刷新率运行；`F9` 切换 `60` / `120` / 显示器刷新率 / 无限制档位并写回 `pcr_fps.ini`。
- 支持 `F10` 开关解锁、`F11` 重载配置、窗口失焦降帧及标题栏实时帧率显示。
- 提供 `install.bat` / `uninstall.bat` 与对应 PowerShell 脚本。
