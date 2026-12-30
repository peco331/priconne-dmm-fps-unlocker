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

int QueryPrimaryRefreshRate() {
    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30 && dm.dmDisplayFrequency <= 1000) {
        return static_cast<int>(dm.dmDisplayFrequency);
    }
    return 60;
}

int ResolveFpsValue(int rawFps, int refreshRate) {
    if (rawFps == 0) {
        return std::clamp(refreshRate, 30, 1000);
    }
    if (rawFps < 0) {
        return -1;
    }
    return std::clamp(rawFps, 15, 1000);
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

std::vector<int> ParsePresetsString(const std::wstring& raw, int refreshRate) {
    std::wstring cleaned = StripInlineCommentAndQuotes(raw);
    std::vector<int> result;

    auto addUnique = [&](int val) {
        if (std::find(result.begin(), result.end(), val) == result.end()) {
            result.push_back(val);
        }
    };

    size_t pos = 0;
    while (pos <= cleaned.size()) {
        size_t comma = cleaned.find(L',', pos);
        std::wstring token = (comma == std::wstring::npos) ? cleaned.substr(pos) : cleaned.substr(pos, comma - pos);
        std::wstring lower = ToLower(Trim(token));
        if (!lower.empty()) {
            if (lower == L"max" || lower == L"unlimited" || lower == L"inf") {
                addUnique(-1);
            } else if (lower == L"auto" || lower == L"native" || lower == L"refresh") {
                addUnique(ResolveFpsValue(0, refreshRate));
            } else {
                int parsed = 0;
                if (TryParseIntAutoBase(lower, parsed)) {
                    addUnique(ResolveFpsValue(parsed, refreshRate));
                }
            }
        }
        if (comma == std::wstring::npos) break;
        pos = comma + 1;
    }

    if (result.empty()) {
        addUnique(60);
        addUnique(120);
        addUnique(ResolveFpsValue(0, refreshRate));
        addUnique(-1);
    }
    return result;
}

int NextPresetFps(int currentFps, const std::vector<int>& presets) {
    if (presets.empty()) return currentFps;
    for (size_t i = 0; i < presets.size(); ++i) {
        if (presets[i] == currentFps) {
            return presets[(i + 1) % presets.size()];
        }
    }
    if (currentFps > 0) {
        for (int p : presets) {
            if (p > currentFps) return p;
        }
        for (int p : presets) {
            if (p < 0) return p;
        }
    }
    return presets.front();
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

    if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        size_t wlen = (raw.size() - 2) / 2;
        outText.resize(wlen);
        for (size_t i = 0; i < wlen; ++i) {
            outText[i] = static_cast<wchar_t>(raw[2 + i * 2] | (static_cast<unsigned short>(raw[3 + i * 2]) << 8));
        }
        return true;
    }

    if (raw.size() >= 2 && raw[0] == 0xFE && raw[1] == 0xFF) {
        size_t wlen = (raw.size() - 2) / 2;
        outText.resize(wlen);
        for (size_t i = 0; i < wlen; ++i) {
            outText[i] = static_cast<wchar_t>((static_cast<unsigned short>(raw[2 + i * 2]) << 8) | raw[3 + i * 2]);
        }
        return true;
    }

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
        "; Priconne DMM FPS Unlocker 配置文件 (pcr_fps.ini)\r\n"
        "; 游戏前台热键: F9 切换档位 | F10 开关解锁/原版 | F11 热重载配置\r\n"
        "\r\n"
        "[General]\r\n"
        "; 目标帧率: 0=自动采用主显示器刷新率, -1=无限制, 或指定数值如 60 / 120 / 144\r\n"
        "fps = 0\r\n"
        "\r\n"
        "; F9 循环切换档位 (逗号分隔; 0=主显示器刷新率并自动去重, -1=无限制)\r\n"
        "presets = 60, 120, 0, -1\r\n"
        "\r\n"
        "; 默认开启解锁: 1=开启, 0=关闭(原版帧率)\r\n"
        "enabled = 1\r\n"
        "\r\n"
        "; 窗口切后台时自动降帧: 0=不降帧, 例如 30=后台降到 30fps\r\n"
        "background_fps = 0\r\n"
        "\r\n"
        "; 在游戏窗口标题栏显示实时 FPS 与当前档位: 1=显示, 0=隐藏\r\n"
        "show_fps_in_title = 1\r\n"
        "\r\n"
        "; 热键虚拟键码 (十六进制或十进制, 0=禁用): 0x78=F9, 0x79=F10, 0x7A=F11\r\n"
        "cycle_key = 0x78\r\n"
        "toggle_key = 0x79\r\n"
        "reload_key = 0x7A\r\n"
        "\r\n"
        "; 运行日志 (排查问题时改为 1 并按 F11): 1=写入 pcr_fps.log, 0=关闭\r\n"
        "log = 0\r\n";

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

    int refreshRate = QueryPrimaryRefreshRate();

    cfg.enabled           = ParseBoolValue(readStr(L"enabled", L"1"), true);
    cfg.fps               = ParseIntAutoBase(readStr(L"fps", L"0"), 0);
    cfg.resolved_fps      = ResolveFpsValue(cfg.fps, refreshRate);
    cfg.presets           = ParsePresetsString(readStr(L"presets", L"60, 120, 0, -1"), refreshRate);
    cfg.background_fps    = ParseIntAutoBase(readStr(L"background_fps", L"0"), 0);
    cfg.show_fps_in_title = ParseBoolValue(readStr(L"show_fps_in_title", L"1"), true);
    cfg.cycle_key         = ParseIntAutoBase(readStr(L"cycle_key", L"0x78"), 0x78);
    cfg.toggle_key        = ParseIntAutoBase(readStr(L"toggle_key", L"0x79"), 0x79);
    cfg.reload_key        = ParseIntAutoBase(readStr(L"reload_key", L"0x7A"), 0x7A);
    cfg.log               = ParseBoolValue(readStr(L"log", L"0"), false);

    if (cfg.background_fps <= 0) {
        cfg.background_fps = 0;
    } else {
        cfg.background_fps = std::clamp(cfg.background_fps, 1, 1000);
    }

    if (cfg.cycle_key < 0 || cfg.cycle_key > 0xFE) {
        cfg.cycle_key = 0x78;
    }
    if (cfg.toggle_key < 0 || cfg.toggle_key > 0xFE) {
        cfg.toggle_key = 0x79;
    }
    if (cfg.reload_key < 0 || cfg.reload_key > 0xFE) {
        cfg.reload_key = 0x7A;
    }
    return cfg;
}

