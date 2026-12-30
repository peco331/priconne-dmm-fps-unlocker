OPTION CASEMAP:NONE

EXTERN EnsureRealDxgiLoaded:PROC

EXTERN orig_ApplyCompatResolutionQuirking:QWORD
EXTERN orig_CompatString:QWORD
EXTERN orig_CompatValue:QWORD
EXTERN orig_CreateDXGIFactory:QWORD
EXTERN orig_CreateDXGIFactory1:QWORD
EXTERN orig_CreateDXGIFactory2:QWORD
EXTERN orig_DXGID3D10CreateDevice:QWORD
EXTERN orig_DXGID3D10CreateLayeredDevice:QWORD
EXTERN orig_DXGID3D10GetLayeredDeviceSize:QWORD
EXTERN orig_DXGID3D10RegisterLayers:QWORD
EXTERN orig_DXGIDeclareAdapterRemovalSupport:QWORD
EXTERN orig_DXGIDisableVBlankVirtualization:QWORD
EXTERN orig_DXGIDumpJournal:QWORD
EXTERN orig_DXGIGetDebugInterface1:QWORD
EXTERN orig_DXGIReportAdapterConfiguration:QWORD
EXTERN orig_PIXBeginCapture:QWORD
EXTERN orig_PIXEndCapture:QWORD
EXTERN orig_PIXGetCaptureState:QWORD
EXTERN orig_SetAppCompatStringPointer:QWORD
EXTERN orig_UpdateHMDEmulationStatus:QWORD

DEFINE_PROXY MACRO name, failret
    LOCAL ret_fail

cold_&name PROC FRAME
    push rcx
    .pushreg rcx
    push rdx
    .pushreg rdx
    push r8
    .pushreg r8
    push r9
    .pushreg r9
    sub rsp, 104
    .allocstack 104
    movdqu xmmword ptr [rsp+32], xmm0
    .savexmm128 xmm0, 32
    movdqu xmmword ptr [rsp+48], xmm1
    .savexmm128 xmm1, 48
    movdqu xmmword ptr [rsp+64], xmm2
    .savexmm128 xmm2, 64
    movdqu xmmword ptr [rsp+80], xmm3
    .savexmm128 xmm3, 80
    .endprolog
    call EnsureRealDxgiLoaded
    movdqu xmm0, xmmword ptr [rsp+32]
    movdqu xmm1, xmmword ptr [rsp+48]
    movdqu xmm2, xmmword ptr [rsp+64]
    movdqu xmm3, xmmword ptr [rsp+80]
    add rsp, 104
    pop r9
    pop r8
    pop rdx
    pop rcx
    mov rax, qword ptr [orig_&name]
    test rax, rax
    jz short ret_fail
    jmp rax
ret_fail:
    mov eax, failret
    ret
cold_&name ENDP

proxy_&name PROC
    mov rax, qword ptr [orig_&name]
    test rax, rax
    jz cold_&name
    jmp rax
proxy_&name ENDP
ENDM

.code

DEFINE_PROXY ApplyCompatResolutionQuirking, 80004005h
DEFINE_PROXY CompatString, 0
DEFINE_PROXY CompatValue, 0
DEFINE_PROXY CreateDXGIFactory, 80004005h
DEFINE_PROXY CreateDXGIFactory1, 80004005h
DEFINE_PROXY CreateDXGIFactory2, 80004005h
DEFINE_PROXY DXGID3D10CreateDevice, 80004005h
DEFINE_PROXY DXGID3D10CreateLayeredDevice, 80004005h
DEFINE_PROXY DXGID3D10GetLayeredDeviceSize, 80004005h
DEFINE_PROXY DXGID3D10RegisterLayers, 80004005h
DEFINE_PROXY DXGIDeclareAdapterRemovalSupport, 80004005h
DEFINE_PROXY DXGIDisableVBlankVirtualization, 80004005h
DEFINE_PROXY DXGIDumpJournal, 0
DEFINE_PROXY DXGIGetDebugInterface1, 80004005h
DEFINE_PROXY DXGIReportAdapterConfiguration, 80004005h
DEFINE_PROXY PIXBeginCapture, 0
DEFINE_PROXY PIXEndCapture, 0
DEFINE_PROXY PIXGetCaptureState, 0
DEFINE_PROXY SetAppCompatStringPointer, 0
DEFINE_PROXY UpdateHMDEmulationStatus, 80004005h

END
