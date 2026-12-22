// USER32 shared state. Originally generated; now maintained by hand.
#include "user32_internal.hpp"

namespace User32 {

uint32_t s_activeWindow = 0;
std::atomic<uint64_t> s_asyncKeySeq[256]{};
uint32_t s_captureWindow = 0;
uint32_t s_currentCursorHandle = 0;
int s_cursorClipBottom = 0;
int s_cursorClipLeft = 0;
int s_cursorClipRight = 0;
int s_cursorClipTop = 0;
int s_cursorDisplayCount = 0;
Desktop* s_desktop = nullptr;
std::unordered_map<void*, DInputDeviceState> s_dinputDevices;
std::mutex s_dinputMutex;
uint32_t s_focusedWindow = 0;
thread_local bool s_guestPostingMessage = false;
bool s_hasCursorClip = false;
std::unordered_map<uint32_t, WindowHook> s_hooks;
std::mutex s_hooksMutex;
std::unordered_map<uint32_t, ImageListInfo> s_imageLists;
bool s_inGuestWndProc = false;
std::map<int, bool> s_keyEdgePressed;
std::map<int, bool> s_keyStates;
std::mutex s_keyStatesMutex;
int32_t s_lastMessagePosX = 0;
int32_t s_lastMessagePosY = 0;
uint32_t s_lastMessageTime = 0;
uint32_t s_mainThreadId = 0;
int s_pendingDisplayModeWidth = -1;
int s_pendingDisplayModeHeight = -1;
std::deque<GuestMsg> s_msgQueue;
std::condition_variable_any s_msgQueueCond;
std::recursive_mutex s_msgQueueMutex;
uint32_t s_nextHookHandle = 0x9000;
uint32_t s_nextTimerId = 1;
bool s_presentAllowedByGameOverride = false;
bool s_sdlQuitRequested = false;
std::unordered_map<int, uint32_t> s_sysColorBrushCache;
std::recursive_mutex s_timerMutex;
std::vector<Timer> s_timers;
bool s_userReleasedMouse = false;
std::map<uint32_t, std::map<int, long>> s_windowLongs;
std::unordered_map<uint32_t, std::unordered_map<std::string, uint32_t>> s_windowProps;
std::map<uint32_t, int> s_messageBoxResults;
std::condition_variable s_msgBoxCv;
std::mutex s_msgBoxMutex;
bool s_activationMessagesSent = false;
bool s_forwardedCursorValid = false;
int s_forwardedCursorX = 0;
int s_forwardedCursorY = 0;
std::string s_guestExePath;
std::map<uint32_t, Menu> s_menus;
uint32_t s_nextMenuHandle = 0x5000;
std::map<uint32_t, uint32_t> s_windowMenus;
std::map<uint32_t, uint32_t> s_dialogFuncs;
uint16_t s_nextClassAtom = 0xC000;
std::map<uint16_t, WindowClassInfo> s_windowClasses;
std::map<uint32_t, uint16_t> s_windowToClass;
std::atomic<bool> s_hostInputSuppressed{false};
std::atomic<bool> s_presentOverrideActive{false};

} // namespace User32
