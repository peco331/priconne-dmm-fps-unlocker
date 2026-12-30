#include <windows.h>
#include "config.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <unordered_map>
#include <vector>

const char* FpsModeToString(FpsMode m) {
    switch (m) {
        case FpsMode::Smart:  return "smart";
        case FpsMode::Always: return "always";
        case FpsMode::Cap60:  return "cap60";
        case FpsMode::Off:    return "off";
        default:              return "smart";
    }
}

FpsMode NextFpsMode(FpsMode m) {
    switch (m) {
        case FpsMode::Smart:  return FpsMode::Always;
        case FpsMode::Always: return FpsMode::Cap60;
        case FpsMode::Cap60:  return FpsMode::Off;
        case FpsMode::Off:
        default:              return FpsMode::Smart;
    }
}

int QueryPrimaryRefreshRate() {
    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30 && dm.dmDisplayFrequency <= 1000) {
        return static_cast<int>(dm.dmDisplayFrequency);
    }
    return 60;
}

static std::wstring Trim(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

static std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return s;
}

static std::wstring StripInlineCommentAndQuotes(const std::wstring& raw) {
    std::wstring trimmed = Trim(raw);
    if (trimmed.empty()) return trimmed;

    if (trimmed.front() == L'"') {
        size_t closePos = trimmed.find(L'"', 1);
        if (closePos != std::wstring::npos) {
            return Trim(trimmed.substr(1, closePos - 1));
        }
    }

    size_t cut = trimmed.find_first_of(L";#");
    if (cut != std::wstring::npos) {
        trimmed = trimmed.substr(0, cut);
    }
    return Trim(trimmed);
}

static bool TryParseIntAutoBase(const std::wstring& s, int& outVal) {
    std::wstring t = StripInlineCommentAndQuotes(s);
    if (t.empty()) return false;

    int base = 10;
    size_t pos = 0;
    if (t[0] == L'+' || t[0] == L'-') {
        pos = 1;
    }
    if (pos >= t.size()) return false;

    if (pos + 2 <= t.size() && t[pos] == L'0' && (t[pos + 1] == L'x' || t[pos + 1] == L'X')) {
        if (pos + 2 >= t.size() || !iswxdigit(t[pos + 2])) {
            return false;
        }
        base = 16;
    } else if (!iswdigit(t[pos])) {
        return false;
    }

    errno = 0;
    wchar_t* endPtr = nullptr;
    long long val = wcstoll(t.c_str(), &endPtr, base);
    if (errno == ERANGE || endPtr == t.c_str() || *endPtr != L'\0') {
        return false;
    }
    if (val < INT_MIN || val > INT_MAX) {
        return false;
    }
    outVal = static_cast<int>(val);
    return true;
}

static int ParseIntAutoBase(const std::wstring& s, int fallback) {
    int val = fallback;
    return TryParseIntAutoBase(s, val) ? val : fallback;
}

static bool ParseBoolValue(const std::wstring& s, bool fallback) {
    std::wstring t = ToLower(StripInlineCommentAndQuotes(s));
    if (t.empty()) return fallback;
    if (t == L"1" || t == L"true" || t == L"yes" || t == L"on") return true;
    if (t == L"0" || t == L"false" || t == L"no" || t == L"off") return false;

    int num = 0;
    if (TryParseIntAutoBase(t, num)) {
        return num != 0;
    }
    return fallback;
}

static FpsMode ParseMode(const std::wstring& s) {
    std::wstring m = ToLower(StripInlineCommentAndQuotes(s));
    if (m == L"smart") return FpsMode::Smart;
    if (m == L"always" || m == L"unlock" || m == L"unlock_all") return FpsMode::Always;
    if (m == L"cap60" || m == L"60") return FpsMode::Cap60;
    if (m == L"off" || m == L"passthrough" || m == L"original") return FpsMode::Off;
    return FpsMode::Always;
}