bool SaveFpsToIni(const std::wstring& iniPath, int fpsValue) {
    if (GetFileAttributesW(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        WriteDefaultIni(iniPath);
    }

    std::wstring text;
    if (!ReadIniFileToWide(iniPath, text)) {
        return false;
    }

    std::wstring newLine = L"fps = " + std::to_wstring(fpsValue);
    std::wstring output;
    output.reserve(text.size() + 32);

    std::wstring currentSection;
    bool replaced = false;
    bool hasGeneral = false;
    size_t insertAfterGeneralPos = std::wstring::npos;

    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find_first_of(L"\r\n", pos);
        std::wstring line = (eol == std::wstring::npos) ? text.substr(pos) : text.substr(pos, eol - pos);
        std::wstring newlineSeq;
        if (eol == std::wstring::npos) {
            pos = text.size() + 1;
        } else if (text[eol] == L'\r' && eol + 1 < text.size() && text[eol + 1] == L'\n') {
            newlineSeq = L"\r\n";
            pos = eol + 2;
        } else {
            newlineSeq = text.substr(eol, 1);
            pos = eol + 1;
        }

        std::wstring t = Trim(line);
        if (!t.empty() && t[0] == L'[') {
            size_t close = t.find(L']');
            if (close != std::wstring::npos) {
                currentSection = ToLower(Trim(t.substr(1, close - 1)));
                if (currentSection == L"general") {
                    hasGeneral = true;
                }
            }
            output += line;
            output += newlineSeq;
            if (currentSection == L"general" && insertAfterGeneralPos == std::wstring::npos) {
                insertAfterGeneralPos = output.size();
            }
            continue;
        }

        if (!replaced && currentSection == L"general" && !t.empty() && t[0] != L';' && t[0] != L'#') {
            size_t eq = t.find(L'=');
            if (eq != std::wstring::npos && ToLower(Trim(t.substr(0, eq))) == L"fps") {
                output += newLine;
                output += newlineSeq.empty() ? L"\r\n" : newlineSeq;
                replaced = true;
                continue;
            }
        }

        output += line;
        output += newlineSeq;
    }

    if (!replaced) {
        if (hasGeneral && insertAfterGeneralPos != std::wstring::npos) {
            output.insert(insertAfterGeneralPos, newLine + L"\r\n");
        } else {
            if (!output.empty() && output.back() != L'\n') output += L"\r\n";
            output += L"[General]\r\n" + newLine + L"\r\n";
        }
    }

    int needed = WideCharToMultiByte(CP_UTF8, 0, output.data(), static_cast<int>(output.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return false;
    std::string utf8(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, output.data(), static_cast<int>(output.size()), utf8.data(), needed, nullptr, nullptr);

    std::wstring tmpPath = iniPath + L".tmp";
    HANDLE hFile = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(hFile, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(hFile);
    if (!ok || written != utf8.size()) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), iniPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

int ComputeEffectiveFps(int gameRequested, const PluginConfig& cfg, bool isBg) {
    if (!cfg.enabled) {
        return gameRequested;
    }
    if (isBg && cfg.background_fps > 0) {
        return cfg.background_fps;
    }
    return cfg.resolved_fps;
}

int ComputeEffectiveVsync(int gameRequested, const PluginConfig& cfg) {
    if (!cfg.enabled) {
        return gameRequested;
    }
    return 0;
}
