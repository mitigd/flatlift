// reg() calls for d3d9.dll — host DXVK (win32/dxvk)
{
    reg("d3d9.dll", "Direct3DCreate9", (void*)DxvkBridge::GuestDirect3DCreate9, 1);
    reg("d3d9.dll", "Direct3DCreate9Ex", (void*)DxvkBridge::GuestDirect3DCreate9Ex, 2);
    reg("d3d9.dll", "D3DPERF_BeginEvent", (void*)DxvkBridge::GuestD3DPERF_BeginEvent, 2);
    reg("d3d9.dll", "D3DPERF_EndEvent", (void*)DxvkBridge::GuestD3DPERF_EndEvent, 0);
    reg("d3d9.dll", "D3DPERF_SetMarker", (void*)DxvkBridge::GuestD3DPERF_SetMarker, 2);
    reg("d3d9.dll", "D3DPERF_SetRegion", (void*)DxvkBridge::GuestD3DPERF_SetRegion, 2);
    reg("d3d9.dll", "D3DPERF_QueryRepeatFrame", (void*)DxvkBridge::GuestD3DPERF_QueryRepeatFrame, 0);
    reg("d3d9.dll", "D3DPERF_SetOptions", (void*)DxvkBridge::GuestD3DPERF_SetOptions, 1);
    reg("d3d9.dll", "D3DPERF_GetStatus", (void*)DxvkBridge::GuestD3DPERF_GetStatus, 0);
}
