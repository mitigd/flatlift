/* USER32 host DLL: what its sources share. Included by every adapted USER32 and
 * window-manager file in place of the shared host header.
 * The records, state and declarations come from the original headers through the
 * generated user32_state.hpp and user32_decls.hpp. */
#pragma once
#include "../guest.hpp"
extern "C" {
#include "../../ntdll/ntdll.h"
}
#include "../log.hpp"
#include "../windefs.hpp"
#include "user32_sdk.hpp"
#include "../gdi32/gdi32.hpp"
#include "../ddraw/present.hpp"
#include "display_mode.hpp"
#include "surface.hpp"
#include "user32.hpp"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#include <set>
#include <unordered_set>
#include <fstream>
#ifndef _WIN32
#include <strings.h>
#include <cwchar>
// The same POSIX spellings Win32Compat.h uses; no host SDK import.
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _wcsnicmp wcsncasecmp
inline int _wcsicmp(const wchar_t* left, const wchar_t* right) { return wcscasecmp(left, right); }
#endif

#ifndef __cdecl
#define __cdecl
#endif
// USER32 only passes this guest address on to the MENUITEMINFO decoder.
struct MENUITEMINFOA;
#ifndef IS_INTRESOURCE
#define IS_INTRESOURCE(value) ((reinterpret_cast<uintptr_t>(value) >> 16) == 0)
#endif

namespace User32 {
/* flatlift has no Win16 VM; `Win16Host::g_vm` tests read this. */
inline constexpr void* kWin16Vm = nullptr;
} // namespace User32

#include "wm/Desktop.h"
#include "user32_state.hpp"
#include "user32_decls.hpp"
#include "user32_kernel.hpp"
#include "boundary.hpp"
#include "user32_shared.hpp"
#include "GuestPtr.h"
#include "SDLKeyMapping.h"
#include "ResourceManager.h"