static bool DecodeBytesToWide(const char* data, size_t len, UINT codePage, DWORD flags, std::wstring& out) {
    if (len == 0) {
        out.clear();
        return true;
    }
    int needed = MultiByteToWideChar(codePage, flags, data, static_cast<int>(len), nullptr, 0);
    if (needed <= 0) return false;
    out.resize(static_cast<size_t>(needed));
    int written = MultiByteToWideChar(codePage, flags, data, static_cast<int>(len), out.data(), needed);
    return written == needed;
}

static bool ReadIniFileToWide(const std::wstring& iniPath, std::wstring& outText) {
    HANDLE hFile = CreateFileW(
        iniPath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    LARGE_INTEGER fileSize = {};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < 0 || fileSize.QuadPart > 256 * 1024) {
        CloseHandle(hFile);
        return false;
    }

    std::vector<unsigned char> raw(static_cast<size_t>(fileSize.QuadPart));
    size_t totalRead = 0;
    while (totalRead < raw.size()) {
        DWORD chunk = 0;
        if (!ReadFile(hFile, raw.data() + totalRead, static_cast<DWORD>(raw.size() - totalRead), &chunk, nullptr) || chunk == 0) {
            break;
        }
        totalRead += chunk;
    }
    CloseHandle(hFile);
    raw.resize(totalRead);

    if (raw.empty()) {
        outText.clear();
        return true;
    }

    // UTF-16 LE BOM
    if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        size_t wlen = (raw.size() - 2) / 2;
        outText.resize(wlen);
        for (size_t i = 0; i < wlen; ++i) {
            outText[i] = static_cast<wchar_t>(raw[2 + i * 2] | (static_cast<unsigned short>(raw[3 + i * 2]) << 8));
        }
        return true;
    }

    // UTF-16 BE BOM
    if (raw.size() >= 2 && raw[0] == 0xFE && raw[1] == 0xFF) {
        size_t wlen = (raw.size() - 2) / 2;
        outText.resize(wlen);
        for (size_t i = 0; i < wlen; ++i) {
            outText[i] = static_cast<wchar_t>((static_cast<unsigned short>(raw[2 + i * 2]) << 8) | raw[3 + i * 2]);
        }
        return true;
    }

    // UTF-8 BOM (strip 3-byte BOM)
    size_t offset = 0;
    if (raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) {
        offset = 3;
    }

    const char* bytes = reinterpret_cast<const char*>(raw.data() + offset);
    size_t byteLen = raw.size() - offset;
    if (DecodeBytesToWide(bytes, byteLen, CP_UTF8, MB_ERR_INVALID_CHARS, outText)) {
        return true;
    }
    return DecodeBytesToWide(bytes, byteLen, CP_ACP, 0, outText);
}

static std::unordered_map<std::wstring, std::wstring> ParseGeneralSection(const std::wstring& text) {
    std::unordered_map<std::wstring, std::wstring> kv;
    std::wstring currentSection;

    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find_first_of(L"\r\n", pos);
        std::wstring line = (eol == std::wstring::npos) ? text.substr(pos) : text.substr(pos, eol - pos);
        if (eol == std::wstring::npos) {
            pos = text.size() + 1;
        } else if (text[eol] == L'\r' && eol + 1 < text.size() && text[eol + 1] == L'\n') {
            pos = eol + 2;
        } else {
            pos = eol + 1;
        }

        std::wstring t = Trim(line);
        if (t.empty() || t[0] == L';' || t[0] == L'#') {
            continue;
        }

        if (t[0] == L'[') {
            size_t close = t.find(L']');
            if (close != std::wstring::npos) {
                currentSection = ToLower(Trim(t.substr(1, close - 1)));
            }
            continue;
        }

        if (currentSection != L"general") {
            continue;
        }

        size_t eq = t.find(L'=');
        if (eq == std::wstring::npos) {
            continue;
        }
        std::wstring key = ToLower(Trim(t.substr(0, eq)));
        std::wstring val = t.substr(eq + 1);
        if (!key.empty()) {
            kv[key] = val;
        }
    }
    return kv;
}

