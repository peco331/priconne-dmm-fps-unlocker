#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <exception>
#include <mutex>
#include <string>
#include <vector>

#include "MinHook.h"
#include "config.h"

namespace {

using Il2CppResolveIcallFn = void* (__cdecl*)(const char* name);
using Il2CppDomainGetFn    = void* (__cdecl*)();
using SetIntIcallFn        = void  (__cdecl*)(int value);
using GetIntIcallFn        = int   (__cdecl*)();

struct ResolvedIcalls {
    void* setTargetFrameRate   = nullptr;
    void* getTargetFrameRate   = nullptr;
    void* setVSyncCount        = nullptr;
    void* getVSyncCount        = nullptr;
    void* getRenderedFrameCnt  = nullptr;
    const char* source         = "unknown";
};

HMODULE g_selfModule   = nullptr;
HANDLE  g_workerThread = nullptr;
HANDLE  g_stopEvent    = nullptr;
std::atomic<bool> g_stopRequested{false};

std::wstring g_baseDir;
std::wstring g_iniPath;
std::wstring g_logPath;

std::mutex g_logMutex;
HANDLE g_logHandle = INVALID_HANDLE_VALUE;
bool g_logCreatedOnce = false;
std::atomic<bool> g_logEnabled{true};

// All FPS/config policy state is protected by g_stateMutex.
// Rule: NEVER call LogMsg() or acquire g_logMutex while holding g_stateMutex.
std::mutex g_stateMutex;
PluginConfig g_cfg;
uint64_t g_cfgVersion = 1;
int g_lastGameRequestedFps = 30;
int g_lastAppliedFps = -999;
bool g_isBackground = false;
bool g_highFpsActive = false;
ULONGLONG g_highFpsSinceMs = 0;
bool g_battleConfirmed = false;

// Original Unity icall trampolines / pointers
SetIntIcallFn g_origSetTargetFrameRate  = nullptr;
GetIntIcallFn g_origGetTargetFrameRate  = nullptr;
SetIntIcallFn g_origSetVSyncCount       = nullptr;
GetIntIcallFn g_origGetVSyncCount       = nullptr;
GetIntIcallFn g_origGetRenderedFrameCnt = nullptr;

// VSync & main-thread readiness state
std::atomic<int>      g_lastGameRequestedVsync{0};
std::atomic<int>      g_lastAppliedVsync{-999};
std::atomic<bool>     g_hasGameVsync{false};
std::atomic<uint64_t> g_appliedVsyncVersion{0};
std::atomic<bool>     g_hooksInstalled{false};
std::atomic<bool>     g_mainThreadSeen{false};

// Window title display state (worker thread only)
HWND g_gameHwnd = nullptr;
std::wstring g_lastTitleSet;
bool g_titleModified = false;

void LogMsg(const char* fmt, ...) {
    if (!g_logEnabled.load(std::memory_order_relaxed)) return;

    char body[1024] = {};
    va_list args;
    va_start(args, fmt);
    int bodyLen = vsnprintf(body, sizeof(body), fmt, args);
    va_end(args);
    if (bodyLen < 0) return;

    SYSTEMTIME st = {};
    GetLocalTime(&st);

    char line[1152] = {};
    int lineLen = snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] %s\r\n",
                           st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, body);
    if (lineLen <= 0) return;
    DWORD toWrite = static_cast<DWORD>((lineLen < static_cast<int>(sizeof(line))) ? lineLen : (sizeof(line) - 1));

    std::lock_guard<std::mutex> lk(g_logMutex);
    if (g_logHandle == INVALID_HANDLE_VALUE && !g_logPath.empty()) {
        DWORD disposition = g_logCreatedOnce ? OPEN_ALWAYS : CREATE_ALWAYS;
        g_logHandle = CreateFileW(
            g_logPath.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            disposition,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (g_logHandle != INVALID_HANDLE_VALUE) {
            if (g_logCreatedOnce) {
                LARGE_INTEGER zero = {};
                SetFilePointerEx(g_logHandle, zero, nullptr, FILE_END);
            }
            g_logCreatedOnce = true;
        }
    }
    if (g_logHandle == INVALID_HANDLE_VALUE) return;

    DWORD written = 0;
    WriteFile(g_logHandle, line, toWrite, &written, nullptr);
}

void CloseLogFile() {
    std::lock_guard<std::mutex> lk(g_logMutex);
    if (g_logHandle != INVALID_HANDLE_VALUE) {
        CloseHandle(g_logHandle);
        g_logHandle = INVALID_HANDLE_VALUE;
    }
}

bool SleepInterruptible(DWORD ms) {
    if (g_stopRequested.load(std::memory_order_acquire)) return false;
    if (g_stopEvent) {
        DWORD r = WaitForSingleObject(g_stopEvent, ms);
        return r == WAIT_TIMEOUT && !g_stopRequested.load(std::memory_order_acquire);
    }
    Sleep(ms);
    return !g_stopRequested.load(std::memory_order_acquire);
}

bool IsTargetGameProcess() {
    wchar_t exePath[1024] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(_countof(exePath)));
    if (len == 0 || len >= _countof(exePath)) {
        return false;
    }
    const wchar_t* fileName = wcsrchr(exePath, L'\\');
    fileName = fileName ? (fileName + 1) : exePath;
    return _wcsicmp(fileName, L"PrincessConnectReDive.exe") == 0;
}

