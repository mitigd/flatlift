/* winmm/timer.c: multimedia timers. */
#include "../win32.h"

const ApiDef winmm_timer_apis[] = {
    {"winmm.dll", "timeGetTime", 0, win32_tick_ms},
    {"winmm.dll", "timeBeginPeriod", 1, win32_noop0},
    {"winmm.dll", "timeEndPeriod", 1, win32_noop0},
};
const size_t winmm_timer_api_count = sizeof(winmm_timer_apis) / sizeof(winmm_timer_apis[0]);
