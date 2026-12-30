#pragma once

#include <string>
#include <vector>

struct PluginConfig {
    bool enabled = true;
    int fps = 0;                      // 0 = auto monitor refresh rate, -1 = unlimited, or explicit FPS
    std::vector<int> presets;         // Resolved, deduplicated F9 cycle presets (positive FPS or -1 for unlimited)
    int background_fps = 0;           // 0 = do not throttle when unfocused
    bool show_fps_in_title = true;
    int cycle_key = 0x78;             // VK_F9  cycle preset tier
    int toggle_key = 0x79;            // VK_F10 toggle ON/OFF
    int reload_key = 0x7A;            // VK_F11 reload pcr_fps.ini
    bool log = false;

    int resolved_fps = 144;
};

int QueryPrimaryRefreshRate();
int ResolveFpsValue(int rawFps, int refreshRate);
std::vector<int> ParsePresetsString(const std::wstring& raw, int refreshRate);
int NextPresetFps(int currentFps, const std::vector<int>& presets);
PluginConfig LoadPluginConfig(const std::wstring& iniPath, bool writeDefaultIfMissing);
bool SaveFpsToIni(const std::wstring& iniPath, int fpsValue);
int ComputeEffectiveFps(int gameRequested, const PluginConfig& cfg, bool isBg);
int ComputeEffectiveVsync(int gameRequested, const PluginConfig& cfg);