std::wstring GetModuleDirectory(HMODULE mod) {
    wchar_t path[1024] = {};
    DWORD len = GetModuleFileNameW(mod, path, static_cast<DWORD>(_countof(path)));
    if (len == 0 || len >= _countof(path)) {
        return L".";
    }
    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash) *slash = L'\0';
    return std::wstring(path);
}

PluginConfig GetConfigSnapshot() {
    std::lock_guard<std::mutex> lk(g_stateMutex);
    return g_cfg;
}

// Re-evaluates high-FPS / battle confirmation state under g_stateMutex.
void UpdateBattleStateLocked(int gameReq, ULONGLONG nowMs) {
    bool isHigh = (gameReq >= g_cfg.battle_threshold);
    if (isHigh) {
        if (!g_highFpsActive) {
            g_highFpsActive = true;
            g_highFpsSinceMs = nowMs;
            g_battleConfirmed = (g_cfg.battle_delay_ms <= 0);
        } else if (!g_battleConfirmed && (nowMs - g_highFpsSinceMs) >= static_cast<ULONGLONG>(g_cfg.battle_delay_ms)) {
            g_battleConfirmed = true;
        }
    } else {
        g_highFpsActive = false;
        g_highFpsSinceMs = 0;
        g_battleConfirmed = false;
    }
}

void ApplyCurrentPolicy(const char* reason) {
    if (!g_hooksInstalled.load(std::memory_order_acquire)) return;

    PluginConfig cfgSnapshot;
    int gameFps = 0;
    int targetFps = 0;
    int gameVsync = g_lastGameRequestedVsync.load(std::memory_order_relaxed);
    int targetVsync = 0;
    bool isBgSnapshot = false;
    bool battleSnapshot = false;

    {
        std::lock_guard<std::mutex> lk(g_stateMutex);
        ULONGLONG nowMs = GetTickCount64();
        gameFps = g_lastGameRequestedFps;
        UpdateBattleStateLocked(gameFps, nowMs);
        cfgSnapshot = g_cfg;
        isBgSnapshot = g_isBackground;
        battleSnapshot = g_battleConfirmed;
        targetFps = ComputeEffectiveFps(gameFps, cfgSnapshot, isBgSnapshot, battleSnapshot);
        targetVsync = ComputeEffectiveVsync(gameVsync, cfgSnapshot);
        g_lastAppliedFps = targetFps;
        if (g_origSetTargetFrameRate) {
            g_origSetTargetFrameRate(targetFps);
        }
    }

    LogMsg("[%s] enabled=%d mode=%s bg=%d battle=%d game_fps=%d -> applied_fps=%d, pending_vsync=%d (game_vsync=%d)",
           reason, cfgSnapshot.enabled ? 1 : 0, FpsModeToString(cfgSnapshot.mode), isBgSnapshot ? 1 : 0,
           battleSnapshot ? 1 : 0, gameFps, targetFps, targetVsync, gameVsync);
}

void SyncVsyncOnMainThread(const PluginConfig& cfg, uint64_t cfgVersion) {
    if (!g_origSetVSyncCount) return;

    if (!g_hasGameVsync.exchange(true, std::memory_order_acq_rel) && g_origGetVSyncCount) {
        int curVsync = g_origGetVSyncCount();
        g_lastGameRequestedVsync.store(curVsync, std::memory_order_relaxed);
        LogMsg("[main_thread] Initial Unity vSyncCount = %d", curVsync);
    }

    int gameVsync = g_lastGameRequestedVsync.load(std::memory_order_relaxed);
    int targetVsync = ComputeEffectiveVsync(gameVsync, cfg);
    uint64_t appliedVer = g_appliedVsyncVersion.load(std::memory_order_acquire);
    int prevApplied = g_lastAppliedVsync.load(std::memory_order_relaxed);

    if (appliedVer != cfgVersion || prevApplied != targetVsync) {
        g_origSetVSyncCount(targetVsync);
        g_lastAppliedVsync.store(targetVsync, std::memory_order_relaxed);
        g_appliedVsyncVersion.store(cfgVersion, std::memory_order_release);
        LogMsg("[main_thread_vsync] game_vsync=%d -> applied_vsync=%d (enabled=%d disable_vsync=%d)",
               gameVsync, targetVsync, cfg.enabled ? 1 : 0, cfg.disable_vsync ? 1 : 0);
    }
}

void __cdecl Hook_SetTargetFrameRate(int value) {
    g_mainThreadSeen.store(true, std::memory_order_release);

    PluginConfig cfgSnapshot;
    uint64_t versionSnapshot = 0;
    bool isBgSnapshot = false;
    bool battleSnapshot = false;
    int prevReq = 0;
    int prevApplied = 0;
    int applied = 0;

    {
        std::lock_guard<std::mutex> lk(g_stateMutex);
        ULONGLONG nowMs = GetTickCount64();
        prevReq = g_lastGameRequestedFps;
        g_lastGameRequestedFps = value;
        UpdateBattleStateLocked(value, nowMs);
        cfgSnapshot = g_cfg;
        versionSnapshot = g_cfgVersion;
        isBgSnapshot = g_isBackground;
        battleSnapshot = g_battleConfirmed;
        applied = ComputeEffectiveFps(value, cfgSnapshot, isBgSnapshot, battleSnapshot);
        prevApplied = g_lastAppliedFps;
        g_lastAppliedFps = applied;
        if (g_origSetTargetFrameRate) {
            g_origSetTargetFrameRate(applied);
        }
    }

    SyncVsyncOnMainThread(cfgSnapshot, versionSnapshot);

    if (value != prevReq || applied != prevApplied) {
        LogMsg("[set_targetFrameRate] game_req=%d -> applied=%d (enabled=%d mode=%s battle=%d bg=%d)",
               value, applied, cfgSnapshot.enabled ? 1 : 0, FpsModeToString(cfgSnapshot.mode),
               battleSnapshot ? 1 : 0, isBgSnapshot ? 1 : 0);
    }
}