static void WriteDefaultIni(const std::wstring& iniPath) {
    static const char* kDefaultIni =
        "; PCR 日服 DMM 端帧率插件配置 (pcr_fps.ini)\r\n"
        "; 修改后可在游戏窗口前台按 F11 热重载，无需重启游戏。\r\n"
        "\r\n"
        "[General]\r\n"
        "; 总开关: 1=启用, 0=关闭\r\n"
        "enabled = 1\r\n"
        "\r\n"
        "; 模式 (游戏前台按 F9 可实时循环切换):\r\n"
        ";   always = 全局解锁至 menu_fps（默认；实测战斗逻辑按固定 60Hz 步进，144fps 无倍速）\r\n"
        ";   smart  = 智能高帧：界面与切页保持 menu_fps，持续请求 >= battle_threshold 超过 battle_delay_ms 后回落 battle_fps\r\n"
        ";   cap60  = 全局常驻 60fps\r\n"
        ";   off    = 透传原版帧率（仅记录日志）\r\n"
        "mode = always\r\n"
        "\r\n"
        "; 界面/非战斗目标帧率: 0=自动采用当前主显示器刷新率, -1=无上限, 或具体数值如 144 / 120 / 60\r\n"
        "menu_fps = 144\r\n"
        "\r\n"
        "; 战斗目标帧率（smart 模式生效，建议保持 60 避免影响战斗逻辑帧）\r\n"
        "battle_fps = 60\r\n"
        "\r\n"
        "; smart 模式判定阈值: 游戏请求帧率 >= 该值时进入高帧观察\r\n"
        "battle_threshold = 55\r\n"
        "\r\n"
        "; smart 模式进战防抖(毫秒): 持续请求 >= battle_threshold 超过该时长才切 battle_fps\r\n"
        "; PCR 每次切页/弹窗会短暂请求 60fps 约 0.5~2.2 秒，设 3000 可避免切页掉帧\r\n"
        "battle_delay_ms = 3000\r\n"
        "\r\n"
        "; 强制关闭垂直同步 (vSyncCount=0)，确保 targetFrameRate 精确生效: 1=是, 0=跟随游戏\r\n"
        "disable_vsync = 1\r\n"
        "\r\n"
        "; 窗口失焦(切后台)时自动降帧: 0=不降帧, 例如 30=后台降到 30fps\r\n"
        "background_fps = 0\r\n"
        "\r\n"
        "; 在游戏窗口标题栏实时显示 FPS、模式与开关状态: 1=开启, 0=关闭\r\n"
        "show_fps_in_title = 1\r\n"
        "\r\n"
        "; 热键虚拟键码 (十六进制或十进制, 0=禁用):\r\n"
        ";   0x78=F9 切换模式, 0x79=F10 开关插件, 0x7A=F11 热重载配置\r\n"
        "mode_key = 0x78\r\n"
        "toggle_key = 0x79\r\n"
        "reload_key = 0x7A\r\n"
        "\r\n"
        "; 日志开关: 1=写入同目录 pcr_fps.log, 0=关闭\r\n"
        "log = 1\r\n";

    HANDLE hFile = CreateFileW(iniPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hFile, kDefaultIni, static_cast<DWORD>(strlen(kDefaultIni)), &written, nullptr);
        CloseHandle(hFile);
    }
}

