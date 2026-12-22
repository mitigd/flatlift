#include "VulkanPresenter.h"
#include "../menu/MenuFrame.h"
#include "../menu/VulkanMenu.h"

#include "VulkanQueue.h"
#include "../win32/ddraw/diagnostics/log.h"
#include "../win32/ddraw/diagnostics/PerfCounters.h"
#include "../win32/ddraw/diagnostics/IpcPerf.h"

#include <SDL3/SDL_vulkan.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "shaders/fsr1_easu_comp.h"
#include "shaders/fsr1_rcas_comp.h"
#include "shaders/fxaa_comp.h"
#define FFX_CPU 1
#include "fsr1/ffx_core.h"
#include "fsr1/fsr1/ffx_fsr1.h"

// Callback for frame timing — set by main.cpp.
void (*g_nativeFramePresentedCallback)() = nullptr;
VulkanPresenter g_vulkanPresenter;
#include <vector>

// === SPIR-V for shaders/ddraw_convert.comp (compute shader) =============
// Built with: glslc --target-env=vulkan1.0 (no -O)
static const uint32_t s_ddrawConvertShader[] = {
    0x07230203, 0x00010000, 0x000D000B, 0x00000104, 0x00000000, 0x00020011, 0x00000001, 0x0006000B,
    0x00000001, 0x4C534C47, 0x6474732E, 0x3035342E, 0x00000000, 0x0003000E, 0x00000000, 0x00000001,
    0x0006000F, 0x00000005, 0x00000004, 0x6E69616D, 0x00000000, 0x00000080, 0x00060010, 0x00000004,
    0x00000011, 0x00000010, 0x00000010, 0x00000001, 0x00030003, 0x00000002, 0x000001C2, 0x000A0004,
    0x475F4C47, 0x4C474F4F, 0x70635F45, 0x74735F70, 0x5F656C79, 0x656E696C, 0x7269645F, 0x69746365,
    0x00006576, 0x00080004, 0x475F4C47, 0x4C474F4F, 0x6E695F45, 0x64756C63, 0x69645F65, 0x74636572,
    0x00657669, 0x00040005, 0x00000004, 0x6E69616D, 0x00000000, 0x00060005, 0x0000000A, 0x72747865,
    0x42746361, 0x28657479, 0x003B3175, 0x00040005, 0x00000009, 0x7366666F, 0x00000000, 0x00070005,
    0x0000000D, 0x72747865, 0x53746361, 0x74726F68, 0x3B317528, 0x00000000, 0x00040005, 0x0000000C,
    0x7366666F, 0x00000000, 0x00070005, 0x00000012, 0x61707865, 0x614D646E, 0x64656B73, 0x3B317528,
    0x003B3175, 0x00040005, 0x00000010, 0x65786970, 0x0000006C, 0x00040005, 0x00000011, 0x6B73616D,
    0x00000000, 0x00030005, 0x00000014, 0x00000077, 0x00050005, 0x00000016, 0x50776152, 0x6C657869,
    0x00000073, 0x00050006, 0x00000016, 0x00000000, 0x61746164, 0x00000000, 0x00040005, 0x00000018,
    0x42776172, 0x00006675, 0x00030005, 0x0000002C, 0x00006977, 0x00040005, 0x0000002F, 0x66696873,
    0x00000074, 0x00030005, 0x00000033, 0x00000077, 0x00030005, 0x00000044, 0x00003277, 0x00040005,
    0x0000005A, 0x66696873, 0x00000074, 0x00040005, 0x00000068, 0x5678616D, 0x00006C61, 0x00030005,
    0x00000071, 0x006C6176, 0x00030005, 0x0000007D, 0x00000078, 0x00080005, 0x00000080, 0x475F6C67,
    0x61626F6C, 0x766E496C, 0x7461636F, 0x496E6F69, 0x00000044, 0x00030005, 0x00000084, 0x00000079,
    0x00050005, 0x00000088, 0x68737550, 0x736E6F43, 0x00007374, 0x00050006, 0x00000088, 0x00000000,
    0x74646977, 0x00000068, 0x00050006, 0x00000088, 0x00000001, 0x67696568, 0x00007468, 0x00050006,
    0x00000088, 0x00000002, 0x63746970, 0x00000068, 0x00040006, 0x00000088, 0x00000003, 0x00707062,
    0x00050006, 0x00000088, 0x00000004, 0x73614D72, 0x0000006B, 0x00050006, 0x00000088, 0x00000005,
    0x73614D67, 0x0000006B, 0x00050006, 0x00000088, 0x00000006, 0x73614D62, 0x0000006B, 0x00060006,
    0x00000088, 0x00000007, 0x50736168, 0x74656C61, 0x00006574, 0x00030005, 0x0000008A, 0x00006370,
    0x00030005, 0x0000009A, 0x00000061, 0x00030005, 0x000000A1, 0x00786469, 0x00040005, 0x000000A8,
    0x61726170, 0x0000006D, 0x00030005, 0x000000B0, 0x00006570, 0x00040005, 0x000000B2, 0x656C6150,
    0x00657474, 0x00050006, 0x000000B2, 0x00000000, 0x61746164, 0x00000000, 0x00040005, 0x000000B4,
    0x426C6170, 0x00006675, 0x00030005, 0x000000B8, 0x00000072, 0x00030005, 0x000000BB, 0x00000067,
    0x00030005, 0x000000BF, 0x00000062, 0x00040005, 0x000000C9, 0x65786970, 0x0000006C, 0x00040005,
    0x000000D2, 0x61726170, 0x0000006D, 0x00040005, 0x000000D5, 0x61726170, 0x0000006D, 0x00040005,
    0x000000D7, 0x61726170, 0x0000006D, 0x00040005, 0x000000DC, 0x61726170, 0x0000006D, 0x00040005,
    0x000000DE, 0x61726170, 0x0000006D, 0x00040005, 0x000000E3, 0x61726170, 0x0000006D, 0x00040005,
    0x000000E5, 0x61726170, 0x0000006D, 0x00040005, 0x000000EC, 0x4974756F, 0x0000676D, 0x00040047,
    0x00000015, 0x00000006, 0x00000004, 0x00030047, 0x00000016, 0x00000003, 0x00040048, 0x00000016,
    0x00000000, 0x00000018, 0x00050048, 0x00000016, 0x00000000, 0x00000023, 0x00000000, 0x00030047,
    0x00000018, 0x00000018, 0x00040047, 0x00000018, 0x00000021, 0x00000000, 0x00040047, 0x00000018,
    0x00000022, 0x00000000, 0x00040047, 0x00000080, 0x0000000B, 0x0000001C, 0x00030047, 0x00000088,
    0x00000002, 0x00050048, 0x00000088, 0x00000000, 0x00000023, 0x00000000, 0x00050048, 0x00000088,
    0x00000001, 0x00000023, 0x00000004, 0x00050048, 0x00000088, 0x00000002, 0x00000023, 0x00000008,
    0x00050048, 0x00000088, 0x00000003, 0x00000023, 0x0000000C, 0x00050048, 0x00000088, 0x00000004,
    0x00000023, 0x00000010, 0x00050048, 0x00000088, 0x00000005, 0x00000023, 0x00000014, 0x00050048,
    0x00000088, 0x00000006, 0x00000023, 0x00000018, 0x00050048, 0x00000088, 0x00000007, 0x00000023,
    0x0000001C, 0x00040047, 0x000000B1, 0x00000006, 0x00000004, 0x00030047, 0x000000B2, 0x00000003,
    0x00040048, 0x000000B2, 0x00000000, 0x00000018, 0x00050048, 0x000000B2, 0x00000000, 0x00000023,
    0x00000000, 0x00030047, 0x000000B4, 0x00000018, 0x00040047, 0x000000B4, 0x00000021, 0x00000001,
    0x00040047, 0x000000B4, 0x00000022, 0x00000000, 0x00030047, 0x000000EC, 0x00000019, 0x00040047,
    0x000000EC, 0x00000021, 0x00000002, 0x00040047, 0x000000EC, 0x00000022, 0x00000000, 0x00040047,
    0x00000103, 0x0000000B, 0x00000019, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002,
    0x00040015, 0x00000006, 0x00000020, 0x00000000, 0x00040020, 0x00000007, 0x00000007, 0x00000006,
    0x00040021, 0x00000008, 0x00000006, 0x00000007, 0x00050021, 0x0000000F, 0x00000006, 0x00000007,
    0x00000007, 0x0003001D, 0x00000015, 0x00000006, 0x0003001E, 0x00000016, 0x00000015, 0x00040020,
    0x00000017, 0x00000002, 0x00000016, 0x0004003B, 0x00000017, 0x00000018, 0x00000002, 0x00040015,
    0x00000019, 0x00000020, 0x00000001, 0x0004002B, 0x00000019, 0x0000001A, 0x00000000, 0x0004002B,
    0x00000019, 0x0000001C, 0x00000002, 0x00040020, 0x0000001E, 0x00000002, 0x00000006, 0x0004002B,
    0x00000006, 0x00000023, 0x00000003, 0x0004002B, 0x00000019, 0x00000025, 0x00000003, 0x0004002B,
    0x00000006, 0x00000028, 0x000000FF, 0x0004002B, 0x00000006, 0x00000038, 0x00000010, 0x00020014,
    0x00000039, 0x0004002B, 0x00000006, 0x00000040, 0x0000FFFF, 0x0004002B, 0x00000006, 0x00000046,
    0x00000001, 0x0004002B, 0x00000019, 0x0000004B, 0x00000018, 0x0004002B, 0x00000019, 0x0000004F,
    0x00000008, 0x0004002B, 0x00000006, 0x00000055, 0x00000000, 0x0004002B, 0x00000019, 0x00000066,
    0x00000001, 0x00040017, 0x0000007E, 0x00000006, 0x00000003, 0x00040020, 0x0000007F, 0x00000001,
    0x0000007E, 0x0004003B, 0x0000007F, 0x00000080, 0x00000001, 0x00040020, 0x00000081, 0x00000001,
    0x00000006, 0x000A001E, 0x00000088, 0x00000006, 0x00000006, 0x00000006, 0x00000006, 0x00000006,
    0x00000006, 0x00000006, 0x00000006, 0x00040020, 0x00000089, 0x00000009, 0x00000088, 0x0004003B,
    0x00000089, 0x0000008A, 0x00000009, 0x00040020, 0x0000008B, 0x00000009, 0x00000006, 0x0004002B,
    0x00000006, 0x0000009D, 0x00000008, 0x0004002B, 0x00000019, 0x000000AA, 0x00000007, 0x0003001D,
    0x000000B1, 0x00000006, 0x0003001E, 0x000000B2, 0x000000B1, 0x00040020, 0x000000B3, 0x00000002,
    0x000000B2, 0x0004003B, 0x000000B3, 0x000000B4, 0x00000002, 0x0004002B, 0x00000019, 0x000000C1,
    0x00000010, 0x0004002B, 0x00000006, 0x000000CF, 0x00000002, 0x0004002B, 0x00000019, 0x000000D4,
    0x00000004, 0x0004002B, 0x00000019, 0x000000DB, 0x00000005, 0x0004002B, 0x00000019, 0x000000E2,
    0x00000006, 0x00030016, 0x000000E9, 0x00000020, 0x00090019, 0x000000EA, 0x000000E9, 0x00000001,
    0x00000000, 0x00000000, 0x00000000, 0x00000002, 0x00000004, 0x00040020, 0x000000EB, 0x00000000,
    0x000000EA, 0x0004003B, 0x000000EB, 0x000000EC, 0x00000000, 0x00040017, 0x000000F2, 0x00000019,
    0x00000002, 0x0004002B, 0x000000E9, 0x000000F6, 0x437F0000, 0x00040017, 0x00000101, 0x000000E9,
    0x00000004, 0x0006002C, 0x0000007E, 0x00000103, 0x00000038, 0x00000038, 0x00000046, 0x00050036,
    0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200F8, 0x00000005, 0x0004003B, 0x00000007,
    0x0000007D, 0x00000007, 0x0004003B, 0x00000007, 0x00000084, 0x00000007, 0x0004003B, 0x00000007,
    0x0000009A, 0x00000007, 0x0004003B, 0x00000007, 0x000000A1, 0x00000007, 0x0004003B, 0x00000007,
    0x000000A8, 0x00000007, 0x0004003B, 0x00000007, 0x000000B0, 0x00000007, 0x0004003B, 0x00000007,
    0x000000B8, 0x00000007, 0x0004003B, 0x00000007, 0x000000BB, 0x00000007, 0x0004003B, 0x00000007,
    0x000000BF, 0x00000007, 0x0004003B, 0x00000007, 0x000000C9, 0x00000007, 0x0004003B, 0x00000007,
    0x000000D2, 0x00000007, 0x0004003B, 0x00000007, 0x000000D5, 0x00000007, 0x0004003B, 0x00000007,
    0x000000D7, 0x00000007, 0x0004003B, 0x00000007, 0x000000DC, 0x00000007, 0x0004003B, 0x00000007,
    0x000000DE, 0x00000007, 0x0004003B, 0x00000007, 0x000000E3, 0x00000007, 0x0004003B, 0x00000007,
    0x000000E5, 0x00000007, 0x00050041, 0x00000081, 0x00000082, 0x00000080, 0x00000055, 0x0004003D,
    0x00000006, 0x00000083, 0x00000082, 0x0003003E, 0x0000007D, 0x00000083, 0x00050041, 0x00000081,
    0x00000085, 0x00000080, 0x00000046, 0x0004003D, 0x00000006, 0x00000086, 0x00000085, 0x0003003E,
    0x00000084, 0x00000086, 0x0004003D, 0x00000006, 0x00000087, 0x0000007D, 0x00050041, 0x0000008B,
    0x0000008C, 0x0000008A, 0x0000001A, 0x0004003D, 0x00000006, 0x0000008D, 0x0000008C, 0x000500AE,
    0x00000039, 0x0000008E, 0x00000087, 0x0000008D, 0x000400A8, 0x00000039, 0x0000008F, 0x0000008E,
    0x000300F7, 0x00000091, 0x00000000, 0x000400FA, 0x0000008F, 0x00000090, 0x00000091, 0x000200F8,
    0x00000090, 0x0004003D, 0x00000006, 0x00000092, 0x00000084, 0x00050041, 0x0000008B, 0x00000093,
    0x0000008A, 0x00000066, 0x0004003D, 0x00000006, 0x00000094, 0x00000093, 0x000500AE, 0x00000039,
    0x00000095, 0x00000092, 0x00000094, 0x000200F9, 0x00000091, 0x000200F8, 0x00000091, 0x000700F5,
    0x00000039, 0x00000096, 0x0000008E, 0x00000005, 0x00000095, 0x00000090, 0x000300F7, 0x00000098,
    0x00000000, 0x000400FA, 0x00000096, 0x00000097, 0x00000098, 0x000200F8, 0x00000097, 0x000100FD,
    0x000200F8, 0x00000098, 0x0003003E, 0x0000009A, 0x00000028, 0x00050041, 0x0000008B, 0x0000009B,
    0x0000008A, 0x00000025, 0x0004003D, 0x00000006, 0x0000009C, 0x0000009B, 0x000500AA, 0x00000039,
    0x0000009E, 0x0000009C, 0x0000009D, 0x000300F7, 0x000000A0, 0x00000000, 0x000400FA, 0x0000009E,
    0x0000009F, 0x000000C8, 0x000200F8, 0x0000009F, 0x0004003D, 0x00000006, 0x000000A2, 0x00000084,
    0x00050041, 0x0000008B, 0x000000A3, 0x0000008A, 0x0000001C, 0x0004003D, 0x00000006, 0x000000A4,
    0x000000A3, 0x00050084, 0x00000006, 0x000000A5, 0x000000A2, 0x000000A4, 0x0004003D, 0x00000006,
    0x000000A6, 0x0000007D, 0x00050080, 0x00000006, 0x000000A7, 0x000000A5, 0x000000A6, 0x0003003E,
    0x000000A8, 0x000000A7, 0x00050039, 0x00000006, 0x000000A9, 0x0000000A, 0x000000A8, 0x0003003E,
    0x000000A1, 0x000000A9, 0x00050041, 0x0000008B, 0x000000AB, 0x0000008A, 0x000000AA, 0x0004003D,
    0x00000006, 0x000000AC, 0x000000AB, 0x000500AB, 0x00000039, 0x000000AD, 0x000000AC, 0x00000055,
    0x000300F7, 0x000000AF, 0x00000000, 0x000400FA, 0x000000AD, 0x000000AE, 0x000000C7, 0x000200F8,
    0x000000AE, 0x0004003D, 0x00000006, 0x000000B5, 0x000000A1, 0x00060041, 0x0000001E, 0x000000B6,
    0x000000B4, 0x0000001A, 0x000000B5, 0x0004003D, 0x00000006, 0x000000B7, 0x000000B6, 0x0003003E,
    0x000000B0, 0x000000B7, 0x0004003D, 0x00000006, 0x000000B9, 0x000000B0, 0x000500C7, 0x00000006,
    0x000000BA, 0x000000B9, 0x00000028, 0x0003003E, 0x000000B8, 0x000000BA, 0x0004003D, 0x00000006,
    0x000000BC, 0x000000B0, 0x000500C2, 0x00000006, 0x000000BD, 0x000000BC, 0x0000004F, 0x000500C7,
    0x00000006, 0x000000BE, 0x000000BD, 0x00000028, 0x0003003E, 0x000000BB, 0x000000BE, 0x0004003D,
    0x00000006, 0x000000C0, 0x000000B0, 0x000500C2, 0x00000006, 0x000000C2, 0x000000C0, 0x000000C1,
    0x000500C7, 0x00000006, 0x000000C3, 0x000000C2, 0x00000028, 0x0003003E, 0x000000BF, 0x000000C3,
    0x0004003D, 0x00000006, 0x000000C4, 0x000000B0, 0x000500C2, 0x00000006, 0x000000C5, 0x000000C4,
    0x0000004B, 0x000500C7, 0x00000006, 0x000000C6, 0x000000C5, 0x00000028, 0x0003003E, 0x0000009A,
    0x000000C6, 0x000200F9, 0x000000AF, 0x000200F8, 0x000000C7, 0x0003003E, 0x000000BF, 0x00000055,
    0x0003003E, 0x000000BB, 0x00000055, 0x0003003E, 0x000000B8, 0x00000055, 0x000200F9, 0x000000AF,
    0x000200F8, 0x000000AF, 0x000200F9, 0x000000A0, 0x000200F8, 0x000000C8, 0x0004003D, 0x00000006,
    0x000000CA, 0x00000084, 0x00050041, 0x0000008B, 0x000000CB, 0x0000008A, 0x0000001C, 0x0004003D,
    0x00000006, 0x000000CC, 0x000000CB, 0x00050084, 0x00000006, 0x000000CD, 0x000000CA, 0x000000CC,
    0x0004003D, 0x00000006, 0x000000CE, 0x0000007D, 0x00050084, 0x00000006, 0x000000D0, 0x000000CE,
    0x000000CF, 0x00050080, 0x00000006, 0x000000D1, 0x000000CD, 0x000000D0, 0x0003003E, 0x000000D2,
    0x000000D1, 0x00050039, 0x00000006, 0x000000D3, 0x0000000D, 0x000000D2, 0x0003003E, 0x000000C9,
    0x000000D3, 0x0004003D, 0x00000006, 0x000000D6, 0x000000C9, 0x0003003E, 0x000000D5, 0x000000D6,
    0x00050041, 0x0000008B, 0x000000D8, 0x0000008A, 0x000000D4, 0x0004003D, 0x00000006, 0x000000D9,
    0x000000D8, 0x0003003E, 0x000000D7, 0x000000D9, 0x00060039, 0x00000006, 0x000000DA, 0x00000012,
    0x000000D5, 0x000000D7, 0x0003003E, 0x000000B8, 0x000000DA, 0x0004003D, 0x00000006, 0x000000DD,
    0x000000C9, 0x0003003E, 0x000000DC, 0x000000DD, 0x00050041, 0x0000008B, 0x000000DF, 0x0000008A,
    0x000000DB, 0x0004003D, 0x00000006, 0x000000E0, 0x000000DF, 0x0003003E, 0x000000DE, 0x000000E0,
    0x00060039, 0x00000006, 0x000000E1, 0x00000012, 0x000000DC, 0x000000DE, 0x0003003E, 0x000000BB,
    0x000000E1, 0x0004003D, 0x00000006, 0x000000E4, 0x000000C9, 0x0003003E, 0x000000E3, 0x000000E4,
    0x00050041, 0x0000008B, 0x000000E6, 0x0000008A, 0x000000E2, 0x0004003D, 0x00000006, 0x000000E7,
    0x000000E6, 0x0003003E, 0x000000E5, 0x000000E7, 0x00060039, 0x00000006, 0x000000E8, 0x00000012,
    0x000000E3, 0x000000E5, 0x0003003E, 0x000000BF, 0x000000E8, 0x000200F9, 0x000000A0, 0x000200F8,
    0x000000A0, 0x0004003D, 0x000000EA, 0x000000ED, 0x000000EC, 0x0004003D, 0x00000006, 0x000000EE,
    0x0000007D, 0x0004007C, 0x00000019, 0x000000EF, 0x000000EE, 0x0004003D, 0x00000006, 0x000000F0,
    0x00000084, 0x0004007C, 0x00000019, 0x000000F1, 0x000000F0, 0x00050050, 0x000000F2, 0x000000F3,
    0x000000EF, 0x000000F1, 0x0004003D, 0x00000006, 0x000000F4, 0x000000B8, 0x00040070, 0x000000E9,
    0x000000F5, 0x000000F4, 0x00050088, 0x000000E9, 0x000000F7, 0x000000F5, 0x000000F6, 0x0004003D,
    0x00000006, 0x000000F8, 0x000000BB, 0x00040070, 0x000000E9, 0x000000F9, 0x000000F8, 0x00050088,
    0x000000E9, 0x000000FA, 0x000000F9, 0x000000F6, 0x0004003D, 0x00000006, 0x000000FB, 0x000000BF,
    0x00040070, 0x000000E9, 0x000000FC, 0x000000FB, 0x00050088, 0x000000E9, 0x000000FD, 0x000000FC,
    0x000000F6, 0x0004003D, 0x00000006, 0x000000FE, 0x0000009A, 0x00040070, 0x000000E9, 0x000000FF,
    0x000000FE, 0x00050088, 0x000000E9, 0x00000100, 0x000000FF, 0x000000F6, 0x00070050, 0x00000101,
    0x00000102, 0x000000F7, 0x000000FA, 0x000000FD, 0x00000100, 0x00040063, 0x000000ED, 0x000000F3,
    0x00000102, 0x000100FD, 0x00010038, 0x00050036, 0x00000006, 0x0000000A, 0x00000000, 0x00000008,
    0x00030037, 0x00000007, 0x00000009, 0x000200F8, 0x0000000B, 0x0004003B, 0x00000007, 0x00000014,
    0x00000007, 0x0004003D, 0x00000006, 0x0000001B, 0x00000009, 0x000500C2, 0x00000006, 0x0000001D,
    0x0000001B, 0x0000001C, 0x00060041, 0x0000001E, 0x0000001F, 0x00000018, 0x0000001A, 0x0000001D,
    0x0004003D, 0x00000006, 0x00000020, 0x0000001F, 0x0003003E, 0x00000014, 0x00000020, 0x0004003D,
    0x00000006, 0x00000021, 0x00000014, 0x0004003D, 0x00000006, 0x00000022, 0x00000009, 0x000500C7,
    0x00000006, 0x00000024, 0x00000022, 0x00000023, 0x000500C4, 0x00000006, 0x00000026, 0x00000024,
    0x00000025, 0x000500C2, 0x00000006, 0x00000027, 0x00000021, 0x00000026, 0x000500C7, 0x00000006,
    0x00000029, 0x00000027, 0x00000028, 0x000200FE, 0x00000029, 0x00010038, 0x00050036, 0x00000006,
    0x0000000D, 0x00000000, 0x00000008, 0x00030037, 0x00000007, 0x0000000C, 0x000200F8, 0x0000000E,
    0x0004003B, 0x00000007, 0x0000002C, 0x00000007, 0x0004003B, 0x00000007, 0x0000002F, 0x00000007,
    0x0004003B, 0x00000007, 0x00000033, 0x00000007, 0x0004003B, 0x00000007, 0x00000044, 0x00000007,
    0x0004003D, 0x00000006, 0x0000002D, 0x0000000C, 0x000500C2, 0x00000006, 0x0000002E, 0x0000002D,
    0x0000001C, 0x0003003E, 0x0000002C, 0x0000002E, 0x0004003D, 0x00000006, 0x00000030, 0x0000000C,
    0x000500C7, 0x00000006, 0x00000031, 0x00000030, 0x00000023, 0x000500C4, 0x00000006, 0x00000032,
    0x00000031, 0x00000025, 0x0003003E, 0x0000002F, 0x00000032, 0x0004003D, 0x00000006, 0x00000034,
    0x0000002C, 0x00060041, 0x0000001E, 0x00000035, 0x00000018, 0x0000001A, 0x00000034, 0x0004003D,
    0x00000006, 0x00000036, 0x00000035, 0x0003003E, 0x00000033, 0x00000036, 0x0004003D, 0x00000006,
    0x00000037, 0x0000002F, 0x000500B2, 0x00000039, 0x0000003A, 0x00000037, 0x00000038, 0x000300F7,
    0x0000003C, 0x00000000, 0x000400FA, 0x0000003A, 0x0000003B, 0x00000043, 0x000200F8, 0x0000003B,
    0x0004003D, 0x00000006, 0x0000003D, 0x00000033, 0x0004003D, 0x00000006, 0x0000003E, 0x0000002F,
    0x000500C2, 0x00000006, 0x0000003F, 0x0000003D, 0x0000003E, 0x000500C7, 0x00000006, 0x00000041,
    0x0000003F, 0x00000040, 0x000200FE, 0x00000041, 0x000200F8, 0x00000043, 0x0004003D, 0x00000006,
    0x00000045, 0x0000002C, 0x00050080, 0x00000006, 0x00000047, 0x00000045, 0x00000046, 0x00060041,
    0x0000001E, 0x00000048, 0x00000018, 0x0000001A, 0x00000047, 0x0004003D, 0x00000006, 0x00000049,
    0x00000048, 0x0003003E, 0x00000044, 0x00000049, 0x0004003D, 0x00000006, 0x0000004A, 0x00000033,
    0x000500C2, 0x00000006, 0x0000004C, 0x0000004A, 0x0000004B, 0x0004003D, 0x00000006, 0x0000004D,
    0x00000044, 0x000500C7, 0x00000006, 0x0000004E, 0x0000004D, 0x00000028, 0x000500C4, 0x00000006,
    0x00000050, 0x0000004E, 0x0000004F, 0x000500C5, 0x00000006, 0x00000051, 0x0000004C, 0x00000050,
    0x000200FE, 0x00000051, 0x000200F8, 0x0000003C, 0x000100FF, 0x00010038, 0x00050036, 0x00000006,
    0x00000012, 0x00000000, 0x0000000F, 0x00030037, 0x00000007, 0x00000010, 0x00030037, 0x00000007,
    0x00000011, 0x000200F8, 0x00000013, 0x0004003B, 0x00000007, 0x0000005A, 0x00000007, 0x0004003B,
    0x00000007, 0x00000068, 0x00000007, 0x0004003B, 0x00000007, 0x00000071, 0x00000007, 0x0004003D,
    0x00000006, 0x00000054, 0x00000011, 0x000500AA, 0x00000039, 0x00000056, 0x00000054, 0x00000055,
    0x000300F7, 0x00000058, 0x00000000, 0x000400FA, 0x00000056, 0x00000057, 0x00000058, 0x000200F8,
    0x00000057, 0x000200FE, 0x00000055, 0x000200F8, 0x00000058, 0x0003003E, 0x0000005A, 0x00000055,
    0x000200F9, 0x0000005B, 0x000200F8, 0x0000005B, 0x000400F6, 0x0000005D, 0x0000005E, 0x00000000,
    0x000200F9, 0x0000005F, 0x000200F8, 0x0000005F, 0x0004003D, 0x00000006, 0x00000060, 0x00000011,
    0x0004003D, 0x00000006, 0x00000061, 0x0000005A, 0x000500C2, 0x00000006, 0x00000062, 0x00000060,
    0x00000061, 0x000500C7, 0x00000006, 0x00000063, 0x00000062, 0x00000046, 0x000500AA, 0x00000039,
    0x00000064, 0x00000063, 0x00000055, 0x000400FA, 0x00000064, 0x0000005C, 0x0000005D, 0x000200F8,
    0x0000005C, 0x0004003D, 0x00000006, 0x00000065, 0x0000005A, 0x00050080, 0x00000006, 0x00000067,
    0x00000065, 0x00000066, 0x0003003E, 0x0000005A, 0x00000067, 0x000200F9, 0x0000005E, 0x000200F8,
    0x0000005E, 0x000200F9, 0x0000005B, 0x000200F8, 0x0000005D, 0x0004003D, 0x00000006, 0x00000069,
    0x00000011, 0x0004003D, 0x00000006, 0x0000006A, 0x0000005A, 0x000500C2, 0x00000006, 0x0000006B,
    0x00000069, 0x0000006A, 0x0003003E, 0x00000068, 0x0000006B, 0x0004003D, 0x00000006, 0x0000006C,
    0x00000068, 0x000500AA, 0x00000039, 0x0000006D, 0x0000006C, 0x00000055, 0x000300F7, 0x0000006F,
    0x00000000, 0x000400FA, 0x0000006D, 0x0000006E, 0x0000006F, 0x000200F8, 0x0000006E, 0x000200FE,
    0x00000055, 0x000200F8, 0x0000006F, 0x0004003D, 0x00000006, 0x00000072, 0x00000010, 0x0004003D,
    0x00000006, 0x00000073, 0x00000011, 0x000500C7, 0x00000006, 0x00000074, 0x00000072, 0x00000073,
    0x0004003D, 0x00000006, 0x00000075, 0x0000005A, 0x000500C2, 0x00000006, 0x00000076, 0x00000074,
    0x00000075, 0x0003003E, 0x00000071, 0x00000076, 0x0004003D, 0x00000006, 0x00000077, 0x00000071,
    0x00050084, 0x00000006, 0x00000078, 0x00000077, 0x00000028, 0x0004003D, 0x00000006, 0x00000079,
    0x00000068, 0x00050086, 0x00000006, 0x0000007A, 0x00000078, 0x00000079, 0x000200FE, 0x0000007A,
    0x00010038
};
static const size_t s_ddrawConvertShaderSize = sizeof(s_ddrawConvertShader);

