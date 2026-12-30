#include <windows.h>
#include <cstdlib>

extern "C" {
    FARPROC orig_ApplyCompatResolutionQuirking = nullptr;
    FARPROC orig_CompatString = nullptr;
    FARPROC orig_CompatValue = nullptr;
    FARPROC orig_CreateDXGIFactory = nullptr;
    FARPROC orig_CreateDXGIFactory1 = nullptr;
    FARPROC orig_CreateDXGIFactory2 = nullptr;
    FARPROC orig_DXGID3D10CreateDevice = nullptr;
    FARPROC orig_DXGID3D10CreateLayeredDevice = nullptr;
    FARPROC orig_DXGID3D10GetLayeredDeviceSize = nullptr;
    FARPROC orig_DXGID3D10RegisterLayers = nullptr;
    FARPROC orig_DXGIDeclareAdapterRemovalSupport = nullptr;
    FARPROC orig_DXGIDisableVBlankVirtualization = nullptr;
    FARPROC orig_DXGIDumpJournal = nullptr;
    FARPROC orig_DXGIGetDebugInterface1 = nullptr;
    FARPROC orig_DXGIReportAdapterConfiguration = nullptr;
    FARPROC orig_PIXBeginCapture = nullptr;
    FARPROC orig_PIXEndCapture = nullptr;
    FARPROC orig_PIXGetCaptureState = nullptr;
    FARPROC orig_SetAppCompatStringPointer = nullptr;
    FARPROC orig_UpdateHMDEmulationStatus = nullptr;

    static INIT_ONCE g_dxgiInitOnce = INIT_ONCE_STATIC_INIT;
    static HMODULE g_realDxgiDll = nullptr;

    static BOOL CALLBACK InitRealDxgiCallback(PINIT_ONCE, PVOID, PVOID*) {
        wchar_t dllPath[1024] = {};
        UINT len = GetSystemDirectoryW(dllPath, static_cast<UINT>(_countof(dllPath)));
        static const wchar_t kSuffix[] = L"\\dxgi.dll";
        if (len == 0 || len + _countof(kSuffix) > _countof(dllPath)) {
            return FALSE;
        }
        for (size_t i = 0; i < _countof(kSuffix); ++i) {
            dllPath[len + i] = kSuffix[i];
        }
        g_realDxgiDll = LoadLibraryW(dllPath);
        if (!g_realDxgiDll) {
            return FALSE;
        }

        orig_ApplyCompatResolutionQuirking = GetProcAddress(g_realDxgiDll, "ApplyCompatResolutionQuirking");
        orig_CompatString = GetProcAddress(g_realDxgiDll, "CompatString");
        orig_CompatValue = GetProcAddress(g_realDxgiDll, "CompatValue");
        orig_CreateDXGIFactory = GetProcAddress(g_realDxgiDll, "CreateDXGIFactory");
        orig_CreateDXGIFactory1 = GetProcAddress(g_realDxgiDll, "CreateDXGIFactory1");
        orig_CreateDXGIFactory2 = GetProcAddress(g_realDxgiDll, "CreateDXGIFactory2");
        orig_DXGID3D10CreateDevice = GetProcAddress(g_realDxgiDll, "DXGID3D10CreateDevice");
        orig_DXGID3D10CreateLayeredDevice = GetProcAddress(g_realDxgiDll, "DXGID3D10CreateLayeredDevice");
        orig_DXGID3D10GetLayeredDeviceSize = GetProcAddress(g_realDxgiDll, "DXGID3D10GetLayeredDeviceSize");
        orig_DXGID3D10RegisterLayers = GetProcAddress(g_realDxgiDll, "DXGID3D10RegisterLayers");
        orig_DXGIDeclareAdapterRemovalSupport = GetProcAddress(g_realDxgiDll, "DXGIDeclareAdapterRemovalSupport");
        orig_DXGIDisableVBlankVirtualization = GetProcAddress(g_realDxgiDll, "DXGIDisableVBlankVirtualization");
        orig_DXGIDumpJournal = GetProcAddress(g_realDxgiDll, "DXGIDumpJournal");
        orig_DXGIGetDebugInterface1 = GetProcAddress(g_realDxgiDll, "DXGIGetDebugInterface1");
        orig_DXGIReportAdapterConfiguration = GetProcAddress(g_realDxgiDll, "DXGIReportAdapterConfiguration");
        orig_PIXBeginCapture = GetProcAddress(g_realDxgiDll, "PIXBeginCapture");
        orig_PIXEndCapture = GetProcAddress(g_realDxgiDll, "PIXEndCapture");
        orig_PIXGetCaptureState = GetProcAddress(g_realDxgiDll, "PIXGetCaptureState");
        orig_SetAppCompatStringPointer = GetProcAddress(g_realDxgiDll, "SetAppCompatStringPointer");
        orig_UpdateHMDEmulationStatus = GetProcAddress(g_realDxgiDll, "UpdateHMDEmulationStatus");
        return TRUE;
    }

    void EnsureRealDxgiLoaded() {
        InitOnceExecuteOnce(&g_dxgiInitOnce, InitRealDxgiCallback, nullptr, nullptr);
    }
}