PluginConfig LoadPluginConfig(const std::wstring& iniPath, bool writeDefaultIfMissing) {
    PluginConfig cfg;
    DWORD attr = GetFileAttributesW(iniPath.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES && writeDefaultIfMissing) {
        WriteDefaultIni(iniPath);
    }

    std::unordered_map<std::wstring, std::wstring> kv;
    std::wstring text;
    if (ReadIniFileToWide(iniPath, text)) {
        kv = ParseGeneralSection(text);
    }

    auto readStr = [&](const wchar_t* key, const wchar_t* def) -> std::wstring {
        auto it = kv.find(key);
        return (it != kv.end()) ? it->second : std::wstring(def);
    };

    cfg.enabled           = ParseBoolValue(readStr(L"enabled", L"1"), true);
    cfg.mode              = ParseMode(readStr(L"mode", L"always"));
    cfg.menu_fps          = ParseIntAutoBase(readStr(L"menu_fps", L"144"), 144);
    cfg.battle_fps        = ParseIntAutoBase(readStr(L"battle_fps", L"60"), 60);
    cfg.battle_threshold  = ParseIntAutoBase(readStr(L"battle_threshold", L"55"), 55);
    cfg.battle_delay_ms   = ParseIntAutoBase(readStr(L"battle_delay_ms", L"3000"), 3000);
    cfg.disable_vsync     = ParseBoolValue(readStr(L"disable_vsync", L"1"), true);
    cfg.background_fps    = ParseIntAutoBase(readStr(L"background_fps", L"0"), 0);
    cfg.show_fps_in_title = ParseBoolValue(readStr(L"show_fps_in_title", L"1"), true);
    cfg.mode_key          = ParseIntAutoBase(readStr(L"mode_key", L"0x78"), 0x78);
    cfg.toggle_key        = ParseIntAutoBase(readStr(L"toggle_key", L"0x79"), 0x79);
    cfg.reload_key        = ParseIntAutoBase(readStr(L"reload_key", L"0x7A"), 0x7A);
    cfg.log               = ParseBoolValue(readStr(L"log", L"1"), true);

    if (cfg.menu_fps == 0) {
        cfg.resolved_menu_fps = QueryPrimaryRefreshRate();
    } else if (cfg.menu_fps < 0) {
        cfg.resolved_menu_fps = -1;
    } else {
        cfg.resolved_menu_fps = std::clamp(cfg.menu_fps, 15, 1000);
    }

    if (cfg.battle_fps < 0) {
        cfg.battle_fps = -1;
    } else if (cfg.battle_fps == 0) {
        cfg.battle_fps = 60;
    } else {
        cfg.battle_fps = std::clamp(cfg.battle_fps, 15, 1000);
    }

    if (cfg.battle_threshold < 1) {
        cfg.battle_threshold = 55;
    } else if (cfg.battle_threshold > 1000) {
        cfg.battle_threshold = 1000;
    }

    if (cfg.battle_delay_ms < 0) {
        cfg.battle_delay_ms = 0;
    } else if (cfg.battle_delay_ms > 30000) {
        cfg.battle_delay_ms = 30000;
    }

    if (cfg.background_fps <= 0) {
        cfg.background_fps = 0;
    } else {
        cfg.background_fps = std::clamp(cfg.background_fps, 1, 1000);
    }

    if (cfg.mode_key < 0 || cfg.mode_key > 0xFE) {
        cfg.mode_key = 0x78;
    }
    if (cfg.toggle_key < 0 || cfg.toggle_key > 0xFE) {
        cfg.toggle_key = 0x79;
    }
    if (cfg.reload_key < 0 || cfg.reload_key > 0xFE) {
        cfg.reload_key = 0x7A;
    }
    return cfg;
}

int ComputeEffectiveFps(int gameRequested, const PluginConfig& cfg, bool isBg, bool battleConfirmed) {
    if (!cfg.enabled || cfg.mode == FpsMode::Off) {
        return gameRequested;
    }
    if (isBg && cfg.background_fps > 0) {
        return cfg.background_fps;
    }
    switch (cfg.mode) {
        case FpsMode::Smart:
            if (battleConfirmed) {
                return cfg.battle_fps;
            }
            return cfg.resolved_menu_fps;
        case FpsMode::Always:
            return cfg.resolved_menu_fps;
        case FpsMode::Cap60:
            return 60;
        case FpsMode::Off:
        default:
            return gameRequested;
    }
}

int ComputeEffectiveVsync(int gameRequested, const PluginConfig& cfg) {
    if (!cfg.enabled || cfg.mode == FpsMode::Off) {
        return gameRequested;
    }
    if (cfg.disable_vsync) {
        return 0;
    }
    return gameRequested;
}