// Enlarges the blit's destination about the swapchain centre by the overlay
// zoom, then clips it to the swapchain and trims the source to match.
static void ApplyZoomToBlit(VkImageBlit& blit, VkExtent2D extent, float zoom) {
    if (zoom <= 1.0f) return;
    const float cx = extent.width * 0.5f, cy = extent.height * 0.5f;
    float dx0 = cx - (cx - blit.dstOffsets[0].x) * zoom;
    float dy0 = cy - (cy - blit.dstOffsets[0].y) * zoom;
    float dx1 = cx + (blit.dstOffsets[1].x - cx) * zoom;
    float dy1 = cy + (blit.dstOffsets[1].y - cy) * zoom;
    const float fullW = dx1 - dx0, fullH = dy1 - dy0;
    if (fullW <= 0.0f || fullH <= 0.0f) return;
    const float srcW = (float)blit.srcOffsets[1].x, srcH = (float)blit.srcOffsets[1].y;
    const float cx0 = std::max(dx0, 0.0f), cy0 = std::max(dy0, 0.0f);
    const float cx1 = std::min(dx1, (float)extent.width), cy1 = std::min(dy1, (float)extent.height);
    if (cx1 <= cx0 || cy1 <= cy0) return;
    blit.srcOffsets[0].x = (int32_t)((cx0 - dx0) / fullW * srcW);
    blit.srcOffsets[0].y = (int32_t)((cy0 - dy0) / fullH * srcH);
    blit.srcOffsets[1].x = std::min((int32_t)srcW, (int32_t)((cx1 - dx0) / fullW * srcW + 0.5f));
    blit.srcOffsets[1].y = std::min((int32_t)srcH, (int32_t)((cy1 - dy0) / fullH * srcH + 0.5f));
    blit.dstOffsets[0].x = (int32_t)cx0; blit.dstOffsets[0].y = (int32_t)cy0;
    blit.dstOffsets[1].x = (int32_t)cx1; blit.dstOffsets[1].y = (int32_t)cy1;
}

