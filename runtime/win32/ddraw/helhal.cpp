#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "helhal.h"
#include "diagnostics/log.h"

namespace DDraw {

DDHAL_Dispatch g_dispatch;

void InitHEL();
void InitHELSurf();
void InitHAL();

void InitDispatch() {
    LOG_INFO << "[DDrawDispatch] Initializing HEL/HAL dispatch layer" << std::endl;
    InitHAL();
    InitHEL();
    InitHELSurf();
    LOG_INFO << "[DDrawDispatch] Dispatch initialized (all paths routed through HEL)" << std::endl;
}

} // namespace DDraw