void __cdecl Hook_SetVSyncCount(int value) {
    g_mainThreadSeen.store(true, std::memory_order_release);
    g_hasGameVsync.store(true, std::memory_order_release);
    int prevReq = g_lastGameRequestedVsync.exchange(value, std::memory_order_relaxed);

    PluginConfig cfgSnapshot;
    uint64_t versionSnapshot = 0;
    {
        std::lock_guard<std::mutex> lk(g_stateMutex);
        cfgSnapshot = g_cfg;
        versionSnapshot = g_cfgVersion;
    }

    int applied = ComputeEffectiveVsync(value, cfgSnapshot);
    int prevApplied = g_lastAppliedVsync.exchange(applied, std::memory_order_relaxed);
    g_appliedVsyncVersion.store(versionSnapshot, std::memory_order_release);

    if (value != prevReq || applied != prevApplied) {
        LogMsg("[set_vSyncCount] game_req=%d -> applied=%d (enabled=%d)",
               value, applied, cfgSnapshot.enabled ? 1 : 0);
    }

    if (g_origSetVSyncCount) {
        g_origSetVSyncCount(applied);
    }
}

std::string DescribeAddressModule(void* addr) {
    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(addr), &mod) || !mod) {
        return "unknown";
    }
    char name[1024] = {};
    if (GetModuleFileNameA(mod, name, static_cast<DWORD>(_countof(name))) == 0) {
        return "unknown";
    }
    const char* base = strrchr(name, '\\');
    base = base ? (base + 1) : name;
    uintptr_t offset = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
    char out[256] = {};
    snprintf(out, sizeof(out), "%s+0x%llX", base, static_cast<unsigned long long>(offset));
    return std::string(out);
}

bool IsCurrentProcessForeground() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

struct FindMainWindowCtx {
    DWORD pid = 0;
    HWND  found = nullptr;
};

BOOL CALLBACK EnumMainWindowProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<FindMainWindowCtx*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;

    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, static_cast<int>(_countof(cls))) > 0 && _wcsicmp(cls, L"UnityWndClass") == 0) {
        ctx->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND FindGameWindow() {
    if (g_gameHwnd && IsWindow(g_gameHwnd)) {
        return g_gameHwnd;
    }
    FindMainWindowCtx ctx;
    ctx.pid = GetCurrentProcessId();
    EnumWindows(EnumMainWindowProc, reinterpret_cast<LPARAM>(&ctx));
    g_gameHwnd = ctx.found;
    return g_gameHwnd;
}

void UpdateWindowTitle(double measuredFps, bool hasMeasuredFps, const wchar_t* flashTag) {
    PluginConfig cfg;
    int appliedFps = 0;
    bool battleConfirmed = false;
    bool isBg = false;
    {
        std::lock_guard<std::mutex> lk(g_stateMutex);
        cfg = g_cfg;
        appliedFps = g_lastAppliedFps;
        battleConfirmed = g_battleConfirmed;
        isBg = g_isBackground;
    }

    HWND hwnd = FindGameWindow();
    if (!hwnd) return;

    if (!cfg.show_fps_in_title) {
        if (g_titleModified) {
            SendMessageTimeoutW(hwnd, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"PrincessConnectReDive"),
                                SMTO_ABORTIFHUNG, 150, nullptr);
            g_lastTitleSet = L"PrincessConnectReDive";
            g_titleModified = false;
        }
        return;
    }

    const wchar_t* modeW = L"smart";
    switch (cfg.mode) {
        case FpsMode::Smart:  modeW = battleConfirmed ? L"smart/battle" : L"smart"; break;
        case FpsMode::Always: modeW = L"always"; break;
        case FpsMode::Cap60:  modeW = L"cap60"; break;
        case FpsMode::Off:    modeW = L"off"; break;
    }

    wchar_t title[256] = {};
    wchar_t fpsBuf[48] = {};
    if (hasMeasuredFps) {
        swprintf_s(fpsBuf, L"%d FPS", static_cast<int>(measuredFps + 0.5));
    } else if (appliedFps > 0) {
        swprintf_s(fpsBuf, L"cap %d", appliedFps);
    } else {
        wcscpy_s(fpsBuf, L"uncapped");
    }

    if (!cfg.enabled) {
        if (flashTag && flashTag[0]) {
            swprintf_s(title, L"PrincessConnectReDive  [%s | OFF | %s]", fpsBuf, flashTag);
        } else {
            swprintf_s(title, L"PrincessConnectReDive  [%s | OFF]", fpsBuf);
        }
    } else if (isBg && cfg.background_fps > 0) {
        swprintf_s(title, L"PrincessConnectReDive  [%s | %s | BG]", fpsBuf, modeW);
    } else if (flashTag && flashTag[0]) {
        swprintf_s(title, L"PrincessConnectReDive  [%s | %s | %s]", fpsBuf, modeW, flashTag);
    } else {
        swprintf_s(title, L"PrincessConnectReDive  [%s | %s]", fpsBuf, modeW);
    }

    std::wstring nextTitle(title);
    if (nextTitle != g_lastTitleSet) {
        DWORD_PTR res = 0;
        if (SendMessageTimeoutW(hwnd, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(nextTitle.c_str()),
                                SMTO_ABORTIFHUNG, 150, &res)) {
            g_lastTitleSet = nextTitle;
            g_titleModified = true;
        }
    }
}