// ==================================================================


bool VulkanPresenter::ContentMapping::WindowToCanvas(int ww, int wh, int cw, int ch,
                                                     float x, float y, float& cx, float& cy) const {
    if (!valid || ww <= 0 || wh <= 0 || cw <= 0 || ch <= 0 || frameW <= 0 || frameH <= 0) return false;
    cx = (srcX + (x * outputW / ww - dstX) * srcW / dstW) * cw / frameW;
    cy = (srcY + (y * outputH / wh - dstY) * srcH / dstH) * ch / frameH;
    return true;
}
bool VulkanPresenter::ContentMapping::CanvasToWindow(int ww, int wh, int cw, int ch,
                                                     float x, float y, float& wx, float& wy) const {
    if (!valid || ww <= 0 || wh <= 0 || cw <= 0 || ch <= 0 || frameW <= 0 || frameH <= 0) return false;
    wx = (dstX + (x * frameW / cw - srcX) * dstW / srcW) * ww / outputW;
    wy = (dstY + (y * frameH / ch - srcY) * dstH / srcH) * wh / outputH;
    return true;
}

void VulkanPresenter::NoteContentMapping(const VkImageBlit& blit, uint32_t width, uint32_t height) {
    std::lock_guard<std::mutex> lock(m_contentMapMutex);
    m_contentMap.srcX = (float)blit.srcOffsets[0].x;
    m_contentMap.srcY = (float)blit.srcOffsets[0].y;
    m_contentMap.srcW = (float)(blit.srcOffsets[1].x - blit.srcOffsets[0].x);
    m_contentMap.srcH = (float)(blit.srcOffsets[1].y - blit.srcOffsets[0].y);
    m_contentMap.dstX = (float)blit.dstOffsets[0].x;
    m_contentMap.dstY = (float)blit.dstOffsets[0].y;
    m_contentMap.dstW = (float)(blit.dstOffsets[1].x - blit.dstOffsets[0].x);
    m_contentMap.dstH = (float)(blit.dstOffsets[1].y - blit.dstOffsets[0].y);
    m_contentMap.frameW = (float)width; m_contentMap.frameH = (float)height;
    m_contentMap.outputW = (float)m_swapchainExtent.width; m_contentMap.outputH = (float)m_swapchainExtent.height;
    m_contentMap.valid = m_contentMap.srcW > 0 && m_contentMap.srcH > 0 &&
                         m_contentMap.dstW > 0 && m_contentMap.dstH > 0;
}

bool VulkanPresenter::GetContentMapping(ContentMapping& out) {
    std::lock_guard<std::mutex> lock(m_contentMapMutex);
    out = m_contentMap;
    return out.valid;
}


VulkanPresenter::VulkanPresenter()
    : m_window(nullptr), m_instance(VK_NULL_HANDLE), m_physicalDevice(VK_NULL_HANDLE),
      m_device(VK_NULL_HANDLE), m_queue(VK_NULL_HANDLE), m_queueFamilyIndex(0),
      m_surface(VK_NULL_HANDLE), m_swapchain(VK_NULL_HANDLE), m_swapchainFormat(VK_FORMAT_UNDEFINED),
      m_swapchainExtent{0, 0}, m_swapchainImageCount(0), m_commandPool(VK_NULL_HANDLE),
      m_commandBuffers{VK_NULL_HANDLE, VK_NULL_HANDLE},
      m_imageAvailable(VK_NULL_HANDLE), m_renderFinished(VK_NULL_HANDLE),
      m_inFlightFences{VK_NULL_HANDLE, VK_NULL_HANDLE},
      m_stagingBuffer(VK_NULL_HANDLE), m_stagingMemory(VK_NULL_HANDLE),
      m_stagingSize(0), m_uploadImage(VK_NULL_HANDLE), m_uploadMemory(VK_NULL_HANDLE),
      m_uploadWidth(0), m_uploadHeight(0),
      m_computeInitialized(false), m_computePipeline(VK_NULL_HANDLE),
      m_computeLayout(VK_NULL_HANDLE), m_computeDescSetLayout(VK_NULL_HANDLE),
      m_computeDescPool(VK_NULL_HANDLE), m_computeDescSet(VK_NULL_HANDLE),
      m_paletteBuffer(VK_NULL_HANDLE), m_paletteMemory(VK_NULL_HANDLE),
      m_computeOutputImage(VK_NULL_HANDLE), m_computeOutputMemory(VK_NULL_HANDLE),
      m_computeOutputView(VK_NULL_HANDLE), m_computeOutputW(0), m_computeOutputH(0),
      m_initialized(false) {
    std::memset(m_swapchainImages, 0, sizeof(m_swapchainImages));
    std::memset(m_swapchainImageViews, 0, sizeof(m_swapchainImageViews));
}

uint32_t VulkanPresenter::FindMemoryType(uint32_t bits, VkMemoryPropertyFlags flags) const {
    for (uint32_t i = 0; i < m_memProps.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (m_memProps.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX; // allocation fails cleanly when the device lacks the requested memory
}

VulkanPresenter::~VulkanPresenter() {
    Shutdown();
}

bool VulkanPresenter::Initialize(SDL_Window* window, uint32_t width, uint32_t height, const VulkanPresentDevice& device) {
    if (m_initialized) {
        return RecreateIfNeeded(width, height);
    }
    if (!window) {
        return false;
    }

    m_window = window;
    m_instance = device.instance;
    m_physicalDevice = device.physical;
    m_device = device.device;
    m_queue = device.queue;
    m_queueFamilyIndex = device.queueFamily;

    if (!m_instance || !m_device || !m_physicalDevice || !m_queue) {
        LOG_ERROR << "[VulkanPresent] Missing Vulkan core objects" << std::endl;
        return false;
    }

    if (!SDL_Vulkan_CreateSurface(window, m_instance, nullptr, &m_surface) || !m_surface) {
        LOG_ERROR << "[VulkanPresent] SDL_Vulkan_CreateSurface failed: " << SDL_GetError() << std::endl;
        return false;
    }

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_queueFamilyIndex;
    if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create command pool" << std::endl;
        Shutdown();
        return false;
    }

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = m_commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 2;
    VkCommandBuffer cmdBufs[2];
    if (vkAllocateCommandBuffers(m_device, &allocInfo, cmdBufs) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to allocate command buffers" << std::endl;
        Shutdown();
        return false;
    }
    m_commandBuffers[0] = cmdBufs[0];
    m_commandBuffers[1] = cmdBufs[1];

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (vkCreateSemaphore(m_device, &semInfo, nullptr, &m_imageAvailable) != VK_SUCCESS ||
        vkCreateSemaphore(m_device, &semInfo, nullptr, &m_renderFinished) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create semaphores" << std::endl;
        Shutdown();
        return false;
    }

    for (int i = 0; i < 2; i++) {
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(m_device, &fenceInfo, nullptr, &m_inFlightFences[i]) != VK_SUCCESS) {
            LOG_ERROR << "[VulkanPresent] Failed to create fence " << i << std::endl;
            Shutdown();
            return false;
        }
    }

    if (!CreateSwapchain(width, height)) {
        Shutdown();
        return false;
    }

    // Init compute pipeline (non-fatal if fails — PresentRawSurface will fall back)
    InitCompute();

    // Create overlay composite render pass (one color attachment, LOAD_OP_LOAD)
    {
        VkAttachmentDescription ad{};
        ad.format = m_swapchainFormat;
        ad.samples = VK_SAMPLE_COUNT_1_BIT;
        ad.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ad.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ad.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        ad.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        ad.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ad.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        VkAttachmentReference ar{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sp{};
        sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sp.colorAttachmentCount = 1;
        sp.pColorAttachments = &ar;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 1;
        rpci.pAttachments = &ad;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &sp;
        // No dependencies needed — caller handles layout transitions.

        if (vkCreateRenderPass(m_device, &rpci, nullptr, &m_overlayRenderPass) != VK_SUCCESS) {
            LOG_ERROR << "[VulkanPresent] Failed to create overlay render pass" << std::endl;
            Shutdown();
            return false;
        }
    }

    m_initialized = true;
    LOG_INFO << "[VulkanPresent] Initialized (" << width << "x" << height << ")" << std::endl;
    return true;
}

void VulkanPresenter::SetMenuOption(MenuOption option, int value) {
    std::lock_guard<std::mutex> lock(m_presentMutex);
    switch (option) {
    case MenuOption::Scale: m_scaleMode = value == 1 ? ScaleMode::Integer : value == 2 ? ScaleMode::Stretch : ScaleMode::Aspect; break;
    case MenuOption::Filter: m_sharpBilinear = value == 2; m_filterMode = value == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; break;
    case MenuOption::Zoom: m_zoom = std::clamp(value / 100.0f, 1.0f, 4.0f); break;
    case MenuOption::Buffering: SetBufferMode(value); break;
    case MenuOption::Fsr: m_fsr1Enabled = value != 0; break;
    case MenuOption::Fxaa: m_fxaaEnabled = value != 0; break;
    case MenuOption::FrameRate: m_menuFrameRate = value; m_menuLastFrame = 0; break;
    }
}

void VulkanPresenter::WaitMenuFrame() {
    if (m_menuFrameRate <= 0) return;
    const uint64_t interval = SDL_GetPerformanceFrequency() / m_menuFrameRate;
    uint64_t now = SDL_GetPerformanceCounter();
    if (m_menuLastFrame && now < m_menuLastFrame + interval) {
        uint64_t us = (m_menuLastFrame + interval - now) * 1000000 / SDL_GetPerformanceFrequency();
        if (us > 1000) SDL_Delay((Uint32)(us / 1000));
        while (SDL_GetPerformanceCounter() < m_menuLastFrame + interval) std::this_thread::yield();
    }
    m_menuLastFrame = SDL_GetPerformanceCounter();
}

void VulkanPresenter::Shutdown() {
    if (!m_device && !m_instance && !m_surface) {
        return;
    }

    if (m_device) {
        { std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex()); vkDeviceWaitIdle(m_device); }
    }

    ShutdownCompute();
    m_colorGrade.Shutdown();
    fl_menu_vk_destroy(m_nativeMenu);
    m_nativeMenu = nullptr;

    if (m_overlayRenderPass) {
        vkDestroyRenderPass(m_device, m_overlayRenderPass, nullptr);
        m_overlayRenderPass = VK_NULL_HANDLE;
    }

    if (m_stagingBuffer) {
        vkDestroyBuffer(m_device, m_stagingBuffer, nullptr);
        m_stagingBuffer = VK_NULL_HANDLE;
    }
    if (m_stagingMemory) {
        vkFreeMemory(m_device, m_stagingMemory, nullptr);
        m_stagingMemory = VK_NULL_HANDLE;
    }
    m_stagingSize = 0;
    DestroyUploadImage();
    DestroySharpImage();
    ShutdownFsr1();
    
    if (m_sdlDesktopImage) {
        vkDestroyImage(m_device, m_sdlDesktopImage, nullptr);
        m_sdlDesktopImage = VK_NULL_HANDLE;
    }
    if (m_sdlDesktopMemory) {
        vkFreeMemory(m_device, m_sdlDesktopMemory, nullptr);
        m_sdlDesktopMemory = VK_NULL_HANDLE;
    }
    m_sdlDesktopPixels.clear();
    m_sdlDesktopW = m_sdlDesktopH = m_sdlDesktopPitch = 0;
    m_sdlDesktopDirty = false;
    m_sdlDesktopImgW = m_sdlDesktopImgH = 0;
    m_sdlDesktopLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;

    DestroySwapchain();

    for (int i = 0; i < 2; i++) {
        if (m_inFlightFences[i]) {
            vkDestroyFence(m_device, m_inFlightFences[i], nullptr);
            m_inFlightFences[i] = VK_NULL_HANDLE;
        }
    }
    if (m_renderFinished) {
        vkDestroySemaphore(m_device, m_renderFinished, nullptr);
        m_renderFinished = VK_NULL_HANDLE;
    }
    if (m_imageAvailable) {
        vkDestroySemaphore(m_device, m_imageAvailable, nullptr);
        m_imageAvailable = VK_NULL_HANDLE;
    }

    if (m_commandPool) {
        vkDestroyCommandPool(m_device, m_commandPool, nullptr);
        m_commandPool = VK_NULL_HANDLE;
    }

    if (m_surface && m_instance) {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }

    m_window = nullptr;
    m_instance = VK_NULL_HANDLE;
    m_physicalDevice = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
    m_queue = VK_NULL_HANDLE;
    m_queueFamilyIndex = 0;
    m_initialized = false;
}

bool VulkanPresenter::CreateSwapchain(uint32_t width, uint32_t height) {
    if (!m_device || !m_physicalDevice || !m_surface) {
        return false;
    }

    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, m_surface, &caps) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to query surface capabilities" << std::endl;
        return false;
    }

    uint32_t fmtCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &fmtCount, nullptr);
    if (fmtCount == 0) {
        LOG_ERROR << "[VulkanPresent] No surface formats" << std::endl;
        return false;
    }
    std::vector<VkSurfaceFormatKHR> formats(fmtCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &fmtCount, formats.data());

    // Game pixels are already display-referred, so the swapchain must be UNORM: an SRGB
    // format gamma-encodes them again (Intel lists SRGB first, NVIDIA UNORM first).
    VkSurfaceFormatKHR chosen = formats[0];
    bool found = false;
    for (const auto& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM) { chosen = f; found = true; break; }
    }
    for (const auto& f : formats) {
        if (found) break;
        if (f.format == VK_FORMAT_B8G8R8A8_SRGB) { chosen = f; break; }
    }

    uint32_t pmCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &pmCount, nullptr);
    std::vector<VkPresentModeKHR> presentModes(pmCount);
    if (pmCount > 0) {
        vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &pmCount, presentModes.data());
    }
    auto hasPresentMode = [&](VkPresentModeKHR target) {
        for (auto pm : presentModes) {
            if (pm == target) return true;
        }
        return false;
    };

    const int bufferMode = (m_bufferMode >= 0 && m_bufferMode <= 3) ? m_bufferMode : 1;
    m_swapchainBufferMode = bufferMode;
    m_swapchainVsync = (bufferMode != 3);

    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    uint32_t desiredImageCount = 3;
    switch (bufferMode) {
    case 0: // Double Buffering (VSync)
        presentMode = VK_PRESENT_MODE_FIFO_KHR;
        desiredImageCount = 2;
        break;
    case 1: // Triple Buffering (VSync)
        presentMode = VK_PRESENT_MODE_FIFO_KHR;
        desiredImageCount = 3;
        break;
    case 2: // Fast VSync (Mailbox)
        presentMode = hasPresentMode(VK_PRESENT_MODE_MAILBOX_KHR)
            ? VK_PRESENT_MODE_MAILBOX_KHR
            : VK_PRESENT_MODE_FIFO_KHR;
        desiredImageCount = 3;
        break;
    case 3: // Immediate (No VSync)
        if (hasPresentMode(VK_PRESENT_MODE_IMMEDIATE_KHR)) {
            presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        } else if (hasPresentMode(VK_PRESENT_MODE_FIFO_RELAXED_KHR)) {
            presentMode = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
        } else {
            presentMode = VK_PRESENT_MODE_FIFO_KHR;
        }
        desiredImageCount = 2;
        break;
    }
    m_activePresentMode = presentMode;

    VkExtent2D extent{};
    if (caps.currentExtent.width != 0xFFFFFFFFu) {
        extent = caps.currentExtent;
    } else {
        extent.width = std::max(caps.minImageExtent.width, std::min(caps.maxImageExtent.width, width));
        extent.height = std::max(caps.minImageExtent.height, std::min(caps.maxImageExtent.height, height));
    }

    uint32_t imageCount = std::max(caps.minImageCount, desiredImageCount);
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) {
        imageCount = caps.maxImageCount;
    }
    imageCount = std::min(imageCount, 4u);

    VkSwapchainCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = m_surface;
    sci.minImageCount = imageCount;
    sci.imageFormat = chosen.format;
    sci.imageColorSpace = chosen.colorSpace;
    sci.imageExtent = extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    // The overlay draws into the images; the color grade also copies them out.
    const VkImageUsageFlags gradeUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    m_swapchainCanGrade = (caps.supportedUsageFlags & gradeUsage) == gradeUsage;
    sci.imageUsage |= caps.supportedUsageFlags & gradeUsage;
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &m_memProps);
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = presentMode;
    sci.clipped = VK_TRUE;
    sci.oldSwapchain = VK_NULL_HANDLE;

    if (vkCreateSwapchainKHR(m_device, &sci, nullptr, &m_swapchain) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create swapchain" << std::endl;
        return false;
    }

    m_swapchainFormat = chosen.format;
    m_swapchainExtent = extent;
    m_swapchainImageCount = 0;
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &m_swapchainImageCount, nullptr);
    if (m_swapchainImageCount > 4) {
        m_swapchainImageCount = 4;
    }
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &m_swapchainImageCount, m_swapchainImages);

    // Create image views for overlay compositing
    for (uint32_t i = 0; i < m_swapchainImageCount; i++) {
        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = m_swapchainImages[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = m_swapchainFormat;
        ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivci.subresourceRange.levelCount = 1;
        ivci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(m_device, &ivci, nullptr, &m_swapchainImageViews[i]) != VK_SUCCESS) {
            LOG_ERROR << "[VulkanPresent] Failed to create swapchain image view " << i << std::endl;
            return false;
        }
    }

    return true;
}

