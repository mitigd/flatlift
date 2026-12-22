#pragma once
#include <cstdint>
#include <vector>

// A dialog message sent through a subclass procedure (MessageQueue.cpp,
// CallDialogMessage). `chained` is set when the subclass passes it on to the
// original dialog procedure (CallWindowProc with the dialog sentinel).
namespace User32 {
struct DialogSubclassCall {
    uint32_t hwnd;
    uint32_t msg;
    bool chained;
};
extern std::vector<DialogSubclassCall> g_dialogSubclassCalls;
} // namespace User32
