#pragma once
#include "guest.h"
#include "abi.h"
#include "../user32/graphics_settings.hpp"
#include "../user32/display_mode.hpp"
#include "present.hpp"

namespace DDraw {
/* Only the host services used by the adapted modules belong here. */
class Host {
public:
    static Guest *GetEngine() {
        static thread_local Guest memory(::guest::ctx());
        memory = Guest(::guest::ctx());
        return &memory;
    }
    static uint32_t AllocateGuest(uint32_t size, bool = false) { return ::guest::alloc(size); }
    static Host *GetInstance() { static Host host; return &host; }
    Graphics::Settings& GetGameSettings() { return Graphics::settings; }
    static int GetInitialScreenWidth() { return User32::display_mode().width; }
    static int GetInitialScreenHeight() { return User32::display_mode().height; }
    static std::string GetExeDirectory() { return g_game_dir; }
    using RenderBackend = DDraw::RenderBackend;
    inline static RenderBackend& s_ddrawBackend = DDraw::s_ddrawBackend;
    inline static uint32_t& s_ddrawWidth = DDraw::s_ddrawWidth;
    inline static uint32_t& s_ddrawHeight = DDraw::s_ddrawHeight;
    inline static bool s_texDump = false;
    static int MyDD_QueryInterface(void* self, void* riid, void** ppvObj);
    static int MyDDS_QueryInterface(void* self, void* riid, void** ppvObj);
    static uint32_t MyDD_AddRef(void* self);
    static uint32_t MyDD_Release(void* self);
};
}