void VulkanPresenter::DestroySwapchain() {
    if (m_device) {
        // Callers wait for the device to go idle first.
        m_colorGrade.ForgetAllViews();
        fl_menu_vk_forget_views(m_nativeMenu);
        for (uint32_t i = 0; i < m_swapchainImageCount; i++) {
            if (m_swapchainImageViews[i]) {
                vkDestroyImageView(m_device, m_swapchainImageViews[i], nullptr);
                m_swapchainImageViews[i] = VK_NULL_HANDLE;
            }
        }
    }
    if (m_swapchain && m_device) {
        vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }
    m_swapchainImageCount = 0;
    std::memset(m_swapchainImages, 0, sizeof(m_swapchainImages));
    std::memset(m_swapchainImageViews, 0, sizeof(m_swapchainImageViews));
}

bool VulkanPresenter::EnsureStaging(size_t sizeBytes) {
    if (m_stagingBuffer && sizeBytes <= m_stagingSize) {
        return true;
    }

    // Both frames in flight read the shared staging buffer; destroying it
    // under a pending submit is undefined (and can lose the device). The
    // GDI fast path changes frame sizes every time it falls back and returns.
    if (m_stagingBuffer || m_stagingMemory)
        vkWaitForFences(m_device, 2, m_inFlightFences, VK_TRUE, UINT64_MAX);
    if (m_stagingBuffer) {
        vkDestroyBuffer(m_device, m_stagingBuffer, nullptr);
        m_stagingBuffer = VK_NULL_HANDLE;
    }
    if (m_stagingMemory) {
        vkFreeMemory(m_device, m_stagingMemory, nullptr);
        m_stagingMemory = VK_NULL_HANDLE;
    }
    m_stagingSize = 0;

    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = sizeBytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &bci, nullptr, &m_stagingBuffer) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create staging buffer" << std::endl;
        return false;
    }

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(m_device, m_stagingBuffer, &req);

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = FindMemoryType(
        req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(m_device, &mai, nullptr, &m_stagingMemory) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to allocate staging memory" << std::endl;
        return false;
    }
    vkBindBufferMemory(m_device, m_stagingBuffer, m_stagingMemory, 0);
    m_stagingSize = sizeBytes;
    return true;
}

void VulkanPresenter::DestroyUploadImage() {
    if (m_uploadView) {
        vkDestroyImageView(m_device, m_uploadView, nullptr);
        m_uploadView = VK_NULL_HANDLE;
    }
    if (m_uploadImage) {
        vkDestroyImage(m_device, m_uploadImage, nullptr);
        m_uploadImage = VK_NULL_HANDLE;
    }
    if (m_uploadMemory) {
        vkFreeMemory(m_device, m_uploadMemory, nullptr);
        m_uploadMemory = VK_NULL_HANDLE;
    }
    m_uploadWidth = 0;
    m_uploadHeight = 0;
}

void VulkanPresenter::DestroySharpImage() {
    if (m_sharpImage) {
        vkDestroyImage(m_device, m_sharpImage, nullptr);
        m_sharpImage = VK_NULL_HANDLE;
    }
    if (m_sharpMemory) {
        vkFreeMemory(m_device, m_sharpMemory, nullptr);
        m_sharpMemory = VK_NULL_HANDLE;
    }
    m_sharpW = 0;
    m_sharpH = 0;
}

bool VulkanPresenter::EnsureSharpImage(uint32_t width, uint32_t height) {
    if (m_sharpImage && m_sharpW == width && m_sharpH == height) return true;
    // Shared by both frames in flight (see EnsureStaging).
    if (m_sharpImage || m_sharpMemory)
        vkWaitForFences(m_device, 1, &m_inFlightFences[1 - m_curFrame], VK_TRUE, UINT64_MAX);
    DestroySharpImage();

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = m_swapchainFormat;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(m_device, &ici, nullptr, &m_sharpImage) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create sharp bilinear image" << std::endl;
        m_sharpImage = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(m_device, m_sharpImage, &req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = FindMemoryType(
        req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(m_device, &mai, nullptr, &m_sharpMemory) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to allocate sharp bilinear image memory" << std::endl;
        DestroySharpImage();
        return false;
    }
    vkBindImageMemory(m_device, m_sharpImage, m_sharpMemory, 0);
    m_sharpW = width;
    m_sharpH = height;
    return true;
}

void VulkanPresenter::DestroyFsr1Images() {
    if (m_fsrInterView) { vkDestroyImageView(m_device, m_fsrInterView, nullptr); m_fsrInterView = VK_NULL_HANDLE; }
    if (m_fsrInterImage) { vkDestroyImage(m_device, m_fsrInterImage, nullptr); m_fsrInterImage = VK_NULL_HANDLE; }
    if (m_fsrInterMem) { vkFreeMemory(m_device, m_fsrInterMem, nullptr); m_fsrInterMem = VK_NULL_HANDLE; }
    if (m_fsrOutView) { vkDestroyImageView(m_device, m_fsrOutView, nullptr); m_fsrOutView = VK_NULL_HANDLE; }
    if (m_fsrOutImage) { vkDestroyImage(m_device, m_fsrOutImage, nullptr); m_fsrOutImage = VK_NULL_HANDLE; }
    if (m_fsrOutMem) { vkFreeMemory(m_device, m_fsrOutMem, nullptr); m_fsrOutMem = VK_NULL_HANDLE; }
    m_fsrImgW = m_fsrImgH = 0;
}

// Separate from DestroyFsr1Images: the FXAA pass runs ahead of the FSR passes in the
// same command buffer, so resizing the FSR images must not free the FXAA image.
void VulkanPresenter::DestroyFxaaImage() {
    if (m_fxaaView) { vkDestroyImageView(m_device, m_fxaaView, nullptr); m_fxaaView = VK_NULL_HANDLE; }
    if (m_fxaaImage) { vkDestroyImage(m_device, m_fxaaImage, nullptr); m_fxaaImage = VK_NULL_HANDLE; }
    if (m_fxaaMem) { vkFreeMemory(m_device, m_fxaaMem, nullptr); m_fxaaMem = VK_NULL_HANDLE; }
    m_fxaaImgW = m_fxaaImgH = 0;
}

void VulkanPresenter::ShutdownFsr1() {
    if (m_device) {
        { std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex()); vkDeviceWaitIdle(m_device); }
    }
    DestroyFsr1Images();
    DestroyFxaaImage();
    for (int i = 0; i < 2; ++i) {
        if (m_fsrEasuUbo[i]) { vkDestroyBuffer(m_device, m_fsrEasuUbo[i], nullptr); m_fsrEasuUbo[i] = VK_NULL_HANDLE; }
        if (m_fsrEasuUboMem[i]) { vkFreeMemory(m_device, m_fsrEasuUboMem[i], nullptr); m_fsrEasuUboMem[i] = VK_NULL_HANDLE; }
        if (m_fsrRcasUbo[i]) { vkDestroyBuffer(m_device, m_fsrRcasUbo[i], nullptr); m_fsrRcasUbo[i] = VK_NULL_HANDLE; }
        if (m_fsrRcasUboMem[i]) { vkFreeMemory(m_device, m_fsrRcasUboMem[i], nullptr); m_fsrRcasUboMem[i] = VK_NULL_HANDLE; }
        m_fsrEasuDescSets[i] = VK_NULL_HANDLE;
        m_fsrRcasDescSets[i] = VK_NULL_HANDLE;
        m_fxaaDescSets[i] = VK_NULL_HANDLE;
    }
    if (m_fsrDescPool) { vkDestroyDescriptorPool(m_device, m_fsrDescPool, nullptr); m_fsrDescPool = VK_NULL_HANDLE; }
    if (m_fxaaPipeline) { vkDestroyPipeline(m_device, m_fxaaPipeline, nullptr); m_fxaaPipeline = VK_NULL_HANDLE; }
    if (m_fxaaPipeLayout) { vkDestroyPipelineLayout(m_device, m_fxaaPipeLayout, nullptr); m_fxaaPipeLayout = VK_NULL_HANDLE; }
    if (m_fxaaDescLayout) { vkDestroyDescriptorSetLayout(m_device, m_fxaaDescLayout, nullptr); m_fxaaDescLayout = VK_NULL_HANDLE; }
    if (m_fsrEasuPipeline) { vkDestroyPipeline(m_device, m_fsrEasuPipeline, nullptr); m_fsrEasuPipeline = VK_NULL_HANDLE; }
    if (m_fsrRcasPipeline) { vkDestroyPipeline(m_device, m_fsrRcasPipeline, nullptr); m_fsrRcasPipeline = VK_NULL_HANDLE; }
    if (m_fsrEasuPipeLayout) { vkDestroyPipelineLayout(m_device, m_fsrEasuPipeLayout, nullptr); m_fsrEasuPipeLayout = VK_NULL_HANDLE; }
    if (m_fsrRcasPipeLayout) { vkDestroyPipelineLayout(m_device, m_fsrRcasPipeLayout, nullptr); m_fsrRcasPipeLayout = VK_NULL_HANDLE; }
    if (m_fsrEasuDescLayout) { vkDestroyDescriptorSetLayout(m_device, m_fsrEasuDescLayout, nullptr); m_fsrEasuDescLayout = VK_NULL_HANDLE; }
    if (m_fsrRcasDescLayout) { vkDestroyDescriptorSetLayout(m_device, m_fsrRcasDescLayout, nullptr); m_fsrRcasDescLayout = VK_NULL_HANDLE; }
    if (m_fsrSampler) { vkDestroySampler(m_device, m_fsrSampler, nullptr); m_fsrSampler = VK_NULL_HANDLE; }
    m_fsr1Initialized = false;
}