bool IsExecutableCodePtr(const void* addr) {
    if (!addr) return false;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (VirtualQuery(addr, &mbi, sizeof(mbi)) != sizeof(mbi)) {
        return false;
    }
    if (mbi.State != MEM_COMMIT) return false;
    DWORD prot = mbi.Protect & 0xFF;
    return prot == PAGE_EXECUTE || prot == PAGE_EXECUTE_READ ||
           prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
}

struct AddrRange {
    uintptr_t start = 0;
    uintptr_t end   = 0;
};

bool InRanges(uintptr_t addr, const std::vector<AddrRange>& ranges) {
    for (const auto& r : ranges) {
        if (addr >= r.start && addr < r.end) return true;
    }
    return false;
}

const uint8_t* FindExactCStringInRange(const AddrRange& range, const char* needle) {
    size_t len = strlen(needle) + 1;  // include trailing NUL
    if (range.end <= range.start || (range.end - range.start) < len) return nullptr;

    const uint8_t* base = reinterpret_cast<const uint8_t*>(range.start);
    size_t total = range.end - range.start;
    for (size_t i = 0; i + len <= total; ++i) {
        if (base[i] == static_cast<uint8_t>(needle[0]) && memcmp(base + i, needle, len) == 0) {
            if (i == 0 || base[i - 1] == 0) {
                return base + i;
            }
        }
    }
    return nullptr;
}

bool IsValidIcallNamePtr(uintptr_t ptr, const std::vector<AddrRange>& rdataRanges) {
    const AddrRange* owner = nullptr;
    for (const auto& r : rdataRanges) {
        if (ptr >= r.start && ptr < r.end) {
            owner = &r;
            break;
        }
    }
    if (!owner) return false;

    const char* s = reinterpret_cast<const char*>(ptr);
    size_t maxLen = static_cast<size_t>(owner->end - ptr);
    if (maxLen > 256) maxLen = 256;

    bool hasDoubleColon = false;
    size_t len = 0;
    for (; len < maxLen; ++len) {
        unsigned char c = static_cast<unsigned char>(s[len]);
        if (c == 0) break;
        if (c < 0x20 || c >= 0x7F) return false;
        if (c == ':' && len + 1 < maxLen && s[len + 1] == ':') {
            hasDoubleColon = true;
        }
    }
    return len >= 5 && len < maxLen && s[len] == '\0' && hasDoubleColon;
}

