# Changelog

## Unreleased

## 0.1.0 (2026-12-30)

- 初版发布：通过原生 x64 `dxgi.dll` 代理加载，在 Unity 引擎层拦截 `Application.set_targetFrameRate` 与 `QualitySettings.set_vSyncCount`，解除日服 DMM 客户端默认帧率上限。
- 默认自动跟随主显示器刷新率解锁，支持 `F9` 在 `60` / `120` / 显示器刷新率（自动去重） / `无限制` 档位间一键切换并自动保存至 `pcr_fps.ini`。
- 支持 `F10` 一键开关解锁与原版对比、`F11` 热重载配置及窗口失焦后台降帧。
- 游戏窗口标题栏基于 `Time.renderedFrameCount` 与高精度计时器实时显示帧率与当前档位。
- 提供双击可用的 `install.bat` / `uninstall.bat` 与对应 PowerShell 脚本。