bool VulkanPresenter::InitFsr1() {
    if (m_fsr1Initialized) return true;
    if (!m_device) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 1.0f;
    if (vkCreateSampler(m_device, &sci, nullptr, &m_fsrSampler) != VK_SUCCESS) {
        ShutdownFsr1();
        return false;
    }

    // EASU layout: 0=SAMPLED_IMAGE, 1000=SAMPLER, 2000=STORAGE_IMAGE, 3000=UNIFORM_BUFFER
    {
        VkDescriptorSetLayoutBinding b[4]{};
        b[0] = {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[1] = {1000, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[2] = {2000, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[3] = {3000, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 4, b};
        if (vkCreateDescriptorSetLayout(m_device, &dsl, nullptr, &m_fsrEasuDescLayout) != VK_SUCCESS) {
            ShutdownFsr1();
            return false;
        }
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &m_fsrEasuDescLayout, 0, nullptr};
        if (vkCreatePipelineLayout(m_device, &pl, nullptr, &m_fsrEasuPipeLayout) != VK_SUCCESS) {
            ShutdownFsr1();
            return false;
        }
    }

    // RCAS layout: 0=SAMPLED_IMAGE, 2000=STORAGE_IMAGE, 3000=UNIFORM_BUFFER
    {
        VkDescriptorSetLayoutBinding b[3]{};
        b[0] = {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[1] = {2000, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[2] = {3000, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, b};
        if (vkCreateDescriptorSetLayout(m_device, &dsl, nullptr, &m_fsrRcasDescLayout) != VK_SUCCESS) {
            ShutdownFsr1();
            return false;
        }
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &m_fsrRcasDescLayout, 0, nullptr};
        if (vkCreatePipelineLayout(m_device, &pl, nullptr, &m_fsrRcasPipeLayout) != VK_SUCCESS) {
            ShutdownFsr1();
            return false;
        }
    }

    // FXAA layout: 0=COMBINED_IMAGE_SAMPLER, 1=STORAGE_IMAGE, 16-byte push constants
    {
        VkDescriptorSetLayoutBinding b[2]{};
        b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, b};
        if (vkCreateDescriptorSetLayout(m_device, &dsl, nullptr, &m_fxaaDescLayout) != VK_SUCCESS) {
            ShutdownFsr1();
            return false;
        }
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &m_fxaaDescLayout, 1, &pcr};
        if (vkCreatePipelineLayout(m_device, &pl, nullptr, &m_fxaaPipeLayout) != VK_SUCCESS) {
            ShutdownFsr1();
            return false;
        }
    }

    auto makePipe = [&](const uint32_t* code, size_t bytes, VkPipelineLayout layout, VkPipeline* out) -> bool {
        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, bytes, code};
        VkShaderModule mod = VK_NULL_HANDLE;
        if (vkCreateShaderModule(m_device, &smci, nullptr, &mod) != VK_SUCCESS) return false;
        VkComputePipelineCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                      VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
        cpci.layout = layout;
        VkResult r = vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpci, nullptr, out);
        vkDestroyShaderModule(m_device, mod, nullptr);
        return r == VK_SUCCESS;
    };

    if (!makePipe(kFsr1EasuCompSpv, sizeof(kFsr1EasuCompSpv), m_fsrEasuPipeLayout, &m_fsrEasuPipeline) ||
        !makePipe(kFsr1RcasCompSpv, sizeof(kFsr1RcasCompSpv), m_fsrRcasPipeLayout, &m_fsrRcasPipeline) ||
        !makePipe(kFxaaCompSpv, sizeof(kFxaaCompSpv), m_fxaaPipeLayout, &m_fxaaPipeline)) {
        LOG_ERROR << "[VulkanPresent] Failed to create FSR 1 / FXAA compute pipelines" << std::endl;
        ShutdownFsr1();
        return false;
    }

    VkDescriptorPoolSize poolSizes[5] = {
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 6},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2},
    };
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 6, 5, poolSizes};
    if (vkCreateDescriptorPool(m_device, &dpci, nullptr, &m_fsrDescPool) != VK_SUCCESS) {
        ShutdownFsr1();
        return false;
    }

    VkDescriptorSetLayout layouts[6] = {
        m_fsrEasuDescLayout, m_fsrEasuDescLayout,
        m_fsrRcasDescLayout, m_fsrRcasDescLayout,
        m_fxaaDescLayout, m_fxaaDescLayout
    };
    VkDescriptorSet sets[6]{};
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, m_fsrDescPool, 6, layouts};
    if (vkAllocateDescriptorSets(m_device, &dsai, sets) != VK_SUCCESS) {
        ShutdownFsr1();
        return false;
    }
    m_fsrEasuDescSets[0] = sets[0];
    m_fsrEasuDescSets[1] = sets[1];
    m_fsrRcasDescSets[0] = sets[2];
    m_fsrRcasDescSets[1] = sets[3];
    m_fxaaDescSets[0] = sets[4];
    m_fxaaDescSets[1] = sets[5];

    auto makeUbo = [&](VkBuffer* buf, VkDeviceMemory* mem) -> bool {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, 80,
                               VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
        if (vkCreateBuffer(m_device, &bci, nullptr, buf) != VK_SUCCESS) return false;
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(m_device, *buf, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                                 FindMemoryType(req.memoryTypeBits,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        if (vkAllocateMemory(m_device, &mai, nullptr, mem) != VK_SUCCESS) return false;
        vkBindBufferMemory(m_device, *buf, *mem, 0);
        return true;
    };

    for (int i = 0; i < 2; ++i) {
        if (!makeUbo(&m_fsrEasuUbo[i], &m_fsrEasuUboMem[i]) ||
            !makeUbo(&m_fsrRcasUbo[i], &m_fsrRcasUboMem[i])) {
            ShutdownFsr1();
            return false;
        }
    }

    m_fsr1Initialized = true;
    LOG_INFO << "[VulkanPresent] AMD FidelityFX FSR 1 (EASU + RCAS) initialized" << std::endl;
    return true;
}

bool VulkanPresenter::EnsureFsr1Images(uint32_t width, uint32_t height) {
    if (m_fsrInterImage && m_fsrOutImage && m_fsrImgW >= width && m_fsrImgH >= height) {
        return true;
    }
    if (m_fsrInterImage || m_fsrOutImage) {
        vkWaitForFences(m_device, 1, &m_inFlightFences[1 - m_curFrame], VK_TRUE, UINT64_MAX);
    }
    DestroyFsr1Images();

    const uint32_t allocW = std::max(width, m_swapchainExtent.width);
    const uint32_t allocH = std::max(height, m_swapchainExtent.height);

    auto makeImg = [&](VkImageUsageFlags usage, VkImage* img, VkDeviceMemory* mem, VkImageView* view) -> bool {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R32G32B32A32_SFLOAT;
        ici.extent = {allocW, allocH, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = usage;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateImage(m_device, &ici, nullptr, img) != VK_SUCCESS) return false;
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(m_device, *img, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                                 FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        if (vkAllocateMemory(m_device, &mai, nullptr, mem) != VK_SUCCESS) return false;
        vkBindImageMemory(m_device, *img, *mem, 0);
        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = *img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = VK_FORMAT_R32G32B32A32_SFLOAT;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return vkCreateImageView(m_device, &ivci, nullptr, view) == VK_SUCCESS;
    };

    if (!makeImg(VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, &m_fsrInterImage, &m_fsrInterMem, &m_fsrInterView) ||
        !makeImg(VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &m_fsrOutImage, &m_fsrOutMem, &m_fsrOutView)) {
        DestroyFsr1Images();
        return false;
    }
    m_fsrImgW = allocW;
    m_fsrImgH = allocH;
    return true;
}

bool VulkanPresenter::EnsureFxaaImage(uint32_t width, uint32_t height) {
    if (m_fxaaImage && m_fxaaImgW == width && m_fxaaImgH == height) {
        return true;
    }
    if (m_fxaaImage) {
        vkWaitForFences(m_device, 1, &m_inFlightFences[1 - m_curFrame], VK_TRUE, UINT64_MAX);
    }
    DestroyFxaaImage();

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateImage(m_device, &ici, nullptr, &m_fxaaImage) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(m_device, m_fxaaImage, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                             FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (vkAllocateMemory(m_device, &mai, nullptr, &m_fxaaMem) != VK_SUCCESS) {
        vkDestroyImage(m_device, m_fxaaImage, nullptr);
        m_fxaaImage = VK_NULL_HANDLE;
        return false;
    }
    vkBindImageMemory(m_device, m_fxaaImage, m_fxaaMem, 0);
    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = m_fxaaImage;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(m_device, &ivci, nullptr, &m_fxaaView) != VK_SUCCESS) {
        vkDestroyImage(m_device, m_fxaaImage, nullptr);
        vkFreeMemory(m_device, m_fxaaMem, nullptr);
        m_fxaaImage = VK_NULL_HANDLE;
        m_fxaaMem = VK_NULL_HANDLE;
        return false;
    }
    m_fxaaImgW = width;
    m_fxaaImgH = height;
    return true;
}

void VulkanPresenter::BlitScaled(VkCommandBuffer cmd, VkImage src, VkImageView srcView,
                                      uint32_t srcW, uint32_t srcH,
                                      VkImage dst, const VkImageBlit& blit,
                                      uint32_t texW, uint32_t texH) {
    // The shader passes address src in normalized coordinates, so they need its real
    // extent; the blit passes use pixel offsets and only need the content size.
    if (texW < srcW) texW = srcW;
    if (texH < srcH) texH = srcH;
    const int regionW = std::abs(blit.srcOffsets[1].x - blit.srcOffsets[0].x);
    const int regionH = std::abs(blit.srcOffsets[1].y - blit.srcOffsets[0].y);
    const int outW = std::abs(blit.dstOffsets[1].x - blit.dstOffsets[0].x);
    const int outH = std::abs(blit.dstOffsets[1].y - blit.dstOffsets[0].y);
    if (regionW <= 0 || regionH <= 0 || outW <= 0 || outH <= 0) return;

    auto barrier = [&](VkImage img, VkImageLayout oldL, VkImageLayout newL,
                       VkAccessFlags srcA, VkAccessFlags dstA,
                       VkPipelineStageFlags srcS, VkPipelineStageFlags dstS) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = oldL;
        b.newLayout = newL;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.srcAccessMask = srcA;
        b.dstAccessMask = dstA;
        vkCmdPipelineBarrier(cmd, srcS, dstS, 0, 0, nullptr, 0, nullptr, 1, &b);
    };

    // Optional Pass 0: FXAA at native source resolution (works with any scaling filter).
    if (m_fxaaEnabled && srcView != VK_NULL_HANDLE && InitFsr1() && EnsureFxaaImage(srcW, srcH)) {
        VkDescriptorImageInfo fxaaSrc{m_fsrSampler, srcView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo fxaaDst{VK_NULL_HANDLE, m_fxaaView, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet fw[2]{};
        fw[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fxaaDescSets[m_curFrame], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &fxaaSrc, nullptr, nullptr};
        fw[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fxaaDescSets[m_curFrame], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &fxaaDst, nullptr, nullptr};
        vkUpdateDescriptorSets(m_device, 2, fw, 0, nullptr);

        barrier(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        barrier(m_fxaaImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                0, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_fxaaPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_fxaaPipeLayout,
                                0, 1, &m_fxaaDescSets[m_curFrame], 0, nullptr);
        struct {
            uint32_t w, h;
            float rx, ry;
            float subpix, edgeThreshold, edgeThresholdMin, preserveText;
        } fxaaPc{};
        fxaaPc.w = srcW;
        fxaaPc.h = srcH;
        fxaaPc.rx = 1.0f / texW;
        fxaaPc.ry = 1.0f / texH;
        fxaaPc.preserveText = m_fxaaPreserveText ? 1.0f : 0.0f;
        switch (m_fxaaPreset) {
        case 0: // Sharp (Edge Only)
            fxaaPc.subpix = 0.0f;
            fxaaPc.edgeThreshold = 0.25f;
            fxaaPc.edgeThresholdMin = 0.0833f;
            break;
        case 2: // Smooth (Classic FXAA 3.11)
            fxaaPc.subpix = 0.75f;
            fxaaPc.edgeThreshold = 0.166f;
            fxaaPc.edgeThresholdMin = 0.0625f;
            break;
        default: // 1: Balanced
            fxaaPc.subpix = 0.35f;
            fxaaPc.edgeThreshold = 0.166f;
            fxaaPc.edgeThresholdMin = 0.0833f;
            break;
        }
        vkCmdPushConstants(cmd, m_fxaaPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(fxaaPc), &fxaaPc);
        vkCmdDispatch(cmd, (srcW + 15) / 16, (srcH + 15) / 16, 1);

        barrier(m_fxaaImage, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        barrier(src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

        src = m_fxaaImage;
        srcView = m_fxaaView;
        texW = srcW;
        texH = srcH;
    }

    auto direct = [&](VkFilter filter) {
        vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);
    };

    if (m_fsr1Enabled && srcView != VK_NULL_HANDLE) {
        if (outW == regionW && outH == regionH) {
            direct(VK_FILTER_NEAREST);
            return;
        }
        if (outW < regionW && outH < regionH) {
            direct(VK_FILTER_LINEAR);
            return;
        }
        if (InitFsr1() && EnsureFsr1Images((uint32_t)outW, (uint32_t)outH)) {
            struct Fsr1UboData {
                FfxUInt32x4 const0;
                FfxUInt32x4 const1;
                FfxUInt32x4 const2;
                FfxUInt32x4 const3;
                FfxUInt32x4 sample0;
            };
            Fsr1UboData easuData{};
            ffxFsrPopulateEasuConstantsOffset(
                easuData.const0, easuData.const1, easuData.const2, easuData.const3,
                (FfxFloat32)regionW, (FfxFloat32)regionH,
                (FfxFloat32)texW, (FfxFloat32)texH,
                (FfxFloat32)outW, (FfxFloat32)outH,
                (FfxFloat32)blit.srcOffsets[0].x, (FfxFloat32)blit.srcOffsets[0].y);
            void* mapped = nullptr;
            vkMapMemory(m_device, m_fsrEasuUboMem[m_curFrame], 0, sizeof(easuData), 0, &mapped);
            std::memcpy(mapped, &easuData, sizeof(easuData));
            vkUnmapMemory(m_device, m_fsrEasuUboMem[m_curFrame]);

            Fsr1UboData rcasData{};
            FsrRcasCon(rcasData.const0, m_fsr1Sharpness);
            vkMapMemory(m_device, m_fsrRcasUboMem[m_curFrame], 0, sizeof(rcasData), 0, &mapped);
            std::memcpy(mapped, &rcasData, sizeof(rcasData));
            vkUnmapMemory(m_device, m_fsrRcasUboMem[m_curFrame]);

            VkDescriptorImageInfo easuSrc{VK_NULL_HANDLE, srcView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo easuSmp{m_fsrSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
            VkDescriptorImageInfo easuDst{VK_NULL_HANDLE, m_fsrInterView, VK_IMAGE_LAYOUT_GENERAL};
            VkDescriptorBufferInfo easuBuf{m_fsrEasuUbo[m_curFrame], 0, sizeof(Fsr1UboData)};

            VkDescriptorImageInfo rcasSrc{VK_NULL_HANDLE, m_fsrInterView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo rcasDst{VK_NULL_HANDLE, m_fsrOutView, VK_IMAGE_LAYOUT_GENERAL};
            VkDescriptorBufferInfo rcasBuf{m_fsrRcasUbo[m_curFrame], 0, sizeof(Fsr1UboData)};

            VkWriteDescriptorSet writes[7]{};
            writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fsrEasuDescSets[m_curFrame], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &easuSrc, nullptr, nullptr};
            writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fsrEasuDescSets[m_curFrame], 1000, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &easuSmp, nullptr, nullptr};
            writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fsrEasuDescSets[m_curFrame], 2000, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &easuDst, nullptr, nullptr};
            writes[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fsrEasuDescSets[m_curFrame], 3000, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &easuBuf, nullptr};
            writes[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fsrRcasDescSets[m_curFrame], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &rcasSrc, nullptr, nullptr};
            writes[5] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fsrRcasDescSets[m_curFrame], 2000, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &rcasDst, nullptr, nullptr};
            writes[6] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_fsrRcasDescSets[m_curFrame], 3000, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &rcasBuf, nullptr};
            vkUpdateDescriptorSets(m_device, 7, writes, 0, nullptr);

            const uint32_t gx = (uint32_t)((outW + 15) / 16);
            const uint32_t gy = (uint32_t)((outH + 15) / 16);

            // Pass 1: EASU
            barrier(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            barrier(m_fsrInterImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    0, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_fsrEasuPipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_fsrEasuPipeLayout,
                                    0, 1, &m_fsrEasuDescSets[m_curFrame], 0, nullptr);
            vkCmdDispatch(cmd, gx, gy, 1);

            // Pass 2: RCAS
            barrier(m_fsrInterImage, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            barrier(m_fsrOutImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    0, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_fsrRcasPipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_fsrRcasPipeLayout,
                                    0, 1, &m_fsrRcasDescSets[m_curFrame], 0, nullptr);
            vkCmdDispatch(cmd, gx, gy, 1);

            // Transition output to TRANSFER_SRC and restore src to TRANSFER_SRC.
            barrier(m_fsrOutImage, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            barrier(src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

            VkImageBlit fsrBlit = blit;
            fsrBlit.srcOffsets[0] = {0, 0, 0};
            fsrBlit.srcOffsets[1] = {outW, outH, 1};
            vkCmdBlitImage(cmd, m_fsrOutImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &fsrBlit, VK_FILTER_NEAREST);
            return;
        }
    }

    if (!m_sharpBilinear) { direct(m_filterMode); return; }

    // Whole-number prescale per axis: the largest factor not exceeding the
    // final scale of the (possibly zoom-cropped) source region.
    const uint32_t kx = (uint32_t)std::max(1, outW / regionW);
    const uint32_t ky = (uint32_t)std::max(1, outH / regionH);
    // No whole-number step (downscale or <2x): plain bilinear is the same thing.
    // Exact integer fit: nearest is the same thing and skips the extra pass.
    if (kx == 1 && ky == 1) { direct(VK_FILTER_LINEAR); return; }
    if ((int)(regionW * kx) == outW && (int)(regionH * ky) == outH) { direct(VK_FILTER_NEAREST); return; }
    const uint32_t interW = srcW * kx, interH = srcH * ky;
    if (!EnsureSharpImage(interW, interH)) { direct(VK_FILTER_LINEAR); return; }

    VkImageMemoryBarrier toDst{};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    // The previous frame's second pass may still be reading it.
    toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = m_sharpImage;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = 1;
    toDst.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &toDst);

    // Pass 1: nearest, whole frame, by the integer factors.
    VkImageBlit up{};
    up.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    up.srcSubresource.layerCount = 1;
    up.srcOffsets[1] = {(int32_t)srcW, (int32_t)srcH, 1};
    up.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    up.dstSubresource.layerCount = 1;
    up.dstOffsets[1] = {(int32_t)interW, (int32_t)interH, 1};
    vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   m_sharpImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &up, VK_FILTER_NEAREST);

    VkImageMemoryBarrier toSrc = toDst;
    toSrc.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toSrc.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toSrc.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toSrc.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &toSrc);

    // Pass 2: bilinear for the leftover fractional scale.
    VkImageBlit down = blit;
    down.srcOffsets[0].x = blit.srcOffsets[0].x * (int32_t)kx;
    down.srcOffsets[1].x = blit.srcOffsets[1].x * (int32_t)kx;
    down.srcOffsets[0].y = blit.srcOffsets[0].y * (int32_t)ky;
    down.srcOffsets[1].y = blit.srcOffsets[1].y * (int32_t)ky;
    vkCmdBlitImage(cmd, m_sharpImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &down, VK_FILTER_LINEAR);
}

bool VulkanPresenter::EnsureUploadImage(uint32_t width, uint32_t height) {
    if (m_uploadImage && m_uploadWidth == width && m_uploadHeight == height) {
        return true;
    }

    // The upload image is shared by both frames in flight: wait for them
    // before freeing it (see EnsureStaging).
    if (m_uploadImage || m_uploadMemory)
        vkWaitForFences(m_device, 2, m_inFlightFences, VK_TRUE, UINT64_MAX);
    DestroyUploadImage();

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = m_swapchainFormat;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(m_device, &ici, nullptr, &m_uploadImage) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create upload image" << std::endl;
        return false;
    }

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(m_device, m_uploadImage, &req);

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = FindMemoryType(
        req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(m_device, &mai, nullptr, &m_uploadMemory) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to allocate upload image memory" << std::endl;
        DestroyUploadImage();
        return false;
    }

    vkBindImageMemory(m_device, m_uploadImage, m_uploadMemory, 0);
    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = m_uploadImage;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = m_swapchainFormat;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(m_device, &ivci, nullptr, &m_uploadView) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create upload image view" << std::endl;
        DestroyUploadImage();
        return false;
    }
    m_uploadWidth = width;
    m_uploadHeight = height;
    return true;
}

bool VulkanPresenter::RecreateIfNeeded(uint32_t width, uint32_t height, bool force) {
    if (!m_initialized) return false;
    int drawableW = 0;
    int drawableH = 0;
    if (!m_window) return false;
    SDL_GetWindowSizeInPixels(m_window, &drawableW, &drawableH);
    if (drawableW <= 0 || drawableH <= 0) {
        drawableW = (int)width;
        drawableH = (int)height;
    }

    if (!force && m_swapchainExtent.width == (uint32_t)drawableW &&
        m_swapchainExtent.height == (uint32_t)drawableH &&
        m_swapchainVsync == m_presentVsync &&
        m_swapchainBufferMode == m_bufferMode) {
        return true;
    }

    const bool restoreCompute = m_computeInitialized;
    { std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex()); vkDeviceWaitIdle(m_device); }
    ShutdownCompute();
    DestroySwapchain();
    if (!CreateSwapchain((uint32_t)drawableW, (uint32_t)drawableH)) {
        return false;
    }

    if (restoreCompute && !InitCompute()) {
        LOG_ERROR << "[VulkanPresent] Failed to restore compute pipeline after swapchain recreation"
                  << std::endl;
    }
    return true;
}

// ===================== Compute Pipeline =============================

bool VulkanPresenter::InitCompute() {
    if (m_computeInitialized) return true;
    if (!m_device) return false;

    // --- Descriptor set layout ---
    // Binding 0: storage buffer (raw pixels, readonly)
    // Binding 1: storage buffer (palette, readonly)
    // Binding 2: storage image (output RGBA8, writeonly)
    VkDescriptorSetLayoutBinding bindings[3]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo dslci{};
    dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dslci.bindingCount = 3;
    dslci.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(m_device, &dslci, nullptr, &m_computeDescSetLayout) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create compute descriptor set layout" << std::endl;
        return false;
    }

    // --- Pipeline layout (descriptor set + push constants) ---
    // Push constants: 8 uint32 = 32 bytes (matched shader PushConsts)
    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pushRange.offset = 0;
    pushRange.size = 32;

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &m_computeDescSetLayout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pushRange;
    if (vkCreatePipelineLayout(m_device, &plci, nullptr, &m_computeLayout) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create compute pipeline layout" << std::endl;
        ShutdownCompute();
        return false;
    }

    // --- Compute shader module ---
    VkShaderModuleCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = s_ddrawConvertShaderSize;
    smci.pCode = s_ddrawConvertShader;
    VkShaderModule shaderModule;
    if (vkCreateShaderModule(m_device, &smci, nullptr, &shaderModule) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create compute shader module" << std::endl;
        ShutdownCompute();
        return false;
    }

    // --- Compute pipeline ---
    VkComputePipelineCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = shaderModule;
    cpci.stage.pName = "main";
    cpci.layout = m_computeLayout;

    if (vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpci, nullptr, &m_computePipeline) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create compute pipeline" << std::endl;
        vkDestroyShaderModule(m_device, shaderModule, nullptr);
        ShutdownCompute();
        return false;
    }
    vkDestroyShaderModule(m_device, shaderModule, nullptr);

    // --- Descriptor pool ---
    VkDescriptorPoolSize poolSizes[2]{};
    poolSizes[0].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSizes[0].descriptorCount = 2; // raw pixels + palette
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    poolSizes[1].descriptorCount = 1; // output image

    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 1;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = poolSizes;
    if (vkCreateDescriptorPool(m_device, &dpci, nullptr, &m_computeDescPool) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create compute descriptor pool" << std::endl;
        ShutdownCompute();
        return false;
    }

    // --- Descriptor set ---
    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = m_computeDescPool;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &m_computeDescSetLayout;
    if (vkAllocateDescriptorSets(m_device, &dsai, &m_computeDescSet) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to allocate compute descriptor set" << std::endl;
        ShutdownCompute();
        return false;
    }

    // --- Palette buffer (small, host-visible, 256 uint32 = 1024 bytes) ---
    {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = 1024;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bci, nullptr, &m_paletteBuffer) != VK_SUCCESS) {
            LOG_ERROR << "[VulkanPresent] Failed to create palette buffer" << std::endl;
            ShutdownCompute();
            return false;
        }
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(m_device, m_paletteBuffer, &req);
        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = FindMemoryType(
            req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (vkAllocateMemory(m_device, &mai, nullptr, &m_paletteMemory) != VK_SUCCESS) {
            LOG_ERROR << "[VulkanPresent] Failed to allocate palette memory" << std::endl;
            ShutdownCompute();
            return false;
        }
        vkBindBufferMemory(m_device, m_paletteBuffer, m_paletteMemory, 0);
    }

    m_computeInitialized = true;
    LOG_INFO << "[VulkanPresent] Compute pipeline initialized" << std::endl;
    return true;
}