// Tier-1 resolver: reads UnityPlayer.dll's own unpacked .rdata icall registration tables
// (parallel s_Funcs[N] and s_Names[N] arrays) without touching CrackProof-packed GameAssembly.dll.
bool ResolveIcallsFromUnityPlayer(ResolvedIcalls& out) {
    HMODULE hUnity = GetModuleHandleW(L"UnityPlayer.dll");
    if (!hUnity) return false;

    auto base = reinterpret_cast<uintptr_t>(hUnity);
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }

    std::vector<AddrRange> execRanges;
    std::vector<AddrRange> rdataRanges;
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        uintptr_t secStart = base + sec[i].VirtualAddress;
        uintptr_t secSize  = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (secSize == 0) continue;
        AddrRange r{secStart, secStart + secSize};
        DWORD ch = sec[i].Characteristics;
        if ((ch & IMAGE_SCN_MEM_EXECUTE) != 0) {
            execRanges.push_back(r);
        } else if ((ch & IMAGE_SCN_MEM_READ) != 0 && (ch & IMAGE_SCN_MEM_WRITE) == 0) {
            rdataRanges.push_back(r);
        }
    }
    if (execRanges.empty() || rdataRanges.empty()) return false;

    auto findStr = [&](const char* name) -> uintptr_t {
        for (const auto& r : rdataRanges) {
            if (const uint8_t* p = FindExactCStringInRange(r, name)) {
                return reinterpret_cast<uintptr_t>(p);
            }
        }
        return 0;
    };

    uintptr_t strSetFps      = findStr("UnityEngine.Application::set_targetFrameRate");
    uintptr_t strGetFps      = findStr("UnityEngine.Application::get_targetFrameRate");
    uintptr_t strSetVsync    = findStr("UnityEngine.QualitySettings::set_vSyncCount");
    uintptr_t strGetVsync    = findStr("UnityEngine.QualitySettings::get_vSyncCount");
    uintptr_t strRendFrames  = findStr("UnityEngine.Time::get_renderedFrameCount");
    uintptr_t strFrameCount  = findStr("UnityEngine.Time::get_frameCount");
    if (!strSetFps || !strSetVsync) return false;

    const uintptr_t* slotSetFps = nullptr;
    const AddrRange* tableRange = nullptr;
    for (const auto& r : rdataRanges) {
        uintptr_t alignedStart = (r.start + 7) & ~static_cast<uintptr_t>(7);
        uintptr_t alignedEnd   = r.end & ~static_cast<uintptr_t>(7);
        for (uintptr_t addr = alignedStart; addr < alignedEnd; addr += sizeof(uintptr_t)) {
            if (*reinterpret_cast<const uintptr_t*>(addr) == strSetFps) {
                slotSetFps = reinterpret_cast<const uintptr_t*>(addr);
                tableRange = &r;
                break;
            }
        }
        if (slotSetFps) break;
    }
    if (!slotSetFps || !tableRange) return false;

    auto rangeMin = reinterpret_cast<const uintptr_t*>((tableRange->start + 7) & ~static_cast<uintptr_t>(7));
    auto rangeMax = reinterpret_cast<const uintptr_t*>(tableRange->end & ~static_cast<uintptr_t>(7));

    const uintptr_t* namesBegin = slotSetFps;
    while (namesBegin > rangeMin && IsValidIcallNamePtr(*(namesBegin - 1), rdataRanges)) {
        --namesBegin;
    }
    const uintptr_t* namesEnd = slotSetFps + 1;
    while (namesEnd < rangeMax && IsValidIcallNamePtr(*namesEnd, rdataRanges)) {
        ++namesEnd;
    }

    size_t count = static_cast<size_t>(namesEnd - namesBegin);
    if (count < 4) return false;

    size_t idxSetFps     = static_cast<size_t>(slotSetFps - namesBegin);
    size_t idxGetFps     = count;
    size_t idxSetVsync   = count;
    size_t idxGetVsync   = count;
    size_t idxRendFrames = count;
    size_t idxFrameCount = count;
    for (size_t i = 0; i < count; ++i) {
        uintptr_t p = namesBegin[i];
        if (p == strGetFps) idxGetFps = i;
        else if (p == strSetVsync) idxSetVsync = i;
        else if (p == strGetVsync) idxGetVsync = i;
        else if (strRendFrames && p == strRendFrames) idxRendFrames = i;
        else if (strFrameCount && p == strFrameCount) idxFrameCount = i;
    }
    if (idxSetVsync == count) return false;

    const uintptr_t* funcsBegin = nullptr;
    {
        const uintptr_t* p = namesBegin;
        int skipped = 0;
        while (p > rangeMin && *(p - 1) == 0 && skipped < 8) {
            --p;
            ++skipped;
        }
        const uintptr_t* funcsEnd = p;
        while (p > rangeMin && InRanges(*(p - 1), execRanges)) {
            --p;
        }
        if (static_cast<size_t>(funcsEnd - p) == count) {
            funcsBegin = p;
        }
    }
    if (!funcsBegin) {
        const uintptr_t* p = namesEnd;
        int skipped = 0;
        while (p < rangeMax && *p == 0 && skipped < 8) {
            ++p;
            ++skipped;
        }
        const uintptr_t* candBegin = p;
        while (p < rangeMax && InRanges(*p, execRanges)) {
            ++p;
        }
        if (static_cast<size_t>(p - candBegin) == count) {
            funcsBegin = candBegin;
        }
    }
    if (!funcsBegin) return false;

    void* fnSetFps     = reinterpret_cast<void*>(funcsBegin[idxSetFps]);
    void* fnGetFps     = (idxGetFps < count) ? reinterpret_cast<void*>(funcsBegin[idxGetFps]) : nullptr;
    void* fnSetVsync   = reinterpret_cast<void*>(funcsBegin[idxSetVsync]);
    void* fnGetVsync   = (idxGetVsync < count) ? reinterpret_cast<void*>(funcsBegin[idxGetVsync]) : nullptr;
    void* fnRendFrames = (idxRendFrames < count) ? reinterpret_cast<void*>(funcsBegin[idxRendFrames])
                       : ((idxFrameCount < count) ? reinterpret_cast<void*>(funcsBegin[idxFrameCount]) : nullptr);

    if (!IsExecutableCodePtr(fnSetFps) || !IsExecutableCodePtr(fnSetVsync)) return false;
    if (fnGetFps && (!IsExecutableCodePtr(fnGetFps) || fnGetFps == fnSetFps)) return false;
    if (fnGetVsync && (!IsExecutableCodePtr(fnGetVsync) || fnGetVsync == fnSetVsync)) return false;
    if (fnRendFrames && !IsExecutableCodePtr(fnRendFrames)) fnRendFrames = nullptr;

    out.setTargetFrameRate  = fnSetFps;
    out.getTargetFrameRate  = fnGetFps;
    out.setVSyncCount       = fnSetVsync;
    out.getVSyncCount       = fnGetVsync;
    out.getRenderedFrameCnt = fnRendFrames;
    out.source              = "UnityPlayer.dll rdata table";
    return true;
}

