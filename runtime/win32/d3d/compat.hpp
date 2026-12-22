/* Small flatlift host-side compatibility layer for the copied DXVK bridge. */
#pragma once
#if !defined(_WIN32)
#define __stdcall
#endif
#include "../guest.hpp"
#include "../log.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