void VulkanPresenter::ShutdownCompute() {
    if (m_device) {
        { std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex()); vkDeviceWaitIdle(m_device); }
    }

    if (m_computeOutputView) {
        vkDestroyImageView(m_device, m_computeOutputView, nullptr);
        m_computeOutputView = VK_NULL_HANDLE;
    }
    if (m_computeOutputImage) {
        vkDestroyImage(m_device, m_computeOutputImage, nullptr);
        m_computeOutputImage = VK_NULL_HANDLE;
    }
    if (m_computeOutputMemory) {
        vkFreeMemory(m_device, m_computeOutputMemory, nullptr);
        m_computeOutputMemory = VK_NULL_HANDLE;
    }
    m_computeOutputW = 0;
    m_computeOutputH = 0;

    if (m_paletteBuffer) {
        vkDestroyBuffer(m_device, m_paletteBuffer, nullptr);
        m_paletteBuffer = VK_NULL_HANDLE;
    }
    if (m_paletteMemory) {
        vkFreeMemory(m_device, m_paletteMemory, nullptr);
        m_paletteMemory = VK_NULL_HANDLE;
    }

    if (m_computeDescPool) {
        vkDestroyDescriptorPool(m_device, m_computeDescPool, nullptr);
        m_computeDescPool = VK_NULL_HANDLE;
    }
    if (m_computeDescSetLayout) {
        vkDestroyDescriptorSetLayout(m_device, m_computeDescSetLayout, nullptr);
        m_computeDescSetLayout = VK_NULL_HANDLE;
    }
    if (m_computeLayout) {
        vkDestroyPipelineLayout(m_device, m_computeLayout, nullptr);
        m_computeLayout = VK_NULL_HANDLE;
    }
    if (m_computePipeline) {
        vkDestroyPipeline(m_device, m_computePipeline, nullptr);
        m_computePipeline = VK_NULL_HANDLE;
    }
    m_computeDescSet = VK_NULL_HANDLE;
    m_computeInitialized = false;
}

bool VulkanPresenter::EnsureComputeOutputImage(uint32_t width, uint32_t height) {
    if (m_computeOutputImage && m_computeOutputW >= width && m_computeOutputH >= height) {
        return true;
    }

    // Destroy old
    if (m_computeOutputView) {
        vkDestroyImageView(m_device, m_computeOutputView, nullptr);
        m_computeOutputView = VK_NULL_HANDLE;
    }
    if (m_computeOutputImage) {
        vkDestroyImage(m_device, m_computeOutputImage, nullptr);
        m_computeOutputImage = VK_NULL_HANDLE;
    }
    if (m_computeOutputMemory) {
        vkFreeMemory(m_device, m_computeOutputMemory, nullptr);
        m_computeOutputMemory = VK_NULL_HANDLE;
    }

    // Allocate at swapchain size so we can reuse across frames
    uint32_t allocW = std::max(width, m_swapchainExtent.width);
    uint32_t allocH = std::max(height, m_swapchainExtent.height);

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {allocW, allocH, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(m_device, &ici, nullptr, &m_computeOutputImage) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create compute output image" << std::endl;
        return false;
    }

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(m_device, m_computeOutputImage, &req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = FindMemoryType(
        req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(m_device, &mai, nullptr, &m_computeOutputMemory) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to allocate compute output memory" << std::endl;
        vkDestroyImage(m_device, m_computeOutputImage, nullptr);
        m_computeOutputImage = VK_NULL_HANDLE;
        return false;
    }
    vkBindImageMemory(m_device, m_computeOutputImage, m_computeOutputMemory, 0);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = m_computeOutputImage;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(m_device, &ivci, nullptr, &m_computeOutputView) != VK_SUCCESS) {
        LOG_ERROR << "[VulkanPresent] Failed to create compute output image view" << std::endl;
        return false;
    }

    m_computeOutputW = allocW;
    m_computeOutputH = allocH;
    return true;
}

// ===================== Present paths ================================

void VulkanPresenter::SetSdlDesktop(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t pitch,
                                         int32_t dstX, int32_t dstY,
                                         uint32_t canvasW, uint32_t canvasH) {
    std::lock_guard<std::mutex> lock(m_presentMutex);
    if (!pixels || width == 0 || height == 0) {
        m_sdlDesktopPixels.clear();
        m_sdlDesktopW = m_sdlDesktopH = m_sdlDesktopPitch = 0;
        m_sdlDesktopDstX = m_sdlDesktopDstY = 0;
        m_sdlDesktopCanvasW = m_sdlDesktopCanvasH = 0;
        m_sdlDesktopDirty = false;
        return;
    }
    size_t size = (size_t)height * pitch;
    m_sdlDesktopPixels.resize(size);
    std::memcpy(m_sdlDesktopPixels.data(), pixels, size);
    m_sdlDesktopW = width;
    m_sdlDesktopH = height;
    m_sdlDesktopPitch = pitch;
    m_sdlDesktopDstX = dstX;
    m_sdlDesktopDstY = dstY;
    m_sdlDesktopCanvasW = canvasW;
    m_sdlDesktopCanvasH = canvasH;
    m_sdlDesktopDirty = true;
}

void VulkanPresenter::CompositeSdlDesktop(uint32_t imageIndex, VkCommandBuffer cmd, const VkImageBlit& gameBlit) {
    if (m_sdlDesktopPixels.empty() || m_sdlDesktopW == 0 || m_sdlDesktopH == 0)
        return;

    // Only recreate image on size mismatch; wait for the other in-flight frame
    // before destroying or overwriting host-visible image memory.
    vkWaitForFences(m_device, 1, &m_inFlightFences[1 - m_curFrame], VK_TRUE, UINT64_MAX);
    if (!m_sdlDesktopImage || m_sdlDesktopImgW != m_sdlDesktopW || m_sdlDesktopImgH != m_sdlDesktopH) {
        if (m_sdlDesktopImage) {
            vkDestroyImage(m_device, m_sdlDesktopImage, nullptr);
            vkFreeMemory(m_device, m_sdlDesktopMemory, nullptr);
            m_sdlDesktopImage = VK_NULL_HANDLE;
            m_sdlDesktopMemory = VK_NULL_HANDLE;
        }
        const uint32_t w = m_sdlDesktopW, h = m_sdlDesktopH;
        VkImageCreateInfo imgInfo{};
        imgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imgInfo.imageType = VK_IMAGE_TYPE_2D;
        imgInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
        imgInfo.extent = {w, h, 1};
        imgInfo.mipLevels = 1;
        imgInfo.arrayLayers = 1;
        imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imgInfo.tiling = VK_IMAGE_TILING_LINEAR;          // host-visible
        imgInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        imgInfo.initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;
        if (vkCreateImage(m_device, &imgInfo, nullptr, &m_sdlDesktopImage) != VK_SUCCESS)
            return;
        VkMemoryRequirements memReq;
        vkGetImageMemoryRequirements(m_device, m_sdlDesktopImage, &memReq);
        VkMemoryAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocInfo.allocationSize = memReq.size;
        VkPhysicalDeviceMemoryProperties memProps;
        vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProps);
        allocInfo.memoryTypeIndex = 0;
        for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
            if ((memReq.memoryTypeBits & (1u << i)) &&
                (memProps.memoryTypes[i].propertyFlags &
                 (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))) {
                allocInfo.memoryTypeIndex = i;
                break;
            }
        }
        if (vkAllocateMemory(m_device, &allocInfo, nullptr, &m_sdlDesktopMemory) != VK_SUCCESS) {
            vkDestroyImage(m_device, m_sdlDesktopImage, nullptr);
            m_sdlDesktopImage = VK_NULL_HANDLE;
            return;
        }
        vkBindImageMemory(m_device, m_sdlDesktopImage, m_sdlDesktopMemory, 0);
        m_sdlDesktopImgW = w;
        m_sdlDesktopImgH = h;
        m_sdlDesktopLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;
    }
    m_sdlDesktopDirty = false;

    if (!m_sdlDesktopImage) return;

    // Write pixels directly to host-visible image memory — no staging buffer
    VkImageSubresource sub{};
    sub.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    sub.mipLevel = 0;
    sub.arrayLayer = 0;
    VkSubresourceLayout layout{};
    vkGetImageSubresourceLayout(m_device, m_sdlDesktopImage, &sub, &layout);
    void* mapped = nullptr;
    if (vkMapMemory(m_device, m_sdlDesktopMemory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS) {
        uint8_t* dst = (uint8_t*)mapped + layout.offset;
        for (uint32_t row = 0; row < m_sdlDesktopH; ++row) {
            std::memcpy(dst + row * layout.rowPitch,
                        m_sdlDesktopPixels.data() + row * m_sdlDesktopPitch,
                        m_sdlDesktopPitch);
        }
        vkUnmapMemory(m_device, m_sdlDesktopMemory);
    }

    // Transition PREINITIALIZED/GENERAL → TRANSFER_SRC for blit
    VkImageMemoryBarrier sdlToSrc{};
    sdlToSrc.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    sdlToSrc.oldLayout = m_sdlDesktopLayout;
    sdlToSrc.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    sdlToSrc.image = m_sdlDesktopImage;
    sdlToSrc.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    sdlToSrc.subresourceRange.levelCount = 1;
    sdlToSrc.subresourceRange.layerCount = 1;
    sdlToSrc.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    sdlToSrc.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_HOST_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &sdlToSrc);

    // Blit at its destination position on swapchain
    VkImageBlit sdlBlit{};
    sdlBlit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    sdlBlit.srcSubresource.layerCount = 1;
    sdlBlit.srcOffsets[1].x = (int32_t)m_sdlDesktopW;
    sdlBlit.srcOffsets[1].y = (int32_t)m_sdlDesktopH;
    sdlBlit.srcOffsets[1].z = 1;
    sdlBlit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    sdlBlit.dstSubresource.layerCount = 1;
    sdlBlit.dstOffsets[0].x = m_sdlDesktopDstX;
    sdlBlit.dstOffsets[0].y = m_sdlDesktopDstY;
    sdlBlit.dstOffsets[1].x = m_sdlDesktopDstX + (int32_t)m_sdlDesktopW;
    sdlBlit.dstOffsets[1].y = m_sdlDesktopDstY + (int32_t)m_sdlDesktopH;
    if (m_sdlDesktopCanvasW && m_sdlDesktopCanvasH) {
        const int64_t gameW = gameBlit.dstOffsets[1].x - gameBlit.dstOffsets[0].x;
        const int64_t gameH = gameBlit.dstOffsets[1].y - gameBlit.dstOffsets[0].y;
        sdlBlit.dstOffsets[0].x = gameBlit.dstOffsets[0].x + gameW * m_sdlDesktopDstX / m_sdlDesktopCanvasW;
        sdlBlit.dstOffsets[0].y = gameBlit.dstOffsets[0].y + gameH * m_sdlDesktopDstY / m_sdlDesktopCanvasH;
        sdlBlit.dstOffsets[1].x = gameBlit.dstOffsets[0].x + gameW * (m_sdlDesktopDstX + (int64_t)m_sdlDesktopW) / m_sdlDesktopCanvasW;
        sdlBlit.dstOffsets[1].y = gameBlit.dstOffsets[0].y + gameH * (m_sdlDesktopDstY + (int64_t)m_sdlDesktopH) / m_sdlDesktopCanvasH;
    }
    sdlBlit.dstOffsets[1].z = 1;
    vkCmdBlitImage(cmd,
        m_sdlDesktopImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        m_swapchainImages[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1, &sdlBlit, m_filterMode);

    // Transition back to GENERAL for next frame's host write
    VkImageMemoryBarrier sdlBack{};
    sdlBack.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    sdlBack.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    sdlBack.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    m_sdlDesktopLayout = VK_IMAGE_LAYOUT_GENERAL;
    sdlBack.image = m_sdlDesktopImage;
    sdlBack.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    sdlBack.subresourceRange.levelCount = 1;
    sdlBack.subresourceRange.layerCount = 1;
    sdlBack.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    sdlBack.dstAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 0, nullptr, 1, &sdlBack);
}

