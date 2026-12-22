// ddraw.dll exports, matching Register_ddraw.inc. Keep the two in step.
#include "boundary.hpp"
extern "C" const ApiDef ddraw_apis[] = {
    {"ddraw.dll", "DirectDrawCreate", 3, &DDraw::Export<&DDraw::MyDirectDrawCreate>::invoke},
    {"ddraw.dll", "#5", 3, &DDraw::Export<&DDraw::MyDirectDrawCreate>::invoke},
    {"ddraw.dll", "DirectDrawCreateClipper", 3, &DDraw::Export<&DDraw::MyDirectDrawCreateClipper>::invoke},
    {"ddraw.dll", "#6", 3, &DDraw::Export<&DDraw::MyDirectDrawCreateClipper>::invoke},
    {"ddraw.dll", "DirectDrawCreateEx", 4, &DDraw::Export<&DDraw::MyDirectDrawCreateEx>::invoke},
    {"ddraw.dll", "#7", 4, &DDraw::Export<&DDraw::MyDirectDrawCreateEx>::invoke},
    {"ddraw.dll", "DirectDrawEnumerateA", 2, &DDraw::Export<&DDraw::MyDirectDrawEnumerateA>::invoke},
    {"ddraw.dll", "DirectDrawEnumerateW", 2, &DDraw::Export<&DDraw::MyDirectDrawEnumerateW>::invoke},
    {"ddraw.dll", "DirectDrawEnumerateExA", 3, &DDraw::Export<&DDraw::MyDirectDrawEnumerateExA>::invoke},
    {"ddraw.dll", "DirectDrawEnumerateExW", 3, &DDraw::Export<&DDraw::MyDirectDrawEnumerateExW>::invoke},
    {"ddraw.dll", "#8", 2, &DDraw::Export<&DDraw::MyDirectDrawEnumerateA>::invoke},
    {"ddraw.dll", "AcquireDDThreadLock", 0, &DDraw::Export<&DDraw::MyDD_AcquireThreadLock>::invoke},
    {"ddraw.dll", "ReleaseDDThreadLock", 0, &DDraw::Export<&DDraw::MyDD_ReleaseThreadLock>::invoke},
    {"ddraw.dll", "D3DParseUnknownCommand", 2, &DDraw::Export<&DDraw::MyDD_D3DParseUnknownCommand>::invoke},
    {"ddraw.dll", "GetSurfaceFromDC", 3, &DDraw::Export<&DDraw::MyDD_GetSurfaceFromDC>::invoke},
};
extern "C" const size_t ddraw_api_count = sizeof ddraw_apis / sizeof ddraw_apis[0];
static_assert(DDraw::Export<&DDraw::MyDirectDrawCreate>::nargs == 3, "DDraw::MyDirectDrawCreate argument count");
static_assert(DDraw::Export<&DDraw::MyDirectDrawCreateClipper>::nargs == 3, "DDraw::MyDirectDrawCreateClipper argument count");
static_assert(DDraw::Export<&DDraw::MyDirectDrawCreateEx>::nargs == 4, "DDraw::MyDirectDrawCreateEx argument count");
static_assert(DDraw::Export<&DDraw::MyDirectDrawEnumerateA>::nargs == 2, "DDraw::MyDirectDrawEnumerateA argument count");
static_assert(DDraw::Export<&DDraw::MyDirectDrawEnumerateW>::nargs == 2, "DDraw::MyDirectDrawEnumerateW argument count");
static_assert(DDraw::Export<&DDraw::MyDirectDrawEnumerateExA>::nargs == 3, "DDraw::MyDirectDrawEnumerateExA argument count");
static_assert(DDraw::Export<&DDraw::MyDirectDrawEnumerateExW>::nargs == 3, "DDraw::MyDirectDrawEnumerateExW argument count");
static_assert(DDraw::Export<&DDraw::MyDD_AcquireThreadLock>::nargs == 0, "DDraw::MyDD_AcquireThreadLock argument count");
static_assert(DDraw::Export<&DDraw::MyDD_ReleaseThreadLock>::nargs == 0, "DDraw::MyDD_ReleaseThreadLock argument count");
static_assert(DDraw::Export<&DDraw::MyDD_D3DParseUnknownCommand>::nargs == 2, "DDraw::MyDD_D3DParseUnknownCommand argument count");
static_assert(DDraw::Export<&DDraw::MyDD_GetSurfaceFromDC>::nargs == 3, "DDraw::MyDD_GetSurfaceFromDC argument count");