// Tier-2 fallback resolver: uses GameAssembly.dll!il2cpp_resolve_icall after confirming
// GameAssembly's code page is executable and IL2CPP domain initialization has completed.
bool ResolveIcallsFromGameAssembly(HMODULE hGameAssembly, ResolvedIcalls& out) {
    auto resolveIcall = reinterpret_cast<Il2CppResolveIcallFn>(
        GetProcAddress(hGameAssembly, "il2cpp_resolve_icall"));
    auto domainGet = reinterpret_cast<Il2CppDomainGetFn>(
        GetProcAddress(hGameAssembly, "il2cpp_domain_get"));

    LogMsg("Falling back to GameAssembly.dll!il2cpp_resolve_icall=%p (il2cpp_domain_get=%p)",
           reinterpret_cast<void*>(resolveIcall), reinterpret_cast<void*>(domainGet));
    if (!resolveIcall) return false;

    for (int i = 0; i < 600 && !g_stopRequested.load(std::memory_order_acquire); ++i) {
        if (IsExecutableCodePtr(reinterpret_cast<const void*>(resolveIcall))) {
            if (!domainGet || !IsExecutableCodePtr(reinterpret_cast<const void*>(domainGet)) || domainGet() != nullptr) {
                break;
            }
        }
        if (!SleepInterruptible(50)) return false;
    }
    if (g_stopRequested.load(std::memory_order_acquire)) return false;
    if (!IsExecutableCodePtr(reinterpret_cast<const void*>(resolveIcall))) {
        LogMsg("ERROR: il2cpp_resolve_icall address is not executable");
        return false;
    }

    int targetResolvedAtAttempt = -1;
    for (int attempt = 0; attempt < 600 && !g_stopRequested.load(std::memory_order_acquire); ++attempt) {
        if (!out.setTargetFrameRate) {
            out.setTargetFrameRate = resolveIcall("UnityEngine.Application::set_targetFrameRate");
            if (out.setTargetFrameRate) {
                targetResolvedAtAttempt = attempt;
            }
        }
        if (!out.setVSyncCount) {
            out.setVSyncCount = resolveIcall("UnityEngine.QualitySettings::set_vSyncCount");
        }
        if (out.setTargetFrameRate && (out.setVSyncCount || (attempt - targetResolvedAtAttempt >= 40))) {
            out.getTargetFrameRate  = resolveIcall("UnityEngine.Application::get_targetFrameRate");
            out.getVSyncCount       = resolveIcall("UnityEngine.QualitySettings::get_vSyncCount");
            out.getRenderedFrameCnt = resolveIcall("UnityEngine.Time::get_renderedFrameCount");
            if (!out.getRenderedFrameCnt) {
                out.getRenderedFrameCnt = resolveIcall("UnityEngine.Time::get_frameCount");
            }
            out.source = "GameAssembly.dll il2cpp_resolve_icall";
            return true;
        }
        if (!SleepInterruptible(50)) return false;
    }
    return false;
}

bool InstallUnityHooks() {
    LogMsg("Waiting for GameAssembly.dll...");

    HMODULE hGameAssembly = nullptr;
    for (int attempt = 0; attempt < 1200 && !g_stopRequested.load(std::memory_order_acquire); ++attempt) {
        hGameAssembly = GetModuleHandleW(L"GameAssembly.dll");
        if (hGameAssembly) {
            LogMsg("GameAssembly.dll loaded at %p", static_cast<void*>(hGameAssembly));
            break;
        }
        if (!SleepInterruptible(50)) return false;
    }

    if (g_stopRequested.load(std::memory_order_acquire)) return false;
    if (!hGameAssembly) {
        LogMsg("ERROR: Timed out waiting for GameAssembly.dll");
        return false;
    }

    ResolvedIcalls icalls;
    if (!ResolveIcallsFromUnityPlayer(icalls)) {
        if (!ResolveIcallsFromGameAssembly(hGameAssembly, icalls)) {
            LogMsg("ERROR: Failed to resolve UnityEngine.Application::set_targetFrameRate");
            return false;
        }
    }

    LogMsg("Resolved icalls via %s:", icalls.source);
    LogMsg("  set_targetFrameRate = %p (%s)", icalls.setTargetFrameRate, DescribeAddressModule(icalls.setTargetFrameRate).c_str());
    if (icalls.getTargetFrameRate) {
        LogMsg("  get_targetFrameRate = %p (%s)", icalls.getTargetFrameRate, DescribeAddressModule(icalls.getTargetFrameRate).c_str());
    }
    if (icalls.setVSyncCount) {
        LogMsg("  set_vSyncCount      = %p (%s)", icalls.setVSyncCount, DescribeAddressModule(icalls.setVSyncCount).c_str());
    }
    if (icalls.getVSyncCount) {
        LogMsg("  get_vSyncCount      = %p (%s)", icalls.getVSyncCount, DescribeAddressModule(icalls.getVSyncCount).c_str());
    }
    if (icalls.getRenderedFrameCnt) {
        LogMsg("  get_renderedFrame   = %p (%s)", icalls.getRenderedFrameCnt, DescribeAddressModule(icalls.getRenderedFrameCnt).c_str());
    }

    g_origGetTargetFrameRate  = reinterpret_cast<GetIntIcallFn>(icalls.getTargetFrameRate);
    g_origGetVSyncCount       = reinterpret_cast<GetIntIcallFn>(icalls.getVSyncCount);
    g_origGetRenderedFrameCnt = reinterpret_cast<GetIntIcallFn>(icalls.getRenderedFrameCnt);

    MH_STATUS st = MH_Initialize();
    if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
        LogMsg("ERROR: MH_Initialize failed: %d", static_cast<int>(st));
        return false;
    }

    st = MH_CreateHook(icalls.setTargetFrameRate, reinterpret_cast<LPVOID>(&Hook_SetTargetFrameRate),
                       reinterpret_cast<LPVOID*>(&g_origSetTargetFrameRate));
    if (st != MH_OK) {
        LogMsg("ERROR: MH_CreateHook(set_targetFrameRate) failed: %d", static_cast<int>(st));
        MH_Uninitialize();
        return false;
    }

    if (icalls.setVSyncCount) {
        st = MH_CreateHook(icalls.setVSyncCount, reinterpret_cast<LPVOID>(&Hook_SetVSyncCount),
                           reinterpret_cast<LPVOID*>(&g_origSetVSyncCount));
        if (st != MH_OK) {
            LogMsg("WARN: MH_CreateHook(set_vSyncCount) failed: %d", static_cast<int>(st));
        }
    }

    st = MH_EnableHook(MH_ALL_HOOKS);
    if (st != MH_OK) {
        LogMsg("ERROR: MH_EnableHook failed: %d", static_cast<int>(st));
        MH_Uninitialize();
        return false;
    }

    if (g_origGetTargetFrameRate) {
        int curFps = g_origGetTargetFrameRate();
        LogMsg("Initial Unity targetFrameRate = %d", curFps);
        std::lock_guard<std::mutex> lk(g_stateMutex);
        g_lastGameRequestedFps = curFps;
    }

    g_hooksInstalled.store(true, std::memory_order_release);
    ApplyCurrentPolicy("init");
    return true;
}