VkImageLayout VulkanPresenter::GradeAndCompositeOverlay(uint32_t imageIndex, VkCommandBuffer cmd) {
    VkImageLayout layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkImage image = m_swapchainImages[imageIndex];
    VkImageView view = m_swapchainImageViews[imageIndex];
    if (m_swapchainCanGrade && view &&
        m_colorGrade.Record(m_device, m_memProps, cmd, image, view, m_swapchainFormat, m_swapchainExtent,
                            &m_contentRect,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT)) {
        layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    if (m_overlayDraw && m_nkMutex && view) {
        CompositeOverlay(image, view, imageIndex, cmd, layout);
        layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    if (view && FlMenu::Snapshot()) {
        if (!m_nativeMenu) m_nativeMenu = fl_menu_vk_create(m_physicalDevice, m_device);
        if (m_nativeMenu) {
            if (layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
                VkImageMemoryBarrier barrier{};
                barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barrier.image = image;
                barrier.oldLayout = layout;
                barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     0, 0, nullptr, 0, nullptr, 1, &barrier);
            }
            fl_menu_vk_record(m_nativeMenu, cmd, view, m_swapchainFormat, m_swapchainExtent, m_curFrame);
            layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
    }
    return layout;
}

void VulkanPresenter::CompositeOverlay(VkImage target, VkImageView targetView, uint32_t imageIndex, VkCommandBuffer cmd,
                                            VkImageLayout fromLayout) {
    if (!m_overlayDraw || !m_nkMutex) return;
    std::lock_guard<std::mutex> nkLock(*m_nkMutex);
    (void)target;

    if (fromLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
        // Already a color attachment (color grade ran and made its writes visible).
        m_overlayDraw(cmd, targetView, m_swapchainExtent);
        return;
    }

    // Transition swapchain from TRANSFER_DST → COLOR_ATTACHMENT_OPTIMAL
    VkImageMemoryBarrier toColor{};
    toColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toColor.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    toColor.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toColor.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toColor.image = m_swapchainImages[imageIndex];
    toColor.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toColor.subresourceRange.baseMipLevel = 0;
    toColor.subresourceRange.levelCount = 1;
    toColor.subresourceRange.baseArrayLayer = 0;
    toColor.subresourceRange.layerCount = 1;
    toColor.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toColor.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        0, 0, nullptr, 0, nullptr, 1, &toColor);

    // Render overlay via nuklear Vulkan backend
    m_overlayDraw(cmd, targetView, m_swapchainExtent);
}

// PresentBGRA: existing path, uploads pre-converted BGRA pixels to upload
// image and blits to swapchain.
// Report each distinct presenter failure once: a silent failure leaves the
// last frame frozen on screen with nothing in the log.
static void LogPresentFailure(const char* stage, VkResult r) {
    static VkResult s_last = VK_SUCCESS;
    static const char* s_lastStage = nullptr;
    if (r == s_last && stage == s_lastStage) return;
    s_last = r;
    s_lastStage = stage;
    LOG_ERROR << "[VulkanPresent] PresentBGRA " << stage << " failed: VkResult=" << (int)r << std::endl;
}

// FL_PRESENT_DUMP=dir: write every presented frame (every FL_PRESENT_DUMP_EVERY-th) as PPM.
static void FlDumpFrame(const uint8_t* px, const uint32_t* pal, uint32_t w, uint32_t h, uint32_t pitch, uint32_t bpp) {
    static const char* dir = std::getenv("FL_PRESENT_DUMP");
    if (!dir || !*dir) return;
    static const char* ev = std::getenv("FL_PRESENT_DUMP_EVERY");
    static const int every = ev ? std::atoi(ev) : 30;
    static int n = 0;
    if ((n++ % (every > 0 ? every : 30)) != 0) return;
    char path[512]; std::snprintf(path, sizeof path, "%s/f%06d.ppm", dir, n - 1);
    FILE* f = std::fopen(path, "wb"); if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) {
        uint8_t r = 0, g = 0, b = 0;
        if (bpp == 32) { const uint8_t* q = px + y*pitch + x*4; b = q[0]; g = q[1]; r = q[2]; }
        else if (bpp == 16) { uint16_t v; std::memcpy(&v, px + y*pitch + x*2, 2); r = ((v>>11)&31)*255/31; g = ((v>>5)&63)*255/63; b = (v&31)*255/31; }
        else if (bpp == 8 && pal) { uint32_t c = pal[px[y*pitch + x]]; r = (c>>16)&255; g = (c>>8)&255; b = c&255; }
        fputc(r, f); fputc(g, f); fputc(b, f);
    }
    std::fclose(f);
}

bool VulkanPresenter::PresentBGRA(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t pitch, bool isUpdate) {
    std::lock_guard<std::mutex> presentLock(m_presentMutex);

    if (!m_initialized || !m_swapchain || !pixels || width == 0 || height == 0) {
        return false;
    }
    FlDumpFrame(pixels, nullptr, width, height, pitch, 32);
    WaitMenuFrame();
    {
        PR::IpcPerf::Scope timing("presenter.recreate");
        if (!RecreateIfNeeded(width, height)) return false;
    }
    {
        PR::IpcPerf::Scope timing("presenter.frame_slot_wait");
        if (m_waitForFrameSlot) m_waitForFrameSlot();
    }
    g_presentPace.Mark(); // FL_PERF

    const size_t frameBytes = (size_t)height * (size_t)pitch;
    if (!EnsureStaging(frameBytes)) {
        return false;
    }
    if (!EnsureUploadImage(width, height)) {
        return false;
    }

    void* mapped = nullptr;
    if (vkMapMemory(m_device, m_stagingMemory, 0, frameBytes, 0, &mapped) != VK_SUCCESS || !mapped) {
        return false;
    }
    std::memcpy(mapped, pixels, frameBytes);
    vkUnmapMemory(m_device, m_stagingMemory);

    VkFence fence = m_inFlightFences[m_curFrame];
    VkCommandBuffer cmd = m_commandBuffers[m_curFrame];
    {
        PR::IpcPerf::Scope timing("presenter.fence_wait");
        vkWaitForFences(m_device, 1, &fence, VK_TRUE, UINT64_MAX);
    }
    uint32_t imageIndex = 0;
    VkResult acq;
    {
        PR::IpcPerf::Scope timing("presenter.acquire_image");
        acq = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, m_imageAvailable, VK_NULL_HANDLE, &imageIndex);
    }
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        // No work was submitted, so the fence must remain signaled.
        return RecreateIfNeeded(width, height, true);
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
        LogPresentFailure("acquire", acq);
        return false;
    }
    vkResetFences(m_device, 1, &fence);

    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(cmd, &beginInfo);

    // --- Transition upload image to TRANSFER_DST ---
    VkImageMemoryBarrier uploadToDst{};
    uploadToDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    uploadToDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    uploadToDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    uploadToDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    uploadToDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    uploadToDst.image = m_uploadImage;
    uploadToDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    uploadToDst.subresourceRange.baseMipLevel = 0;
    uploadToDst.subresourceRange.levelCount = 1;
    uploadToDst.subresourceRange.baseArrayLayer = 0;
    uploadToDst.subresourceRange.layerCount = 1;
    uploadToDst.srcAccessMask = 0;
    uploadToDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    // --- Transition swapchain image to TRANSFER_DST ---
    VkImageMemoryBarrier swapchainToDst{};
    swapchainToDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    swapchainToDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    swapchainToDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    swapchainToDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapchainToDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapchainToDst.image = m_swapchainImages[imageIndex];
    swapchainToDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    swapchainToDst.subresourceRange.baseMipLevel = 0;
    swapchainToDst.subresourceRange.levelCount = 1;
    swapchainToDst.subresourceRange.baseArrayLayer = 0;
    swapchainToDst.subresourceRange.layerCount = 1;
    swapchainToDst.srcAccessMask = 0;
    swapchainToDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    VkImageMemoryBarrier barriersIn[2] = {uploadToDst, swapchainToDst};
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, 2, barriersIn);

    // --- Copy staging buffer to upload image ---
    VkBufferImageCopy copy{};
    copy.bufferOffset = 0;
    copy.bufferRowLength = pitch / 4;
    copy.bufferImageHeight = height;
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.mipLevel = 0;
    copy.imageSubresource.baseArrayLayer = 0;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(
        cmd, m_stagingBuffer, m_uploadImage,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    // --- Transition upload image to TRANSFER_SRC ---
    VkImageMemoryBarrier uploadToSrc{};
    uploadToSrc.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    uploadToSrc.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    uploadToSrc.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    uploadToSrc.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    uploadToSrc.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    uploadToSrc.image = m_uploadImage;
    uploadToSrc.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    uploadToSrc.subresourceRange.baseMipLevel = 0;
    uploadToSrc.subresourceRange.levelCount = 1;
    uploadToSrc.subresourceRange.baseArrayLayer = 0;
    uploadToSrc.subresourceRange.layerCount = 1;
    uploadToSrc.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    uploadToSrc.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &uploadToSrc);

    return RecordBlitAndPresent(cmd, imageIndex, m_uploadImage, m_uploadView, width, height, fence, isUpdate, false);
}

// Shared tail of a present: srcImage (TRANSFER_SRC layout) is scaled onto the acquired
// swapchain image (TRANSFER_DST layout), overlays are composited, and the frame is
// submitted and presented. srcIsRenderTarget: srcImage is a D3D colour image that goes
// back to COLOR_ATTACHMENT_OPTIMAL afterwards.
bool VulkanPresenter::RecordBlitAndPresent(VkCommandBuffer cmd, uint32_t imageIndex, VkImage srcImage,
                                                VkImageView srcView, uint32_t width, uint32_t height, VkFence fence,
                                                bool isUpdate, bool srcIsRenderTarget) {
    // --- Scale-mode dynamic blit to swapchain ---
    ScaleMode scaleMode = m_scaleMode;

    uint32_t dstW = m_swapchainExtent.width;
    uint32_t dstH = m_swapchainExtent.height;
    int32_t dstX = 0;
    int32_t dstY = 0;

    switch (scaleMode) {
    case ScaleMode::None:
        if (width <= m_swapchainExtent.width && height <= m_swapchainExtent.height) {
            dstW = width;
            dstH = height;
            dstX = (int32_t)((m_swapchainExtent.width - dstW) / 2);
            dstY = (int32_t)((m_swapchainExtent.height - dstH) / 2);
            break;
        }
        [[fallthrough]];
    case ScaleMode::Stretch:
        dstW = m_swapchainExtent.width;
        dstH = m_swapchainExtent.height;
        dstX = 0;
        dstY = 0;
        break;
    case ScaleMode::Integer: {
        int sx = (int)m_swapchainExtent.width / (int)width;
        int sy = (int)m_swapchainExtent.height / (int)height;
        int s = std::min(sx, sy);
        if (s >= 1) {
            dstW = width * s;
            dstH = height * s;
            dstX = ((int)m_swapchainExtent.width - (int)dstW) / 2;
            dstY = ((int)m_swapchainExtent.height - (int)dstH) / 2;
            break;
        }
        // Source exceeds swapchain in at least one dimension: fall through to
        // aspect-fit so vkCmdBlitImage never receives out-of-bounds dstOffsets.
        [[fallthrough]];
    }
    case ScaleMode::Aspect: {
        dstW = m_swapchainExtent.width;
        dstH = (uint32_t)(((uint64_t)m_swapchainExtent.width * (uint64_t)height) / (uint64_t)width);
        if (dstH > m_swapchainExtent.height) {
            dstH = m_swapchainExtent.height;
            dstW = (uint32_t)(((uint64_t)m_swapchainExtent.height * (uint64_t)width) / (uint64_t)height);
        }
        dstX = (int32_t)((m_swapchainExtent.width - dstW) / 2);
        dstY = (int32_t)((m_swapchainExtent.height - dstH) / 2);
        break;
    }
    }

    VkClearColorValue clearColor{};
    VkImageSubresourceRange clearRange{};
    clearRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    clearRange.levelCount = 1;
    clearRange.layerCount = 1;
    vkCmdClearColorImage(
        cmd,
        m_swapchainImages[imageIndex],
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        &clearColor,
        1,
        &clearRange);

    VkImageBlit blit{};
    blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.srcSubresource.layerCount = 1;
    blit.srcOffsets[1].x = (int32_t)width;
    blit.srcOffsets[1].y = (int32_t)height;
    blit.srcOffsets[1].z = 1;
    blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.dstSubresource.layerCount = 1;
    blit.dstOffsets[0].x = dstX;
    blit.dstOffsets[0].y = dstY;
    blit.dstOffsets[1].x = dstX + (int32_t)dstW;
    blit.dstOffsets[1].y = dstY + (int32_t)dstH;
    blit.dstOffsets[1].z = 1;
    ApplyZoomToBlit(blit, m_swapchainExtent, m_zoom);
    m_contentRect = { { blit.dstOffsets[0].x, blit.dstOffsets[0].y },
                      { (uint32_t)std::max(0, blit.dstOffsets[1].x - blit.dstOffsets[0].x),
                        (uint32_t)std::max(0, blit.dstOffsets[1].y - blit.dstOffsets[0].y) } };
    NoteContentMapping(blit, width, height);
    BlitScaled(cmd, srcImage, srcView, width, height, m_swapchainImages[imageIndex], blit);

    if (srcIsRenderTarget) {
        // Hand the D3D colour image back in the layout the next scene renders in.
        VkImageMemoryBarrier back{};
        back.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        back.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        back.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        back.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        back.image = srcImage;
        back.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        back.subresourceRange.levelCount = 1;
        back.subresourceRange.layerCount = 1;
        back.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        back.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &back);
    }

    // --- Composite SDL desktop overlay (MessageBox, dialogs) on top of DDraw ---
    if (!m_sdlDesktopPixels.empty() && m_sdlDesktopW > 0 && m_sdlDesktopH > 0) {
        CompositeSdlDesktop(imageIndex, cmd, blit);
    }

    // --- Color grade, then overlay (if active) ---
    const VkImageLayout postBlitLayout = GradeAndCompositeOverlay(imageIndex, cmd);
    const bool postBlitIsAttachment = postBlitLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    // --- Transition swapchain to PRESENT_SRC ---
    VkImageMemoryBarrier toPresent{};
    toPresent.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toPresent.oldLayout = postBlitLayout;
    toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    toPresent.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toPresent.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toPresent.image = m_swapchainImages[imageIndex];
    toPresent.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toPresent.subresourceRange.baseMipLevel = 0;
    toPresent.subresourceRange.levelCount = 1;
    toPresent.subresourceRange.baseArrayLayer = 0;
    toPresent.subresourceRange.layerCount = 1;
    toPresent.srcAccessMask = postBlitIsAttachment ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                                                   : VK_ACCESS_TRANSFER_WRITE_BIT;
    toPresent.dstAccessMask = 0;
    vkCmdPipelineBarrier(
        cmd,
        postBlitIsAttachment ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0, 0, nullptr, 0, nullptr, 1, &toPresent);

    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &m_imageAvailable;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &m_renderFinished;
    std::unique_lock<std::recursive_mutex> qlock(VulkanQueueMutex(), std::defer_lock);
    {
        PR::IpcPerf::Scope timing("presenter.queue_lock_wait");
        qlock.lock();
    }
    if (VkResult sub = vkQueueSubmit(m_queue, 1, &submitInfo, fence); sub != VK_SUCCESS) {
        LogPresentFailure("submit", sub);
        // The fence was reset above; leave it signaled again or every later
        // wait on this frame slot blocks forever.
        vkQueueSubmit(m_queue, 0, nullptr, fence);
        return false;
    }

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &m_renderFinished;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &m_swapchain;
    presentInfo.pImageIndices = &imageIndex;
    VkResult pres;
    {
        PR::IpcPerf::Scope timing("presenter.queue_present");
        pres = vkQueuePresentKHR(m_queue, &presentInfo);
    }
    qlock.unlock();
    if ((pres == VK_SUCCESS || pres == VK_SUBOPTIMAL_KHR) && isUpdate && g_nativeFramePresentedCallback) {
        g_nativeFramePresentedCallback();
    }
    if (pres != VK_SUCCESS && pres != VK_SUBOPTIMAL_KHR && pres != VK_ERROR_OUT_OF_DATE_KHR)
        LogPresentFailure("present", pres);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR) return RecreateIfNeeded(width, height, true);
    if (pres == VK_SUBOPTIMAL_KHR) {
        RecreateIfNeeded(width, height);
        return true;
    }
    return pres == VK_SUCCESS;
}

