#include <windows.h>

#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "config.h"

static void WriteBytes(const std::wstring& path, const std::string& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    assert(f.good());
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    assert(f.good());
}

static std::string ReadBytes(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary);
    assert(f.good());
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static std::wstring MakeTempPath(const wchar_t* name) {
    wchar_t dir[MAX_PATH] = {};
    DWORD n = GetTempPathW(MAX_PATH, dir);
    assert(n > 0 && n < MAX_PATH);
    return std::wstring(dir) + name;
}

int main() {
    // 1. Default generation and defaults check
    std::wstring iniDefault = MakeTempPath(L"priconne_fps_test_default.ini");
    DeleteFileW(iniDefault.c_str());
    PluginConfig def = LoadPluginConfig(iniDefault, true);
    assert(GetFileAttributesW(iniDefault.c_str()) != INVALID_FILE_ATTRIBUTES);
    assert(def.enabled == true);
    assert(def.fps == 0);
    assert(def.resolved_fps >= 30 && def.resolved_fps <= 1000);
    assert(def.presets.size() >= 3);
    assert(def.background_fps == 0);
    assert(def.show_fps_in_title == true);
    assert(def.cycle_key == 0x78 && def.toggle_key == 0x79 && def.reload_key == 0x7A);
    assert(def.log == false);
    DeleteFileW(iniDefault.c_str());

    // 2. Preset parsing & deduplication across monitor refresh rates
    std::vector<int> p144 = ParsePresetsString(L"60, 120, 0, -1", 144);
    assert((p144 == std::vector<int>{60, 120, 144, -1}));

    std::vector<int> p120 = ParsePresetsString(L"60, 120, 0, -1", 120);
    assert((p120 == std::vector<int>{60, 120, -1}));

    std::vector<int> p60 = ParsePresetsString(L"60, 120, 0, -1", 60);
    assert((p60 == std::vector<int>{60, 120, -1}));

    std::vector<int> pKeywords = ParsePresetsString(L"60, 120, max ; inline", 144);
    assert((pKeywords == std::vector<int>{60, 120, -1}));

    // 3. Preset cycling order & non-member jump
    assert(NextPresetFps(60, p144) == 120);
    assert(NextPresetFps(120, p144) == 144);
    assert(NextPresetFps(144, p144) == -1);
    assert(NextPresetFps(-1, p144) == 60);
    assert(NextPresetFps(90, p144) == 120);
    assert(NextPresetFps(200, p144) == -1);

    // 4. UTF-8 BOM + inline comments + quotes + booleans + bounds clamping + legacy key ignore
    std::wstring iniBom = MakeTempPath(L"priconne_fps_test_bom.ini");
    WriteBytes(iniBom,
               "\xEF\xBB\xBF[General]\r\n"
               "mode = smart ; legacy ignored\r\n"
               "fps = -1 ; unlimited\r\n"
               "presets = \"60, 120, -1\" # three tiers\r\n"
               "enabled = false\r\n"
               "background_fps = 999999\r\n"
               "show_fps_in_title = no\r\n"
               "cycle_key = 0\r\n"
               "toggle_key = 0x7B\r\n"
               "reload_key = 0xFF\r\n"
               "log = true\r\n");
    PluginConfig bom = LoadPluginConfig(iniBom, false);
    assert(bom.enabled == false);
    assert(bom.fps == -1 && bom.resolved_fps == -1);
    assert((bom.presets == std::vector<int>{60, 120, -1}));
    assert(bom.background_fps == 1000);
    assert(bom.show_fps_in_title == false);
    assert(bom.cycle_key == 0);
    assert(bom.toggle_key == 0x7B);
    assert(bom.reload_key == 0x7A);
    assert(bom.log == true);
    DeleteFileW(iniBom.c_str());

    // 5. UTF-16 LE BOM + invalid numbers fallback + SaveFpsToIni preserves comments & other keys
    std::wstring iniSave = MakeTempPath(L"priconne_fps_test_save.ini");
    WriteBytes(iniSave,
               "; keep this header comment\r\n"
               "[General]\r\n"
               "fps = 0\r\n"
               "presets = 60, 120, -1\r\n"
               "background_fps = 30\r\n");
    assert(SaveFpsToIni(iniSave, 120));
    std::string afterSave = ReadBytes(iniSave);
    assert(afterSave.find("; keep this header comment") != std::string::npos);
    PluginConfig reloaded = LoadPluginConfig(iniSave, false);
    assert(reloaded.fps == 120 && reloaded.resolved_fps == 120);
    assert((reloaded.presets == std::vector<int>{60, 120, -1}));
    assert(reloaded.background_fps == 30);

    assert(SaveFpsToIni(iniSave, -1));
    PluginConfig reloadedMax = LoadPluginConfig(iniSave, false);
    assert(reloadedMax.fps == -1 && reloadedMax.resolved_fps == -1);
    DeleteFileW(iniSave.c_str());

    // 6. Effective FPS & VSync computation
    PluginConfig c;
    c.enabled = true;
    c.resolved_fps = 120;
    c.background_fps = 30;
    assert(ComputeEffectiveFps(30, c, false) == 120);
    assert(ComputeEffectiveFps(60, c, false) == 120);
    assert(ComputeEffectiveFps(30, c, true) == 30);
    assert(ComputeEffectiveVsync(1, c) == 0);

    c.resolved_fps = -1;
    assert(ComputeEffectiveFps(30, c, false) == -1);

    c.enabled = false;
    assert(ComputeEffectiveFps(30, c, false) == 30);
    assert(ComputeEffectiveFps(60, c, true) == 60);
    assert(ComputeEffectiveVsync(1, c) == 1);

    std::printf("test_config: all assertions passed.\n");
    return 0;
}