bool SafeReadRenderedFrameCount(int& outFrames) {
    GetIntIcallFn fn = g_origGetRenderedFrameCnt;
    if (!fn) return false;
    __try {
        outFrames = fn();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void RunWorkerLoop() {
    g_baseDir = GetModuleDirectory(g_selfModule);
    g_iniPath = g_baseDir + L"\\pcr_fps.ini";
    g_logPath = g_baseDir + L"\\pcr_fps.log";

    PluginConfig initialCfg = LoadPluginConfig(g_iniPath, true);
    g_logEnabled.store(initialCfg.log, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(g_stateMutex);
        g_cfg = initialCfg;
        g_cfgVersion = 1;
    }

    LogMsg("pcr-dmm-fps (dxgi proxy) initialized (pid=%lu, mode=%s, enabled=%d, menu_fps=%d[resolved=%d], battle_fps=%d, threshold=%d, battle_delay_ms=%d, disable_vsync=%d, bg_fps=%d, title=%d, mode_key=0x%X, toggle=0x%X, reload=0x%X)",
           GetCurrentProcessId(),
           FpsModeToString(initialCfg.mode),
           initialCfg.enabled ? 1 : 0,
           initialCfg.menu_fps,
           initialCfg.resolved_menu_fps,
           initialCfg.battle_fps,
           initialCfg.battle_threshold,
           initialCfg.battle_delay_ms,
           initialCfg.disable_vsync ? 1 : 0,
           initialCfg.background_fps,
           initialCfg.show_fps_in_title ? 1 : 0,
           initialCfg.mode_key,
           initialCfg.toggle_key,
           initialCfg.reload_key);

    if (!SleepInterruptible(800)) {
        return;
    }

    if (!InstallUnityHooks()) {
        return;
    }

    bool prevModeDown   = false;
    bool prevToggleDown = false;
    bool prevReloadDown = false;
    ULONGLONG lastHotkeyMs = 0;

    bool hasFrameSample = false;
    int lastFrameCount = 0;
    LARGE_INTEGER qpcFreq = {};
    QueryPerformanceFrequency(&qpcFreq);
    LARGE_INTEGER lastFpsSampleQpc = {};
    ULONGLONG lastTitleTickMs = 0;
    double measuredFps = 0.0;
    bool hasMeasuredFps = false;

    std::wstring flashTag;
    ULONGLONG flashUntilMs = 0;

    while (SleepInterruptible(50)) {
        ULONGLONG nowMs = GetTickCount64();
        PluginConfig cfg = GetConfigSnapshot();
        bool isFg = IsCurrentProcessForeground();
        bool titleNeedsImmediate = false;

        // 1. Check Smart-mode sustained battle confirmation timer
        bool battleJustConfirmed = false;
        {
            std::lock_guard<std::mutex> lk(g_stateMutex);
            if (g_cfg.enabled && g_cfg.mode == FpsMode::Smart &&
                g_highFpsActive && !g_battleConfirmed &&
                (nowMs - g_highFpsSinceMs) >= static_cast<ULONGLONG>(g_cfg.battle_delay_ms)) {
                g_battleConfirmed = true;
                battleJustConfirmed = true;
            }
        }
        if (battleJustConfirmed) {
            ApplyCurrentPolicy("battle_confirmed");
            titleNeedsImmediate = true;
        }

        // 2. Foreground/background throttle if configured
        const char* bgReason = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_stateMutex);
            if (cfg.background_fps > 0) {
                bool nowBg = !isFg;
                if (nowBg != g_isBackground) {
                    g_isBackground = nowBg;
                    bgReason = nowBg ? "focus_lost" : "focus_gained";
                }
            } else if (g_isBackground) {
                g_isBackground = false;
                bgReason = "bg_disabled";
            }
        }
        if (bgReason) {
            ApplyCurrentPolicy(bgReason);
            titleNeedsImmediate = true;
        }

        // 3. Hotkeys (only when game window is foreground, 200ms debounce)
        bool canTriggerKey = (nowMs - lastHotkeyMs) >= 200;

        if (isFg && cfg.mode_key > 0) {
            bool down = (GetAsyncKeyState(cfg.mode_key) & 0x8000) != 0;
            if (down && !prevModeDown && canTriggerKey) {
                lastHotkeyMs = nowMs;
                {
                    std::lock_guard<std::mutex> lk(g_stateMutex);
                    g_cfg.enabled = true;
                    g_cfg.mode = NextFpsMode(g_cfg.mode);
                    ++g_cfgVersion;
                }
                ApplyCurrentPolicy("hotkey_mode");
                flashTag = L"MODE CHANGED";
                flashUntilMs = nowMs + 1500;
                titleNeedsImmediate = true;
            }
            prevModeDown = down;
        } else {
            prevModeDown = false;
        }

        if (isFg && cfg.toggle_key > 0) {
            bool down = (GetAsyncKeyState(cfg.toggle_key) & 0x8000) != 0;
            if (down && !prevToggleDown && canTriggerKey) {
                lastHotkeyMs = nowMs;
                {
                    std::lock_guard<std::mutex> lk(g_stateMutex);
                    g_cfg.enabled = !g_cfg.enabled;
                    ++g_cfgVersion;
                }
                ApplyCurrentPolicy("hotkey_toggle");
                flashTag = L"TOGGLED";
                flashUntilMs = nowMs + 1500;
                titleNeedsImmediate = true;
            }
            prevToggleDown = down;
        } else {
            prevToggleDown = false;
        }

        if (isFg && cfg.reload_key > 0) {
            bool down = (GetAsyncKeyState(cfg.reload_key) & 0x8000) != 0;
            if (down && !prevReloadDown && canTriggerKey) {
                lastHotkeyMs = nowMs;
                PluginConfig reloaded = LoadPluginConfig(g_iniPath, false);
                g_logEnabled.store(reloaded.log, std::memory_order_relaxed);
                if (!reloaded.log) {
                    CloseLogFile();
                }
                {
                    std::lock_guard<std::mutex> lk(g_stateMutex);
                    g_cfg = reloaded;
                    ++g_cfgVersion;
                }
                LogMsg("Reloaded pcr_fps.ini (mode=%s, enabled=%d, menu_fps=%d[resolved=%d], battle_fps=%d, threshold=%d, battle_delay_ms=%d, disable_vsync=%d, bg_fps=%d, title=%d)",
                       FpsModeToString(reloaded.mode),
                       reloaded.enabled ? 1 : 0,
                       reloaded.menu_fps,
                       reloaded.resolved_menu_fps,
                       reloaded.battle_fps,
                       reloaded.battle_threshold,
                       reloaded.battle_delay_ms,
                       reloaded.disable_vsync ? 1 : 0,
                       reloaded.background_fps,
                       reloaded.show_fps_in_title ? 1 : 0);
                ApplyCurrentPolicy("hotkey_reload");
                flashTag = L"RELOADED";
                flashUntilMs = nowMs + 1500;
                titleNeedsImmediate = true;
            }
            prevReloadDown = down;
        } else {
            prevReloadDown = false;
        }

        // 4. Measure real Unity rendered FPS via QPC every ~500ms and update window titlebar
        bool fpsTickDue = false;
        if (g_origGetRenderedFrameCnt && g_mainThreadSeen.load(std::memory_order_acquire) && qpcFreq.QuadPart > 0) {
            LARGE_INTEGER nowQpc = {};
            QueryPerformanceCounter(&nowQpc);
            if (!hasFrameSample) {
                int initialFrames = 0;
                if (SafeReadRenderedFrameCount(initialFrames)) {
                    lastFrameCount = initialFrames;
                    lastFpsSampleQpc = nowQpc;
                    hasFrameSample = true;
                }
            } else {
                double elapsedSec = static_cast<double>(nowQpc.QuadPart - lastFpsSampleQpc.QuadPart) /
                                    static_cast<double>(qpcFreq.QuadPart);
                if (elapsedSec >= 0.5) {
                    int curFrames = 0;
                    if (SafeReadRenderedFrameCount(curFrames)) {
                        if (curFrames >= lastFrameCount) {
                            measuredFps = static_cast<double>(curFrames - lastFrameCount) / elapsedSec;
                            hasMeasuredFps = true;
                        }
                        lastFrameCount = curFrames;
                    }
                    lastFpsSampleQpc = nowQpc;
                    fpsTickDue = true;
                }
            }
        } else if (nowMs - lastTitleTickMs >= 500) {
            lastTitleTickMs = nowMs;
            fpsTickDue = true;
        }

        if (!flashTag.empty() && nowMs >= flashUntilMs) {
            flashTag.clear();
            titleNeedsImmediate = true;
        }

        if (titleNeedsImmediate || fpsTickDue) {
            UpdateWindowTitle(measuredFps, hasMeasuredFps, flashTag.empty() ? nullptr : flashTag.c_str());
        }
    }
}

DWORD WINAPI WorkerThreadProc(LPVOID) {
    try {
        RunWorkerLoop();
    } catch (const std::exception& e) {
        LogMsg("ERROR: Unhandled exception in worker thread: %s", e.what());
    } catch (...) {
        LogMsg("ERROR: Unhandled unknown exception in worker thread");
    }
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpvReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        if (IsTargetGameProcess()) {
            g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            HMODULE pinned = nullptr;
            GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(&DllMain),
                &pinned);
            g_workerThread = CreateThread(nullptr, 0, WorkerThreadProc, nullptr, 0, nullptr);
        }
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        g_stopRequested.store(true, std::memory_order_release);
        if (g_stopEvent) {
            SetEvent(g_stopEvent);
        }
        if (lpvReserved == nullptr) {
            CloseLogFile();
            if (g_stopEvent) {
                CloseHandle(g_stopEvent);
                g_stopEvent = nullptr;
            }
            if (g_workerThread) {
                CloseHandle(g_workerThread);
                g_workerThread = nullptr;
            }
        }
    }
    return TRUE;
}