bool VulkanPresenter::PresentGpuImage(VkImage src, uint32_t width, uint32_t height, bool isUpdate,
                                           VkImageView srcView) {
    std::lock_guard<std::mutex> presentLock(m_presentMutex);
    if (!m_initialized || !m_swapchain || !src || width == 0 || height == 0) return false;
    WaitMenuFrame();
    if (!RecreateIfNeeded(width, height)) return false;
    if (m_waitForFrameSlot) m_waitForFrameSlot();
    g_presentPace.Mark(); // FL_PERF

    VkFence fence = m_inFlightFences[m_curFrame];
    VkCommandBuffer cmd = m_commandBuffers[m_curFrame];
    vkWaitForFences(m_device, 1, &fence, VK_TRUE, UINT64_MAX);
    uint32_t imageIndex = 0;
    VkResult acq = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, m_imageAvailable, VK_NULL_HANDLE, &imageIndex);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        RecreateIfNeeded(width, height, true); // nothing was submitted; the caller falls back
        return false;
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) return false;
    vkResetFences(m_device, 1, &fence);
    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(cmd, &beginInfo);

    // src's copy was submitted earlier on this queue; make its writes visible to the blit.
    VkMemoryBarrier copyDone{};
    copyDone.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    copyDone.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    copyDone.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkImageMemoryBarrier toDst{};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = m_swapchainImages[imageIndex];
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = 1;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &copyDone, 0, nullptr, 1, &toDst);
    return RecordBlitAndPresent(cmd, imageIndex, src, srcView, width, height, fence, isUpdate, false);
}

// PresentRawSurface: GPU compute path for 8/16bpp surfaces.
// Uploads raw pixel data + palette to GPU, dispatches compute shader
// to convert to RGBA, blits to swapchain.
bool VulkanPresenter::PresentRawSurface(
    const uint8_t* rawPixels, const uint32_t* palette,
    uint32_t width, uint32_t height,
    uint32_t pitch, uint32_t bpp,
    uint32_t rMask, uint32_t gMask, uint32_t bMask,
    bool hasPalette,
    bool isUpdate)
{
    std::lock_guard<std::mutex> presentLock(m_presentMutex);

    if (!m_initialized || !m_swapchain || !rawPixels || width == 0 || height == 0) {
        return false;
    }
    FlDumpFrame(rawPixels, palette, width, height, pitch, bpp);
    WaitMenuFrame();
    if (!m_computeInitialized) {
        // Fallback: caller should use PresentBGRA (CPU-converted)
        return false;
    }
    if (!RecreateIfNeeded(width, height)) {
        return false;
    }
    if (!m_computeInitialized) {
        // Swapchain recreation may fail to restore compute resources.
        // Let caller fall back to CPU conversion instead of using stale handles.
        return false;
    }
    if (m_waitForFrameSlot) m_waitForFrameSlot();
    g_presentPace.Mark(); // FL_PERF

    const size_t rawBytes = (size_t)height * (size_t)pitch;
    if (!EnsureStaging(rawBytes)) {
        return false;
    }
    if (!EnsureComputeOutputImage(width, height)) {
        return false;
    }

    // --- Upload raw pixels to staging buffer ---
    void* mapped = nullptr;
    if (vkMapMemory(m_device, m_stagingMemory, 0, rawBytes, 0, &mapped) != VK_SUCCESS || !mapped) {
        return false;
    }
    std::memcpy(mapped, rawPixels, rawBytes);
    vkUnmapMemory(m_device, m_stagingMemory);

    // --- Upload palette if 8bpp ---
    if (hasPalette && palette) {
        void* palMapped = nullptr;
        if (vkMapMemory(m_device, m_paletteMemory, 0, 1024, 0, &palMapped) == VK_SUCCESS && palMapped) {
            std::memcpy(palMapped, palette, 1024);
            vkUnmapMemory(m_device, m_paletteMemory);
            static bool s_loggedPalGpu = false;
            if (!s_loggedPalGpu) {
                s_loggedPalGpu = true;
                LOG_INFO << "[DDrawVulkan] GPU palette upload: entry[0]=0x" << std::hex << palette[0]
                         << " entry[10]=0x" << palette[10]
                         << " entry[20]=0x" << palette[20] << std::dec << std::endl;
            }
        } else {
            hasPalette = false;
        }
    }

    // --- Update descriptor set ---
    VkDescriptorBufferInfo rawBufInfo{};
    rawBufInfo.buffer = m_stagingBuffer;
    rawBufInfo.offset = 0;
    rawBufInfo.range = rawBytes;

    VkDescriptorBufferInfo palBufInfo{};
    palBufInfo.buffer = m_paletteBuffer;
    palBufInfo.offset = 0;
    palBufInfo.range = 1024;

    VkDescriptorImageInfo outImgInfo{};
    outImgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    outImgInfo.imageView = m_computeOutputView;
    outImgInfo.sampler = VK_NULL_HANDLE;

    VkWriteDescriptorSet writes[3]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = m_computeDescSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].pBufferInfo = &rawBufInfo;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = m_computeDescSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].pBufferInfo = &palBufInfo;

    writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[2].dstSet = m_computeDescSet;
    writes[2].dstBinding = 2;
    writes[2].descriptorCount = 1;
    writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[2].pImageInfo = &outImgInfo;

    vkUpdateDescriptorSets(m_device, 3, writes, 0, nullptr);

    // --- Sync and acquire ---
    VkFence fence = m_inFlightFences[m_curFrame];
    VkCommandBuffer cmd = m_commandBuffers[m_curFrame];
    vkWaitForFences(m_device, 1, &fence, VK_TRUE, UINT64_MAX);
    uint32_t imageIndex = 0;
    VkResult acq = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, m_imageAvailable, VK_NULL_HANDLE, &imageIndex);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        // No work was submitted, so the fence must remain signaled.
        return RecreateIfNeeded(width, height, true);
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
        return false;
    }
    vkResetFences(m_device, 1, &fence);

    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(cmd, &beginInfo);

    // --- Transition compute output image to GENERAL for shader writes ---
    VkImageMemoryBarrier compOutToGeneral{};
    compOutToGeneral.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    compOutToGeneral.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    compOutToGeneral.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    compOutToGeneral.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    compOutToGeneral.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    compOutToGeneral.image = m_computeOutputImage;
    compOutToGeneral.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    compOutToGeneral.subresourceRange.levelCount = 1;
    compOutToGeneral.subresourceRange.layerCount = 1;
    compOutToGeneral.srcAccessMask = 0;
    compOutToGeneral.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;

    // --- Transition swapchain image to TRANSFER_DST ---
    VkImageMemoryBarrier scToDst{};
    scToDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    scToDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    scToDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    scToDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    scToDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    scToDst.image = m_swapchainImages[imageIndex];
    scToDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    scToDst.subresourceRange.levelCount = 1;
    scToDst.subresourceRange.layerCount = 1;
    scToDst.srcAccessMask = 0;
    scToDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    VkImageMemoryBarrier initBarriers[2] = {compOutToGeneral, scToDst};
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, 2, initBarriers);

    // --- Dispatch compute shader ---
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_computePipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                            m_computeLayout, 0, 1, &m_computeDescSet, 0, nullptr);

    struct PushConsts {
        uint32_t width;
        uint32_t height;
        uint32_t pitch;
        uint32_t bpp;
        uint32_t rMask;
        uint32_t gMask;
        uint32_t bMask;
        uint32_t hasPalette;
    } pc;
    pc.width = width;
    pc.height = height;
    pc.pitch = pitch;
    pc.bpp = bpp;
    pc.rMask = rMask;
    pc.gMask = gMask;
    pc.bMask = bMask;
    pc.hasPalette = hasPalette ? 1u : 0u;
    vkCmdPushConstants(cmd, m_computeLayout,
                       VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);

    uint32_t groupX = (width + 15) / 16;
    uint32_t groupY = (height + 15) / 16;
    vkCmdDispatch(cmd, groupX, groupY, 1);

    // --- Barrier: compute shader writes done → transfer read ---
    VkImageMemoryBarrier compToTransfer{};
    compToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    compToTransfer.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    compToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    compToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    compToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    compToTransfer.image = m_computeOutputImage;
    compToTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    compToTransfer.subresourceRange.levelCount = 1;
    compToTransfer.subresourceRange.layerCount = 1;
    compToTransfer.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    compToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &compToTransfer);

    // --- Scale-mode dynamic letterbox blit to swapchain ---
    ScaleMode scaleMode = m_scaleMode;

    uint32_t dstW = m_swapchainExtent.width;
    uint32_t dstH = m_swapchainExtent.height;
    int32_t dstX = 0;
    int32_t dstY = 0;

    switch (scaleMode) {
    case ScaleMode::None:
        if (width <= m_swapchainExtent.width && height <= m_swapchainExtent.height) {
            dstW = width;
            dstH = height;
            dstX = (int32_t)((m_swapchainExtent.width - dstW) / 2);
            dstY = (int32_t)((m_swapchainExtent.height - dstH) / 2);
            break;
        }
        [[fallthrough]];
    case ScaleMode::Stretch:
        dstW = m_swapchainExtent.width;
        dstH = m_swapchainExtent.height;
        dstX = 0;
        dstY = 0;
        break;
    case ScaleMode::Integer: {
        int sx = (int)m_swapchainExtent.width / (int)width;
        int sy = (int)m_swapchainExtent.height / (int)height;
        int s = std::min(sx, sy);
        if (s >= 1) {
            dstW = width * s;
            dstH = height * s;
            dstX = ((int)m_swapchainExtent.width - (int)dstW) / 2;
            dstY = ((int)m_swapchainExtent.height - (int)dstH) / 2;
            break;
        }
        // Source exceeds swapchain in at least one dimension: fall through to
        // aspect-fit so vkCmdBlitImage never receives out-of-bounds dstOffsets.
        [[fallthrough]];
    }
    case ScaleMode::Aspect: {
        dstW = m_swapchainExtent.width;
        dstH = (uint32_t)(((uint64_t)m_swapchainExtent.width * (uint64_t)height) / (uint64_t)width);
        if (dstH > m_swapchainExtent.height) {
            dstH = m_swapchainExtent.height;
            dstW = (uint32_t)(((uint64_t)m_swapchainExtent.height * (uint64_t)width) / (uint64_t)height);
        }
        dstX = (int32_t)((m_swapchainExtent.width - dstW) / 2);
        dstY = (int32_t)((m_swapchainExtent.height - dstH) / 2);
        break;
    }
    }

    VkClearColorValue clearColor{};
    VkImageSubresourceRange clearRange{};
    clearRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    clearRange.levelCount = 1;
    clearRange.layerCount = 1;
    vkCmdClearColorImage(
        cmd,
        m_swapchainImages[imageIndex],
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        &clearColor, 1, &clearRange);

    VkImageBlit blit{};
    blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.srcSubresource.layerCount = 1;
    blit.srcOffsets[1].x = (int32_t)width;
    blit.srcOffsets[1].y = (int32_t)height;
    blit.srcOffsets[1].z = 1;
    blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.dstSubresource.layerCount = 1;
    blit.dstOffsets[0].x = dstX;
    blit.dstOffsets[0].y = dstY;
    blit.dstOffsets[1].x = dstX + (int32_t)dstW;
    blit.dstOffsets[1].y = dstY + (int32_t)dstH;
    blit.dstOffsets[1].z = 1;
    ApplyZoomToBlit(blit, m_swapchainExtent, m_zoom);
    m_contentRect = { { blit.dstOffsets[0].x, blit.dstOffsets[0].y },
                      { (uint32_t)std::max(0, blit.dstOffsets[1].x - blit.dstOffsets[0].x),
                        (uint32_t)std::max(0, blit.dstOffsets[1].y - blit.dstOffsets[0].y) } };
    NoteContentMapping(blit, width, height);
    BlitScaled(cmd, m_computeOutputImage, m_computeOutputView, width, height, m_swapchainImages[imageIndex], blit,
               m_computeOutputW, m_computeOutputH);

    // --- Composite SDL desktop overlay (MessageBox, dialogs) on top of DDraw ---
    if (!m_sdlDesktopPixels.empty() && m_sdlDesktopW > 0 && m_sdlDesktopH > 0) {
        CompositeSdlDesktop(imageIndex, cmd, blit);
    }

    // --- Color grade, then overlay (if active) ---
    const VkImageLayout postBlitLayout = GradeAndCompositeOverlay(imageIndex, cmd);
    const bool postBlitIsAttachment = postBlitLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    // --- Swapchain to PRESENT_SRC ---
    VkImageMemoryBarrier toPresent{};
    toPresent.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toPresent.oldLayout = postBlitLayout;
    toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    toPresent.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toPresent.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toPresent.image = m_swapchainImages[imageIndex];
    toPresent.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toPresent.subresourceRange.levelCount = 1;
    toPresent.subresourceRange.layerCount = 1;
    toPresent.srcAccessMask = postBlitIsAttachment ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                                                   : VK_ACCESS_TRANSFER_WRITE_BIT;
    toPresent.dstAccessMask = 0;
    vkCmdPipelineBarrier(
        cmd,
        postBlitIsAttachment ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0, 0, nullptr, 0, nullptr, 1, &toPresent);

    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &m_imageAvailable;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &m_renderFinished;
    std::unique_lock<std::recursive_mutex> qlock(VulkanQueueMutex());
    if (vkQueueSubmit(m_queue, 1, &submitInfo, fence) != VK_SUCCESS) {
        return false;
    }

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &m_renderFinished;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &m_swapchain;
    presentInfo.pImageIndices = &imageIndex;
    VkResult pres = vkQueuePresentKHR(m_queue, &presentInfo);
    qlock.unlock();
    if ((pres == VK_SUCCESS || pres == VK_SUBOPTIMAL_KHR) && isUpdate && g_nativeFramePresentedCallback) {
        g_nativeFramePresentedCallback();
    }
    if (pres == VK_ERROR_OUT_OF_DATE_KHR) return RecreateIfNeeded(width, height, true);
    if (pres == VK_SUBOPTIMAL_KHR) {
        RecreateIfNeeded(width, height);
        return true;
    }
    return pres == VK_SUCCESS;
}
