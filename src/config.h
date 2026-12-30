#pragma once

#include <string>

enum class FpsMode {
    Smart,   // UI/menu -> menu_fps; sustained battle (>= battle_threshold for battle_delay_ms) -> battle_fps
    Always,  // All scenes -> menu_fps
    Cap60,   // All scenes -> 60
    Off,     // Pass through original game requests
};

struct PluginConfig {
    bool enabled = true;
    FpsMode mode = FpsMode::Always;
    int menu_fps = 144;         // 0 = auto monitor refresh rate, -1 = unlimited
    int battle_fps = 60;        // Used in Smart mode
    int battle_threshold = 55;  // Game requests >= threshold are candidates for battle mode
    int battle_delay_ms = 3000; // Sustained ms at >= battle_threshold before Smart drops to battle_fps
    bool disable_vsync = true;
    int background_fps = 0;     // 0 = do not throttle when unfocused
    bool show_fps_in_title = true;
    int mode_key = 0x78;        // VK_F9  cycle mode
    int toggle_key = 0x79;      // VK_F10 toggle ON/OFF
    int reload_key = 0x7A;      // VK_F11 reload pcr_fps.ini
    bool log = true;

    int resolved_menu_fps = 144;
};

const char* FpsModeToString(FpsMode m);
FpsMode NextFpsMode(FpsMode m);
int QueryPrimaryRefreshRate();
PluginConfig LoadPluginConfig(const std::wstring& iniPath, bool writeDefaultIfMissing);
int ComputeEffectiveFps(int gameRequested, const PluginConfig& cfg, bool isBg, bool battleConfirmed);
int ComputeEffectiveVsync(int gameRequested, const PluginConfig& cfg);
