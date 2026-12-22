// user32.dll exports, matching Register_user32.inc. Keep the two in step.
#include "user32_internal.hpp"
#include "../api.hpp"
using namespace User32;
extern "C" const ApiDef user32_apis[] = {
    {"user32.dll", "GetKeyboardLayout", 1, &api::Thunk<&GetKeyboardLayout>::invoke},
    {"user32.dll", "GetKeyboardLayoutList", 2, &api::Thunk<&GetKeyboardLayoutList>::invoke},
    {"user32.dll", "ActivateKeyboardLayout", 2, &api::Thunk<&ActivateKeyboardLayout>::invoke},
    {"user32.dll", "LoadKeyboardLayoutA", 2, &api::Thunk<&LoadKeyboardLayoutA>::invoke},
    {"user32.dll", "LoadKeyboardLayoutW", 2, &api::Thunk<&LoadKeyboardLayoutA>::invoke},
    {"user32.dll", "GetKeyboardType", 1, &api::Thunk<&GetKeyboardType>::invoke},
    {"user32.dll", "GetKeyboardLayoutNameA", 1, &api::Thunk<&GetKeyboardLayoutNameA>::invoke},
    {"user32.dll", "GetKeyboardLayoutNameW", 1, &api::Thunk<&GetKeyboardLayoutNameW>::invoke},
    {"user32.dll", "MapVirtualKeyA", 2, &api::Thunk<&MapVirtualKeyA>::invoke},
    {"user32.dll", "MapVirtualKeyW", 2, &api::Thunk<&MapVirtualKeyW>::invoke},
    {"user32.dll", "MapVirtualKeyExA", 3, &api::Thunk<&MapVirtualKeyExA>::invoke},
    {"user32.dll", "MapVirtualKeyExW", 3, &api::Thunk<&MapVirtualKeyExW>::invoke},
    {"user32.dll", "MessageBoxA", 4, &api::Thunk<&MessageBoxA>::invoke},
    {"user32.dll", "MessageBoxExA", 5, &api::Thunk<&MessageBoxExA>::invoke},
    {"user32.dll", "MessageBoxExW", 5, &api::Thunk<&MessageBoxExW>::invoke},
    {"user32.dll", "IsCharAlphaW", 1, &api::Thunk<&IsCharAlphaW>::invoke},
    {"user32.dll", "CharNextExA", 3, &api::Thunk<&CharNextExA>::invoke},
    {"user32.dll", "wsprintfA", -1, &api::Thunk<&My_wsprintfA>::invoke},
    {"user32.dll", "wsprintfW", -1, &api::Thunk<&My_wsprintfW>::invoke},
    {"user32.dll", "wvsprintfA", 3, &api::Thunk<&My_wvsprintfA>::invoke},
    {"user32.dll", "wvsprintfW", 3, &api::Thunk<&My_wvsprintfW>::invoke},
    {"user32.dll", "MessageBoxW", 4, &api::Thunk<&MessageBoxW>::invoke},
    {"user32.dll", "SystemParametersInfoW", 4, &api::Thunk<&SystemParametersInfoW>::invoke},
    {"user32.dll", "SystemParametersInfoA", 4, &api::Thunk<&SystemParametersInfoA>::invoke},
    {"user32.dll", "FlashWindow", 2, &api::Thunk<&FlashWindow>::invoke},
    {"user32.dll", "CreateWindowExA", 12, &api::Thunk<&CreateWindowExA>::invoke},
    {"user32.dll", "CreateWindowExW", 12, &api::Thunk<&CreateWindowExW>::invoke},
    {"user32.dll", "CreateWindowA", 11, &api::Thunk<&CreateWindowA>::invoke},
    {"user32.dll", "CreateWindowW", 11, &api::Thunk<&CreateWindowW>::invoke},
    {"user32.dll", "RegisterClassExA", 1, &api::Thunk<&RegisterClassExA>::invoke},
    {"user32.dll", "RegisterClassExW", 1, &api::Thunk<&RegisterClassExW>::invoke},
    {"user32.dll", "RegisterClassW", 1, &api::Thunk<&RegisterClassW>::invoke},
    {"user32.dll", "GetMessageA", 4, &api::Thunk<&GetMessageA>::invoke},
    {"user32.dll", "GetMessageW", 4, &api::Thunk<&GetMessageW>::invoke},
    {"user32.dll", "PeekMessageW", 5, &api::Thunk<&PeekMessageW>::invoke},
    {"user32.dll", "SetWindowContextHelpId", 2, &api::Thunk<&SetWindowContextHelpId>::invoke},
    {"user32.dll", "CountClipboardFormats", 0, &api::Thunk<&CountClipboardFormats>::invoke},
    {"user32.dll", "GetMenuStringW", 5, &api::Thunk<&GetMenuStringW>::invoke},
    {"user32.dll", "ShowOwnedPopups", 2, &api::Thunk<&ShowOwnedPopups>::invoke},
    {"user32.dll", "WaitForInputIdle", 2, &api::Thunk<&WaitForInputIdle>::invoke},
    {"user32.dll", "PeekMessageA", 5, &api::Thunk<&PeekMessageA>::invoke},
    {"user32.dll", "WaitMessage", 0, &api::Thunk<&WaitMessage>::invoke},
    {"user32.dll", "MsgWaitForMultipleObjects", 5, &api::Thunk<&MsgWaitForMultipleObjects>::invoke},
    {"user32.dll", "TranslateMessage", 1, &api::Thunk<&TranslateMessage>::invoke},
    {"user32.dll", "DispatchMessageA", 1, &api::Thunk<&DispatchMessageA>::invoke},
    {"user32.dll", "DispatchMessageW", 1, &api::Thunk<&DispatchMessageW>::invoke},
    {"user32.dll", "PostQuitMessage", 1, &api::Thunk<&PostQuitMessage>::invoke},
    {"user32.dll", "DefWindowProcA", 4, &api::Thunk<&DefWindowProcA>::invoke},
    {"user32.dll", "DefWindowProcW", 4, &api::Thunk<&DefWindowProcW>::invoke},
    {"user32.dll", "CreateMDIWindowA", 10, &api::Thunk<&CreateMDIWindowA>::invoke},
    {"user32.dll", "CreateMDIWindowW", 10, &api::Thunk<&CreateMDIWindowW>::invoke},
    {"user32.dll", "DefFrameProcA", 5, &api::Thunk<&DefFrameProcA>::invoke},
    {"user32.dll", "DefFrameProcW", 5, &api::Thunk<&DefFrameProcW>::invoke},
    {"user32.dll", "DefMDIChildProcA", 4, &api::Thunk<&DefMDIChildProcA>::invoke},
    {"user32.dll", "DefMDIChildProcW", 4, &api::Thunk<&DefMDIChildProcW>::invoke},
    {"user32.dll", "ShowWindow", 2, &api::Thunk<&ShowWindow>::invoke},
    {"user32.dll", "OpenIcon", 1, &api::Thunk<&OpenIcon>::invoke},
    {"user32.dll", "UpdateWindow", 1, &api::Thunk<&UpdateWindow>::invoke},
    {"user32.dll", "GetDC", 1, &api::Thunk<&GetDC>::invoke},
    {"user32.dll", "GetWindowDC", 1, &api::Thunk<&GetWindowDC>::invoke},
    {"user32.dll", "ReleaseDC", 2, &api::Thunk<&ReleaseDC>::invoke},
    {"user32.dll", "BeginPaint", 2, &api::Thunk<&BeginPaint>::invoke},
    {"user32.dll", "EndPaint", 2, &api::Thunk<&EndPaint>::invoke},
    {"user32.dll", "GetWindowPlacement", 2, &api::Thunk<&GetWindowPlacement>::invoke},
    {"user32.dll", "SetWindowPlacement", 2, &api::Thunk<&SetWindowPlacement>::invoke},
    {"user32.dll", "LoadIconW", 2, &api::Thunk<&LoadIconW>::invoke},
    {"user32.dll", "LoadCursorW", 2, &api::Thunk<&LoadCursorW>::invoke},
    {"user32.dll", "OemToCharBuffA", 3, &api::Thunk<&OemToCharBuffA>::invoke},
    {"user32.dll", "OemToCharA", 2, &api::Thunk<&OemToCharA>::invoke},
    {"user32.dll", "CharToOemW", 2, &api::Thunk<&CharToOemW>::invoke},
    {"user32.dll", "CharToOemBuffW", 3, &api::Thunk<&CharToOemBuffW>::invoke},
    {"user32.dll", "OemToCharW", 2, &api::Thunk<&OemToCharW>::invoke},
    {"user32.dll", "OemToCharBuffW", 3, &api::Thunk<&OemToCharBuffW>::invoke},
    {"user32.dll", "OemKeyScan", 1, &api::Thunk<&OemKeyScan>::invoke},
    {"user32.dll", "CharNextA", 1, &api::Thunk<&CharNextA>::invoke},
    {"user32.dll", "CharNextW", 1, &api::Thunk<&CharNextW>::invoke},
    {"user32.dll", "GetWindowLongW", 2, &api::Thunk<&GetWindowLongW>::invoke},
    {"user32.dll", "GetWindowTextA", 3, &api::Thunk<&GetWindowTextA>::invoke},
    {"user32.dll", "MoveWindow", 6, &api::Thunk<&MoveWindow>::invoke},
    {"user32.dll", "SendMessageA", 4, &api::Thunk<&SendMessageA>::invoke},
    {"user32.dll", "ClientToScreen", 2, &api::Thunk<&ClientToScreen>::invoke},
    {"user32.dll", "LoadAcceleratorsA", 2, &api::Thunk<&LoadAcceleratorsA>::invoke},
    {"user32.dll", "LoadAcceleratorsW", 2, &api::Thunk<&LoadAcceleratorsW>::invoke},
    {"user32.dll", "LoadImageW", 6, &api::Thunk<&LoadImageW>::invoke},
    {"user32.dll", "TranslateAcceleratorW", 3, &api::Thunk<&TranslateAcceleratorW>::invoke},
    {"user32.dll", "UnregisterClassW", 2, &api::Thunk<&UnregisterClassW>::invoke},
    {"user32.dll", "SetWindowLongW", 3, &api::Thunk<&SetWindowLongW>::invoke},
    {"user32.dll", "GetWindowLongPtrW", 2, &api::Thunk<&GetWindowLongPtrW>::invoke},
    {"user32.dll", "SetWindowLongPtrW", 3, &api::Thunk<&SetWindowLongPtrW>::invoke},
    {"user32.dll", "CharUpperW", 1, &api::Thunk<&CharUpperW>::invoke},
    {"user32.dll", "CharLowerW", 1, &api::Thunk<&CharLowerW>::invoke},
    {"user32.dll", "CharUpperBuffW", 2, &api::Thunk<&CharUpperBuffW>::invoke},
    {"user32.dll", "CharLowerBuffW", 2, &api::Thunk<&CharLowerBuffW>::invoke},
    {"user32.dll", "SetWinEventHook", 7, &api::Thunk<&SetWinEventHook>::invoke},
    {"user32.dll", "NotifyWinEvent", 4, &api::Thunk<&NotifyWinEvent>::invoke},
    {"user32.dll", "GetDpiForWindow", 1, &api::Thunk<&GetDpiForWindow>::invoke},
    {"user32.dll", "UnhookWinEvent", 1, &api::Thunk<&UnhookWinEvent>::invoke},
    {"user32.dll", "CreateDialogIndirectParamA", 5, &api::Thunk<&CreateDialogIndirectParamA>::invoke},
    {"user32.dll", "CreateDialogIndirectParamW", 5, &api::Thunk<&CreateDialogIndirectParamA>::invoke},
    {"user32.dll", "DialogBoxIndirectParamA", 5, &api::Thunk<&DialogBoxIndirectParamA>::invoke},
    {"user32.dll", "MapDialogRect", 2, &api::Thunk<&MapDialogRect>::invoke},
    {"user32.dll", "SetWindowsHookExW", 4, &api::Thunk<&SetWindowsHookExW>::invoke},
    {"user32.dll", "CreateDialogParamW", 5, &api::Thunk<&CreateDialogParamW>::invoke},
    {"user32.dll", "SetTimer", 4, &api::Thunk<&SetTimer>::invoke},
    {"user32.dll", "KillTimer", 2, &api::Thunk<&KillTimer>::invoke},
    {"user32.dll", "GetScrollRange", 4, &api::Thunk<&GetScrollRange>::invoke},
    {"user32.dll", "TranslateMDISysAccel", 2, &api::Thunk<&TranslateMDISysAccel>::invoke},
    {"user32.dll", "GetTabbedTextExtentA", 5, &api::Thunk<&GetTabbedTextExtentA>::invoke},
    {"user32.dll", "ChildWindowFromPoint", 3, &api::Thunk<&ChildWindowFromPoint>::invoke},
    {"user32.dll", "ChildWindowFromPointEx", 4, &api::Thunk<&ChildWindowFromPointEx>::invoke},
    {"user32.dll", "RealChildWindowFromPoint", 3, &api::Thunk<&RealChildWindowFromPoint>::invoke},
    {"user32.dll", "GetWindowContextHelpId", 1, &api::Thunk<&GetWindowContextHelpId>::invoke},
    {"user32.dll", "CloseWindow", 1, &api::Thunk<&CloseWindow>::invoke},
    {"user32.dll", "RegisterHotKey", 4, &api::Thunk<&RegisterHotKey>::invoke},
    {"user32.dll", "UnregisterHotKey", 2, &api::Thunk<&UnregisterHotKey>::invoke},
    {"user32.dll", "MessageBoxIndirectA", 1, &api::Thunk<&MessageBoxIndirectA>::invoke},
    {"user32.dll", "MessageBoxIndirectW", 1, &api::Thunk<&MessageBoxIndirectW>::invoke},
    {"user32.dll", "CharToOemBuffA", 3, &api::Thunk<&CharToOemBuffA>::invoke},
    {"user32.dll", "IsCharLowerA", 1, &api::Thunk<&IsCharLowerA>::invoke},
    {"user32.dll", "IsCharAlphaA", 1, &api::Thunk<&IsCharAlphaA>::invoke},
    {"user32.dll", "IsCharUpperA", 1, &api::Thunk<&IsCharUpperA>::invoke},
    {"user32.dll", "IsCharAlphaNumericA", 1, &api::Thunk<&IsCharAlphaNumericA>::invoke},
    {"user32.dll", "GetDialogBaseUnits", 0, &api::Thunk<&GetDialogBaseUnits>::invoke},
    {"user32.dll", "GetMenuStringA", 5, &api::Thunk<&GetMenuStringA>::invoke},
    {"user32.dll", "SetSysColors", 3, &api::Thunk<&SetSysColors>::invoke},
    {"user32.dll", "GetSysColor", 1, &api::Thunk<&GetSysColor>::invoke},
    {"user32.dll", "GetSysColorBrush", 1, &api::Thunk<&GetSysColorBrush>::invoke},
    {"user32.dll", "GetSystemMetrics", 1, &api::Thunk<&GetSystemMetrics>::invoke},
    {"user32.dll", "SetMessageQueue", 1, &api::Thunk<&SetMessageQueue>::invoke},
    {"user32.dll", "EnumWindows", 2, &api::Thunk<&EnumWindows>::invoke},
    {"user32.dll", "GetActiveWindow", 0, &api::Thunk<&GetActiveWindow>::invoke},
    {"user32.dll", "GetTopWindow", 1, &api::Thunk<&GetTopWindow>::invoke},
    {"user32.dll", "GetWindowThreadProcessId", 2, &api::Thunk<&GetWindowThreadProcessId>::invoke},
    {"user32.dll", "RegisterClassA", 1, &api::Thunk<&RegisterClassA>::invoke},
    {"user32.dll", "GetClientRect", 2, &api::Thunk<&GetClientRect>::invoke},
    {"user32.dll", "InvalidateRect", 3, &api::Thunk<&InvalidateRect>::invoke},
    {"user32.dll", "RedrawWindow", 4, &api::Thunk<&RedrawWindow>::invoke},
    {"user32.dll", "SetRect", 5, &api::Thunk<&SetRect>::invoke},
    {"user32.dll", "SetRectEmpty", 1, &api::Thunk<&SetRectEmpty>::invoke},
    {"user32.dll", "CopyRect", 2, &api::Thunk<&CopyRect>::invoke},
    {"user32.dll", "OffsetRect", 3, &api::Thunk<&OffsetRect>::invoke},
    {"user32.dll", "InflateRect", 3, &api::Thunk<&InflateRect>::invoke},
    {"user32.dll", "IsRectEmpty", 1, &api::Thunk<&IsRectEmpty>::invoke},
    {"user32.dll", "EqualRect", 2, &api::Thunk<&EqualRect>::invoke},
    {"user32.dll", "PtInRect", 3, &api::Thunk<&PtInRect>::invoke},
    {"user32.dll", "IntersectRect", 3, &api::Thunk<&IntersectRect>::invoke},
    {"user32.dll", "GetUpdateRect", 3, &api::Thunk<&GetUpdateRect>::invoke},
    {"user32.dll", "GetClientRectW", 2, &api::Thunk<&GetClientRectW>::invoke},
    {"user32.dll", "GetAsyncKeyState", 1, &api::Thunk<&GetAsyncKeyState>::invoke},
    {"user32.dll", "VkKeyScanA", 1, &api::Thunk<&VkKeyScanA>::invoke},
    {"user32.dll", "VkKeyScanW", 1, &api::Thunk<&VkKeyScanW>::invoke},
    {"user32.dll", "GetCursorPos", 1, &api::Thunk<&GetCursorPos>::invoke},
    {"user32.dll", "ShowCursor", 1, &api::Thunk<&ShowCursor>::invoke},
    {"user32.dll", "SetWindowPos", 7, &api::Thunk<&SetWindowPos>::invoke},
    {"user32.dll", "GetDlgItem", 2, &api::Thunk<&GetDlgItem>::invoke},
    {"user32.dll", "GetParent", 1, &api::Thunk<&GetParent>::invoke},
    {"user32.dll", "PostMessageA", 4, &api::Thunk<&PostMessageA>::invoke},
    {"user32.dll", "SendMessageA", 4, &api::Thunk<&SendMessageA>::invoke},
    {"user32.dll", "LoadIconA", 2, &api::Thunk<&LoadIconA>::invoke},
    {"user32.dll", "LoadBitmapA", 2, &api::Thunk<&LoadBitmapA>::invoke},
    {"user32.dll", "LoadBitmapW", 2, &api::Thunk<&LoadBitmapW>::invoke},
    {"user32.dll", "LoadCursorA", 2, &api::Thunk<&LoadCursorA>::invoke},
    {"user32.dll", "GetWindowLongA", 2, &api::Thunk<&GetWindowLongA>::invoke},
    {"user32.dll", "GetWindowWord", 2, &api::Thunk<&GetWindowWord>::invoke},
    {"user32.dll", "SetWindowWord", 3, &api::Thunk<&SetWindowWord>::invoke},
    {"user32.dll", "GetWindow", 2, &api::Thunk<&GetWindow>::invoke},
    {"user32.dll", "SetWindowLongA", 3, &api::Thunk<&SetWindowLongA>::invoke},
    {"user32.dll", "GetDesktopWindow", 0, &api::Thunk<&GetDesktopWindow>::invoke},
    {"user32.dll", "GetWindowRect", 2, &api::Thunk<&GetWindowRect>::invoke},
    {"user32.dll", "SetCursor", 1, &api::Thunk<&SetCursor>::invoke},
    {"user32.dll", "PostMessageW", 4, &api::Thunk<&PostMessageW>::invoke},
    {"user32.dll", "SendMessageW", 4, &api::Thunk<&SendMessageW>::invoke},
    {"user32.dll", "SetWindowTextW", 2, &api::Thunk<&SetWindowTextW>::invoke},
    {"user32.dll", "TabbedTextOutA", 8, &api::Thunk<&TabbedTextOutA>::invoke},
    {"user32.dll", "TabbedTextOutW", 8, &api::Thunk<&TabbedTextOutW>::invoke},
    {"user32.dll", "TabbedTextOutW", 8, &api::Thunk<&TabbedTextOutW>::invoke},
    {"user32.dll", "GetKeyboardLayout", 1, &api::Thunk<&GetKeyboardLayout>::invoke},
    {"user32.dll", "PostThreadMessageA", 4, &api::Thunk<&PostThreadMessageA>::invoke},
    {"user32.dll", "SetDlgItemTextW", 3, &api::Thunk<&SetDlgItemTextW>::invoke},
    {"user32.dll", "GetDlgItemTextW", 4, &api::Thunk<&GetDlgItemTextW>::invoke},
    {"user32.dll", "GetMenuItemRect", 4, &api::Thunk<&GetMenuItemRect>::invoke},
    {"user32.dll", "DialogBoxParamW", 5, &api::Thunk<&DialogBoxParamW>::invoke},
    {"user32.dll", "SetFocus", 1, &api::Thunk<&SetFocusFromGuest>::invoke},
    {"user32.dll", "SystemParametersInfoA", 4, &api::Thunk<&SystemParametersInfoA>::invoke},
    {"user32.dll", "AdjustWindowRect", 3, &api::Thunk<&AdjustWindowRect>::invoke},
    {"user32.dll", "AdjustWindowRectEx", 4, &api::Thunk<&AdjustWindowRectEx>::invoke},
    {"user32.dll", "GetFocus", 0, &api::Thunk<&GetFocus>::invoke},
    {"user32.dll", "IsWindow", 1, &api::Thunk<&IsWindow>::invoke},
    {"user32.dll", "SetActiveWindow", 1, &api::Thunk<&SetActiveWindowFromGuest>::invoke},
    {"user32.dll", "FrameRect", 3, &api::Thunk<&FrameRect>::invoke},
    {"user32.dll", "FillRect", 3, &api::Thunk<&FillRect>::invoke},
    {"user32.dll", "DrawTextA", 5, &api::Thunk<&Gdi32::DrawTextA>::invoke},
    {"user32.dll", "DrawTextW", 5, &api::Thunk<&Gdi32::DrawTextW>::invoke},
    {"user32.dll", "EnableWindow", 2, &api::Thunk<&EnableWindow>::invoke},
    {"user32.dll", "LockWindowUpdate", 1, &api::Thunk<&LockWindowUpdate>::invoke},
    {"user32.dll", "SetDlgItemTextA", 3, &api::Thunk<&SetDlgItemTextA>::invoke},
    {"user32.dll", "MoveWindow", 6, &api::Thunk<&MoveWindow>::invoke},
    {"user32.dll", "IsDlgButtonChecked", 2, &api::Thunk<&IsDlgButtonChecked>::invoke},
    {"user32.dll", "CheckRadioButton", 4, &api::Thunk<&CheckRadioButton>::invoke},
    {"user32.dll", "GetWindowTextA", 3, &api::Thunk<&GetWindowTextA>::invoke},
    {"user32.dll", "GetWindowTextLengthA", 1, &api::Thunk<&GetWindowTextLengthA>::invoke},
    {"user32.dll", "GetDlgCtrlID", 1, &api::Thunk<&GetDlgCtrlID>::invoke},
    {"user32.dll", "SetPropA", 3, &api::Thunk<&SetPropA>::invoke},
    {"user32.dll", "GetPropA", 2, &api::Thunk<&GetPropA>::invoke},
    {"user32.dll", "RemovePropA", 2, &api::Thunk<&RemovePropA>::invoke},
    {"user32.dll", "ScreenToClient", 2, &api::Thunk<&ScreenToClient>::invoke},
    {"user32.dll", "MessageBeep", 1, &api::Thunk<&MessageBeep>::invoke},
    {"user32.dll", "DrawIcon", 4, &api::Thunk<&DrawIcon>::invoke},
    {"user32.dll", "DrawIconEx", 9, &api::Thunk<&DrawIconEx>::invoke},
    {"user32.dll", "ShowCaret", 1, &api::Thunk<&ShowCaret>::invoke},
    {"user32.dll", "HideCaret", 1, &api::Thunk<&HideCaret>::invoke},
    {"user32.dll", "GrayStringA", 9, &api::Thunk<&GrayStringA>::invoke},
    {"user32.dll", "DestroyMenu", 1, &api::Thunk<&DestroyMenu>::invoke},
    {"user32.dll", "SetMenu", 2, &api::Thunk<&SetMenu>::invoke},
    {"user32.dll", "GetMenu", 1, &api::Thunk<&GetMenu>::invoke},
    {"user32.dll", "LoadMenuA", 2, &api::Thunk<&LoadMenuA>::invoke},
    {"user32.dll", "CreateMenu", 0, &api::Thunk<&CreateMenu>::invoke},
    {"user32.dll", "CreatePopupMenu", 0, &api::Thunk<&CreatePopupMenu>::invoke},
    {"user32.dll", "AppendMenuW", 4, &api::Thunk<&AppendMenuW>::invoke},
    {"user32.dll", "LoadMenuW", 2, &api::Thunk<&LoadMenuW>::invoke},
    {"user32.dll", "AppendMenuA", 4, &api::Thunk<&AppendMenuA>::invoke},
    {"user32.dll", "InsertMenuItemA", 4, &api::Thunk<&InsertMenuItemA>::invoke},
    {"user32.dll", "CheckMenuItem", 3, &api::Thunk<&CheckMenuItem>::invoke},
    {"user32.dll", "EnableMenuItem", 3, &api::Thunk<&EnableMenuItem>::invoke},
    {"user32.dll", "GetClassInfoA", 3, &api::Thunk<&GetClassInfoA>::invoke},
    {"user32.dll", "GetClassInfoExA", 3, &api::Thunk<&GetClassInfoExA>::invoke},
    {"user32.dll", "SetCapture", 1, &api::Thunk<&SetCapture>::invoke},
    {"user32.dll", "GetCapture", 0, &api::Thunk<&GetCapture>::invoke},
    {"user32.dll", "ReleaseCapture", 0, &api::Thunk<&ReleaseCapture>::invoke},
    {"user32.dll", "IsChild", 2, &api::Thunk<&IsChild>::invoke},
    {"user32.dll", "FindWindowA", 2, &api::Thunk<&FindWindowA>::invoke},
    {"user32.dll", "FindWindowExA", 4, &api::Thunk<&FindWindowExA>::invoke},
    {"user32.dll", "FindWindowExW", 4, &api::Thunk<&FindWindowExW>::invoke},
    {"user32.dll", "GetClassNameA", 3, &api::Thunk<&GetClassNameA>::invoke},
    {"user32.dll", "GetClassNameW", 3, &api::Thunk<&GetClassNameW>::invoke},
    {"user32.dll", "FindWindowW", 2, &api::Thunk<&FindWindowW>::invoke},
    {"user32.dll", "IsDialogMessageA", 2, &api::Thunk<&IsDialogMessageA>::invoke},
    {"user32.dll", "IsDialogMessageW", 2, &api::Thunk<&IsDialogMessageW>::invoke},
    {"user32.dll", "CallNextHookEx", 4, &api::Thunk<&CallNextHookEx>::invoke},
    {"user32.dll", "CallWindowProcA", 5, &api::Thunk<&CallWindowProcA>::invoke},
    {"user32.dll", "CheckDlgButton", 3, &api::Thunk<&CheckDlgButton>::invoke},
    {"user32.dll", "ClipCursor", 1, &api::Thunk<&ClipCursor>::invoke},
    {"user32.dll", "MapWindowPoints", 4, &api::Thunk<&MapWindowPoints>::invoke},
    {"user32.dll", "SetCursorPos", 2, &api::Thunk<&SetCursorPos>::invoke},
    {"user32.dll", "SetWindowsHookExA", 4, &api::Thunk<&SetWindowsHookExA>::invoke},
    {"user32.dll", "UnhookWindowsHookEx", 1, &api::Thunk<&UnhookWindowsHookEx>::invoke},
    {"user32.dll", "ValidateRect", 2, &api::Thunk<&ValidateRect>::invoke},
    {"user32.dll", "GetInputState", 0, &api::Thunk<&GetInputState>::invoke},
    {"user32.dll", "GetMessageTime", 0, &api::Thunk<&GetMessageTime>::invoke},
    {"user32.dll", "GetMessagePos", 0, &api::Thunk<&GetMessagePos>::invoke},
    {"user32.dll", "GetClassLongA", 2, &api::Thunk<&GetClassLongA>::invoke},
    {"user32.dll", "SetClassLongA", 3, &api::Thunk<&SetClassLongA>::invoke},
    {"user32.dll", "GetClassLongW", 2, &api::Thunk<&GetClassLongA>::invoke},
    {"user32.dll", "SetClassLongW", 3, &api::Thunk<&SetClassLongA>::invoke},
    {"user32.dll", "GetForegroundWindow", 0, &api::Thunk<&GetForegroundWindow>::invoke},
    {"user32.dll", "GetKeyboardState", 1, &api::Thunk<&GetKeyboardState>::invoke},
    {"user32.dll", "SetKeyboardState", 1, &api::Thunk<&SetKeyboardState>::invoke},
    {"user32.dll", "keybd_event", 4, &api::Thunk<&KeybdEvent>::invoke},
    {"user32.dll", "mouse_event", 5, &api::Thunk<&MouseEvent>::invoke},
    {"user32.dll", "RegisterWindowMessageA", 1, &api::Thunk<&RegisterWindowMessageA>::invoke},
    {"user32.dll", "RegisterWindowMessageW", 1, &api::Thunk<&RegisterWindowMessageW>::invoke},
    {"user32.dll", "IsIconic", 1, &api::Thunk<&IsIconic>::invoke},
    {"user32.dll", "GetSystemMenu", 2, &api::Thunk<&GetSystemMenu>::invoke},
    {"user32.dll", "ToAscii", 5, &api::Thunk<&ToAscii>::invoke},
    {"user32.dll", "ToAsciiEx", 6, &api::Thunk<&ToAsciiEx>::invoke},
    {"user32.dll", "WindowFromPoint", 2, &api::Thunk<&WindowFromPoint>::invoke},
    {"user32.dll", "CharUpperA", 1, &api::Thunk<&CharUpperA>::invoke},
    {"user32.dll", "CharToOemA", 2, &api::Thunk<&CharToOemA>::invoke},
    {"user32.dll", "CharLowerA", 1, &api::Thunk<&CharLowerA>::invoke},
    {"user32.dll", "CharUpperBuffA", 2, &api::Thunk<&CharUpperBuffA>::invoke},
    {"user32.dll", "CharLowerBuffA", 2, &api::Thunk<&CharLowerBuffA>::invoke},
    {"user32.dll", "TranslateAcceleratorA", 3, &api::Thunk<&TranslateAcceleratorA>::invoke},
    {"user32.dll", "ReuseDDElParam", 5, &api::Thunk<&ReuseDDElParam>::invoke},
    {"user32.dll", "UnpackDDElParam", 4, &api::Thunk<&UnpackDDElParam>::invoke},
    {"user32.dll", "PackDDElParam", 3, &api::Thunk<&PackDDElParam>::invoke},
    {"user32.dll", "DdeInitializeA", 4, &api::Thunk<&DdeInitializeA>::invoke},
    {"user32.dll", "DdeUninitialize", 1, &api::Thunk<&DdeUninitialize>::invoke},
    {"user32.dll", "DdeCreateStringHandleA", 3, &api::Thunk<&DdeCreateStringHandleA>::invoke},
    {"user32.dll", "DdeConnect", 4, &api::Thunk<&DdeConnect>::invoke},
    {"user32.dll", "DdeDisconnect", 1, &api::Thunk<&DdeDisconnect>::invoke},
    {"user32.dll", "DdeClientTransaction", 8, &api::Thunk<&DdeClientTransaction>::invoke},
    {"user32.dll", "DdeNameService", 4, &api::Thunk<&DdeNameService>::invoke},
    {"user32.dll", "DdePostAdvise", 3, &api::Thunk<&DdePostAdvise>::invoke},
    {"user32.dll", "DdeCreateDataHandle", 7, &api::Thunk<&DdeCreateDataHandle>::invoke},
    {"user32.dll", "DdeAddData", 4, &api::Thunk<&DdeAddData>::invoke},
    {"user32.dll", "DdeGetData", 4, &api::Thunk<&DdeGetData>::invoke},
    {"user32.dll", "DdeAccessData", 2, &api::Thunk<&DdeAccessData>::invoke},
    {"user32.dll", "DdeUnaccessData", 1, &api::Thunk<&DdeUnaccessData>::invoke},
    {"user32.dll", "DdeFreeDataHandle", 1, &api::Thunk<&DdeFreeDataHandle>::invoke},
    {"user32.dll", "DdeGetLastError", 1, &api::Thunk<&DdeGetLastError>::invoke},
    {"user32.dll", "DdeQueryStringA", 5, &api::Thunk<&DdeQueryStringA>::invoke},
    {"user32.dll", "DdeFreeStringHandle", 2, &api::Thunk<&DdeFreeStringHandle>::invoke},
    {"user32.dll", "DdeKeepStringHandle", 2, &api::Thunk<&DdeKeepStringHandle>::invoke},
    {"user32.dll", "DdeCmpStringHandles", 2, &api::Thunk<&DdeCmpStringHandles>::invoke},
    {"user32.dll", "GetMenuCheckMarkDimensions", 0, &api::Thunk<&GetMenuCheckMarkDimensions>::invoke},
    {"user32.dll", "BeginDeferWindowPos", 1, &api::Thunk<&BeginDeferWindowPos>::invoke},
    {"user32.dll", "DeferWindowPos", 8, &api::Thunk<&DeferWindowPos>::invoke},
    {"user32.dll", "EndDeferWindowPos", 1, &api::Thunk<&EndDeferWindowPos>::invoke},
    {"user32.dll", "ScrollWindow", 5, &api::Thunk<&ScrollWindow>::invoke},
    {"user32.dll", "ShowScrollBar", 3, &api::Thunk<&ShowScrollBar>::invoke},
    {"user32.dll", "EnableScrollBar", 3, &api::Thunk<&EnableScrollBar>::invoke},
    {"user32.dll", "SetScrollRange", 5, &api::Thunk<&SetScrollRange>::invoke},
    {"user32.dll", "SetScrollPos", 4, &api::Thunk<&SetScrollPos>::invoke},
    {"user32.dll", "GetScrollPos", 2, &api::Thunk<&GetScrollPos>::invoke},
    {"user32.dll", "SetScrollInfo", 4, &api::Thunk<&SetScrollInfo>::invoke},
    {"user32.dll", "GetMenuItemCount", 1, &api::Thunk<&GetMenuItemCount>::invoke},
    {"user32.dll", "GetMenuItemID", 2, &api::Thunk<&GetMenuItemID>::invoke},
    {"user32.dll", "GetMenuState", 3, &api::Thunk<&GetMenuState>::invoke},
    {"user32.dll", "SetMenuItemBitmaps", 5, &api::Thunk<&SetMenuItemBitmaps>::invoke},
    {"user32.dll", "UnregisterClassA", 2, &api::Thunk<&UnregisterClassA>::invoke},
    {"user32.dll", "GetNextDlgTabItem", 3, &api::Thunk<&GetNextDlgTabItem>::invoke},
    {"user32.dll", "IsWindowEnabled", 1, &api::Thunk<&IsWindowEnabled>::invoke},
    {"user32.dll", "ExcludeUpdateRgn", 2, &api::Thunk<&ExcludeUpdateRgn>::invoke},
    {"user32.dll", "DrawFocusRect", 2, &api::Thunk<&DrawFocusRect>::invoke},
    {"user32.dll", "GetKeyNameTextA", 3, &api::Thunk<&GetKeyNameTextA>::invoke},
    {"user32.dll", "GetKeyNameTextW", 3, &api::Thunk<&GetKeyNameTextW>::invoke},
    {"user32.dll", "DlgDirListA", 5, &api::Thunk<&DlgDirListA>::invoke},
    {"user32.dll", "SetForegroundWindow", 1, &api::Thunk<&SetForegroundWindow>::invoke},
    {"user32.dll", "DestroyWindow", 1, &api::Thunk<&DestroyWindow>::invoke},
    {"user32.dll", "LoadStringA", 4, &api::Thunk<&LoadStringA>::invoke},
    {"user32.dll", "LoadStringW", 4, &api::Thunk<&LoadStringW>::invoke},
    {"user32.dll", "DialogBoxParamA", 5, &api::Thunk<&DialogBoxParamA>::invoke},
    {"user32.dll", "CreateDialogParamA", 5, &api::Thunk<&CreateDialogParamA>::invoke},
    {"user32.dll", "SetWindowTextA", 2, &api::Thunk<&SetWindowTextA>::invoke},
    {"user32.dll", "ExitWindowsEx", 2, &api::Thunk<&ExitWindowsEx>::invoke},
    {"user32.dll", "EndDialog", 2, &api::Thunk<&EndDialog>::invoke},
    {"user32.dll", "DefDlgProcA", 4, &api::Thunk<&DefDlgProcA>::invoke},
    {"user32.dll", "SendDlgItemMessageA", 5, &api::Thunk<&SendDlgItemMessageA>::invoke},
    {"user32.dll", "SendDlgItemMessageW", 5, &api::Thunk<&SendDlgItemMessageW>::invoke},
    {"user32.dll", "AppendMenuA", 4, &api::Thunk<&AppendMenuA>::invoke},
    {"user32.dll", "BringWindowToTop", 1, &api::Thunk<&BringWindowToTop>::invoke},
    {"user32.dll", "CharUpperBuffA", 2, &api::Thunk<&CharUpperBuffA>::invoke},
    {"user32.dll", "DeleteMenu", 3, &api::Thunk<&DeleteMenu>::invoke},
    {"user32.dll", "DrawMenuBar", 1, &api::Thunk<&DrawMenuBar>::invoke},
    {"user32.dll", "GetLastActivePopup", 1, &api::Thunk<&GetLastActivePopup>::invoke},
    {"user32.dll", "GetSubMenu", 2, &api::Thunk<&GetSubMenu>::invoke},
    {"user32.dll", "InsertMenuItemA", 4, &api::Thunk<&InsertMenuItemA>::invoke},
    {"user32.dll", "LoadMenuIndirectA", 1, &api::Thunk<&LoadMenuIndirectA>::invoke},
    {"user32.dll", "ModifyMenuA", 5, &api::Thunk<&ModifyMenuA>::invoke},
    {"user32.dll", "RemoveMenu", 3, &api::Thunk<&RemoveMenu>::invoke},
    {"user32.dll", "WinHelpA", 4, &api::Thunk<&WinHelpA>::invoke},
    {"user32.dll", "WinHelpW", 4, &api::Thunk<&WinHelpW>::invoke},
    {"user32.dll", "SetDlgItemInt", 4, &api::Thunk<&SetDlgItemInt>::invoke},
    {"user32.dll", "GetDlgItemInt", 4, &api::Thunk<&GetDlgItemInt>::invoke},
    {"user32.dll", "GetWindowTextLengthW", 1, &api::Thunk<&GetWindowTextLengthW>::invoke},
    {"user32.dll", "GetClipCursor", 1, &api::Thunk<&GetClipCursor>::invoke},
    {"user32.dll", "SetParent", 2, &api::Thunk<&SetParent>::invoke},
    {"user32.dll", "CreateIconFromResource", 4, &api::Thunk<&CreateIconFromResource>::invoke},
    {"user32.dll", "GetQueueStatus", 1, &api::Thunk<&GetQueueStatus>::invoke},
    {"user32.dll", "FlashWindowEx", 1, &api::Thunk<&FlashWindowEx>::invoke},
    {"user32.dll", "SetLayeredWindowAttributes", 4, &api::Thunk<&SetLayeredWindowAttributes>::invoke},
    {"user32.dll", "AttachThreadInput", 3, &api::Thunk<&AttachThreadInput>::invoke},
    {"user32.dll", "EnumDisplayDevicesW", 4, &api::Thunk<&EnumDisplayDevicesW>::invoke},
    {"user32.dll", "GetDoubleClickTime", 0, &api::Thunk<&GetDoubleClickTime>::invoke},
    {"user32.dll", "RemovePropW", 2, &api::Thunk<&RemovePropW>::invoke},
    {"user32.dll", "TrackMouseEvent", 1, &api::Thunk<&TrackMouseEvent>::invoke},
    {"user32.dll", "SetWindowRgn", 3, &api::Thunk<&SetWindowRgn>::invoke},
    {"user32.dll", "RegisterRawInputDevices", 3, &api::Thunk<&RegisterRawInputDevices>::invoke},
    {"user32.dll", "GetRawInputData", 5, &api::Thunk<&GetRawInputData>::invoke},
    {"user32.dll", "ToUnicode", 6, &api::Thunk<&ToUnicode>::invoke},
    {"user32.dll", "ToUnicodeEx", 7, &api::Thunk<&ToUnicodeEx>::invoke},
    {"user32.dll", "MonitorFromWindow", 2, &api::Thunk<&MonitorFromWindow>::invoke},
    {"user32.dll", "DestroyIcon", 1, &api::Thunk<&DestroyIcon>::invoke},
    {"user32.dll", "GetIconInfo", 2, &api::Thunk<&GetIconInfo>::invoke},
    {"user32.dll", "GetPropW", 2, &api::Thunk<&GetPropW>::invoke},
    {"user32.dll", "IsZoomed", 1, &api::Thunk<&IsZoomed>::invoke},
    {"user32.dll", "GetClassInfoExW", 3, &api::Thunk<&GetClassInfoExW>::invoke},
    {"user32.dll", "GetMessageExtraInfo", 0, &api::Thunk<&GetMessageExtraInfo>::invoke},
    {"user32.dll", "MsgWaitForMultipleObjectsEx", 5, &api::Thunk<&MsgWaitForMultipleObjectsEx>::invoke},
    {"user32.dll", "EnumDisplaySettingsExW", 4, &api::Thunk<&EnumDisplaySettingsExW>::invoke},
    {"user32.dll", "EnumDisplaySettingsExA", 4, &api::Thunk<&EnumDisplaySettingsExA>::invoke},
    {"user32.dll", "UpdateLayeredWindow", 9, &api::Thunk<&UpdateLayeredWindow>::invoke},
    {"user32.dll", "UpdateLayeredWindowIndirect", 2, &api::Thunk<&UpdateLayeredWindowIndirect>::invoke},
    {"user32.dll", "GetUpdateRgn", 3, &api::Thunk<&GetUpdateRgn>::invoke},
    {"user32.dll", "SendNotifyMessageA", 4, &api::Thunk<&SendNotifyMessageA>::invoke},
    {"user32.dll", "SendNotifyMessageW", 4, &api::Thunk<&SendNotifyMessageW>::invoke},
    {"user32.dll", "SendMessageCallbackA", 6, &api::Thunk<&SendMessageCallbackA>::invoke},
    {"user32.dll", "SendMessageCallbackW", 6, &api::Thunk<&SendMessageCallbackW>::invoke},
    {"user32.dll", "ReplyMessage", 1, &api::Thunk<&ReplyMessage>::invoke},
    {"user32.dll", "CreateDesktopA", 6, &api::Thunk<&CreateDesktopA>::invoke},
    {"user32.dll", "CreateDesktopW", 6, &api::Thunk<&CreateDesktopW>::invoke},
    {"user32.dll", "OpenDesktopA", 4, &api::Thunk<&OpenDesktopA>::invoke},
    {"user32.dll", "OpenDesktopW", 4, &api::Thunk<&OpenDesktopW>::invoke},
    {"user32.dll", "OpenInputDesktop", 3, &api::Thunk<&OpenInputDesktop>::invoke},
    {"user32.dll", "CloseDesktop", 1, &api::Thunk<&CloseDesktop>::invoke},
    {"user32.dll", "GetUserObjectInformationA", 5, &api::Thunk<&GetUserObjectInformationA>::invoke},
    {"user32.dll", "GetUserObjectInformationW", 5, &api::Thunk<&GetUserObjectInformationW>::invoke},
    {"user32.dll", "SwitchDesktop", 1, &api::Thunk<&SwitchDesktop>::invoke},
    {"user32.dll", "GetThreadDesktop", 1, &api::Thunk<&GetThreadDesktop>::invoke},
    {"user32.dll", "GetProcessWindowStation", 0, &api::Thunk<&GetProcessWindowStation>::invoke},
    {"user32.dll", "SetThreadDesktop", 1, &api::Thunk<&SetThreadDesktop>::invoke},
    {"user32.dll", "GetShellWindow", 0, &api::Thunk<&GetShellWindow>::invoke},
    {"user32.dll", "SetShellWindow", 1, &api::Thunk<&SetShellWindow>::invoke},
    {"user32.dll", "SetShellWindowEx", 2, &api::Thunk<&SetShellWindowEx>::invoke},
    {"user32.dll", "InSendMessageEx", 1, &api::Thunk<&InSendMessageEx>::invoke},
    {"user32.dll", "GetWindowRgn", 2, &api::Thunk<&GetWindowRgn>::invoke},
    {"user32.dll", "GetClassInfoW", 3, &api::Thunk<&GetClassInfoW>::invoke},
    {"user32.dll", "SendMessageTimeoutA", 7, &api::Thunk<&SendMessageTimeoutA>::invoke},
    {"user32.dll", "SendMessageTimeoutW", 7, &api::Thunk<&SendMessageTimeoutA>::invoke},
    {"user32.dll", "EnumChildWindows", 3, &api::Thunk<&EnumChildWindows>::invoke},
    {"user32.dll", "LoadCursorFromFileA", 1, &api::Thunk<&LoadCursorFromFileA>::invoke},
    {"user32.dll", "PrivateExtractIconsA", 8, &api::Thunk<&PrivateExtractIconsA>::invoke},
    {"user32.dll", "CopyImage", 5, &api::Thunk<&CopyImage>::invoke},
    {"user32.dll", "CopyIcon", 1, &api::Thunk<&CopyIcon>::invoke},
    {"user32.dll", "CreateCursor", 7, &api::Thunk<&CreateCursor>::invoke},
    {"user32.dll", "CreateIcon", 7, &api::Thunk<&CreateIcon>::invoke},
    {"user32.dll", "GetWindowInfo", 2, &api::Thunk<&GetWindowInfo>::invoke},
    {"user32.dll", "GetCaretBlinkTime", 0, &api::Thunk<&GetCaretBlinkTime>::invoke},
    {"user32.dll", "GetMonitorInfoA", 2, &api::Thunk<&GetMonitorInfoA>::invoke},
    {"user32.dll", "UnionRect", 3, &api::Thunk<&UnionRect>::invoke},
    {"user32.dll", "SubtractRect", 3, &api::Thunk<&SubtractRect>::invoke},
    {"user32.dll", "ScrollWindowEx", 8, &api::Thunk<&ScrollWindowEx>::invoke},
    {"user32.dll", "GetScrollBarInfo", 3, &api::Thunk<&GetScrollBarInfo>::invoke},
    {"user32.dll", "DefDlgProcW", 4, &api::Thunk<&DefDlgProcW>::invoke},
    {"user32.dll", "SetCaretPos", 2, &api::Thunk<&SetCaretPos>::invoke},
    {"user32.dll", "DestroyCaret", 0, &api::Thunk<&DestroyCaret>::invoke},
    {"user32.dll", "GetGUIThreadInfo", 2, &api::Thunk<&GetGUIThreadInfo>::invoke},
    {"user32.dll", "ScrollDC", 7, &api::Thunk<&ScrollDC>::invoke},
    {"user32.dll", "GrayStringW", 9, &api::Thunk<&GrayStringW>::invoke},
    {"user32.dll", "InvertRect", 2, &api::Thunk<&InvertRect>::invoke},
    {"user32.dll", "PaintDesktop", 1, &api::Thunk<&PaintDesktop>::invoke},
    {"user32.dll", "DrawStateW", 10, &api::Thunk<&DrawStateW>::invoke},
    {"user32.dll", "DrawTextExW", 6, &api::Thunk<&DrawTextExW>::invoke},
    {"user32.dll", "DrawTextExA", 6, &api::Thunk<&DrawTextExA>::invoke},
    {"user32.dll", "DrawCaption", 4, &api::Thunk<&DrawCaption>::invoke},
    {"user32.dll", "DrawEdge", 4, &api::Thunk<&DrawEdge>::invoke},
    {"user32.dll", "DrawStateA", 10, &api::Thunk<&DrawStateA>::invoke},
    {"user32.dll", "DrawFrameControl", 4, &api::Thunk<&DrawFrameControl>::invoke},
    {"user32.dll", "WindowFromDC", 1, &api::Thunk<&WindowFromDC>::invoke},
    {"user32.dll", "EnumThreadWindows", 3, &api::Thunk<&EnumThreadWindows>::invoke},
    {"user32.dll", "GetAncestor", 2, &api::Thunk<&GetAncestor>::invoke},
    {"user32.dll", "GetCaretPos", 1, &api::Thunk<&GetCaretPos>::invoke},
    {"user32.dll", "CreateCaret", 4, &api::Thunk<&CreateCaret>::invoke},
    {"user32.dll", "OpenClipboard", 1, &api::Thunk<&OpenClipboard>::invoke},
    {"user32.dll", "CloseClipboard", 0, &api::Thunk<&CloseClipboard>::invoke},
    {"user32.dll", "PostThreadMessageW", 4, &api::Thunk<&PostThreadMessageW>::invoke},
    {"user32.dll", "GetClipboardSequenceNumber", 0, &api::Thunk<&GetClipboardSequenceNumber>::invoke},
    {"user32.dll", "SetClipboardData", 2, &api::Thunk<&SetClipboardData>::invoke},
    {"user32.dll", "GetClipboardData", 1, &api::Thunk<&GetClipboardData>::invoke},
    {"user32.dll", "RegisterClipboardFormatW", 1, &api::Thunk<&RegisterClipboardFormatW>::invoke},
    {"user32.dll", "RegisterClipboardFormatA", 1, &api::Thunk<&RegisterClipboardFormatA>::invoke},
    {"user32.dll", "EnumClipboardFormats", 1, &api::Thunk<&EnumClipboardFormats>::invoke},
    {"user32.dll", "SetMenuItemInfoW", 4, &api::Thunk<&SetMenuItemInfoW>::invoke},
    {"user32.dll", "SetMenuItemInfoA", 4, &api::Thunk<&SetMenuItemInfoA>::invoke},
    {"user32.dll", "GetMenuItemInfoW", 4, &api::Thunk<&GetMenuItemInfoW>::invoke},
    {"user32.dll", "GetMenuItemInfoA", 4, &api::Thunk<&GetMenuItemInfoA>::invoke},
    {"user32.dll", "InsertMenuItemW", 4, &api::Thunk<&InsertMenuItemW>::invoke},
    {"user32.dll", "ModifyMenuW", 5, &api::Thunk<&ModifyMenuW>::invoke},
    {"user32.dll", "GetMenuInfo", 2, &api::Thunk<&GetMenuInfo>::invoke},
    {"user32.dll", "SetMenuInfo", 2, &api::Thunk<&SetMenuInfo>::invoke},
    {"user32.dll", "CheckMenuRadioItem", 5, &api::Thunk<&CheckMenuRadioItem>::invoke},
    {"user32.dll", "HiliteMenuItem", 4, &api::Thunk<&HiliteMenuItem>::invoke},
    {"user32.dll", "GetComboBoxInfo", 2, &api::Thunk<&GetComboBoxInfo>::invoke},
    {"user32.dll", "InsertMenuW", 5, &api::Thunk<&InsertMenuW>::invoke},
    {"user32.dll", "InsertMenuA", 5, &api::Thunk<&InsertMenuA>::invoke},
    {"user32.dll", "GetWindowTextW", 3, &api::Thunk<&GetWindowTextW>::invoke},
    {"user32.dll", "SetPropW", 3, &api::Thunk<&SetPropW>::invoke},
    {"user32.dll", "EmptyClipboard", 0, &api::Thunk<&EmptyClipboard>::invoke},
    {"user32.dll", "GetClipboardOwner", 0, &api::Thunk<&GetClipboardOwner>::invoke},
    {"user32.dll", "GetOpenClipboardWindow", 0, &api::Thunk<&GetOpenClipboardWindow>::invoke},
    {"user32.dll", "GetClipboardViewer", 0, &api::Thunk<&GetClipboardViewer>::invoke},
    {"user32.dll", "SetClipboardViewer", 1, &api::Thunk<&SetClipboardViewer>::invoke},
    {"user32.dll", "ChangeClipboardChain", 2, &api::Thunk<&ChangeClipboardChain>::invoke},
    {"user32.dll", "UnregisterDeviceNotification", 1, &api::Thunk<&UnregisterDeviceNotification>::invoke},
    {"user32.dll", "RegisterDeviceNotificationW", 3, &api::Thunk<&RegisterDeviceNotificationW>::invoke},
    {"user32.dll", "RegisterDeviceNotificationA", 3, &api::Thunk<&RegisterDeviceNotificationA>::invoke},
    {"user32.dll", "IsClipboardFormatAvailable", 1, &api::Thunk<&IsClipboardFormatAvailable>::invoke},
    {"user32.dll", "GetRawInputDeviceList", 3, &api::Thunk<&GetRawInputDeviceList>::invoke},
    {"user32.dll", "GetRawInputBuffer", 3, &api::Thunk<&GetRawInputBuffer>::invoke},
    {"user32.dll", "GetRawInputDeviceInfoA", 4, &api::Thunk<&GetRawInputDeviceInfoA>::invoke},
    {"user32.dll", "DefRawInputProc", 3, &api::Thunk<&DefRawInputProc>::invoke},
    {"user32.dll", "DisableProcessWindowsGhosting", 0, &api::Thunk<&DisableProcessWindowsGhosting>::invoke},
    {"user32.dll", "LoadCursorFromFileW", 1, &api::Thunk<&LoadCursorFromFileW>::invoke},
    {"user32.dll", "PrivateExtractIconsW", 8, &api::Thunk<&PrivateExtractIconsW>::invoke},
    {"user32.dll", "DialogBoxIndirectParamW", 5, &api::Thunk<&DialogBoxIndirectParamW>::invoke},
    {"user32.dll", "CreateIconFromResourceEx", 7, &api::Thunk<&CreateIconFromResourceEx>::invoke},
    {"user32.dll", "GetClipboardFormatNameA", 3, &api::Thunk<&GetClipboardFormatNameA>::invoke},
    {"user32.dll", "TrackPopupMenu", 7, &api::Thunk<&TrackPopupMenu>::invoke},
    {"user32.dll", "TrackPopupMenuEx", 6, &api::Thunk<&TrackPopupMenuEx>::invoke},
    {"user32.dll", "EndMenu", 0, &api::Thunk<&EndMenu>::invoke},
    {"user32.dll", "IsMenu", 1, &api::Thunk<&IsMenu>::invoke},
    {"user32.dll", "InSendMessage", 0, &api::Thunk<&InSendMessage>::invoke},
    {"user32.dll", "InvalidateRgn", 3, &api::Thunk<&InvalidateRgn>::invoke},
    {"user32.dll", "DialogBoxIndirectParamA", 5, &api::Thunk<&DialogBoxIndirectParamA>::invoke},
    {"user32.dll", "GetDlgItemTextA", 4, &api::Thunk<&GetDlgItemTextA>::invoke},
    {"user32.dll", "GetKeyState", 1, &api::Thunk<&GetKeyState>::invoke},
    {"user32.dll", "SetWindowWord", 3, &api::Thunk<&SetWindowWord>::invoke},
    {"user32.dll", "CallWindowProcW", 5, &api::Thunk<&CallWindowProcW>::invoke},
    {"user32.dll", "IsWindowUnicode", 1, &api::Thunk<&IsWindowUnicode>::invoke},
    {"user32.dll", "IsWindowVisible", 1, &api::Thunk<&IsWindowVisible>::invoke},
    {"user32.dll", "SetProcessDPIAware", 0, &api::Thunk<&SetProcessDPIAware>::invoke},
    {"user32.dll", "MonitorFromPoint", 3, &api::Thunk<&MonitorFromPoint>::invoke},
    {"user32.dll", "MonitorFromRect", 2, &api::Thunk<&MonitorFromRect>::invoke},
    {"user32.dll", "GetMonitorInfoW", 2, &api::Thunk<&GetMonitorInfoW>::invoke},
    {"user32.dll", "EnumDisplayMonitors", 4, &api::Thunk<&EnumDisplayMonitors>::invoke},
    {"user32.dll", "EnumDisplayDevicesA", 4, &api::Thunk<&EnumDisplayDevicesA>::invoke},
    {"user32.dll", "EnumDisplaySettingsA", 3, &api::Thunk<&EnumDisplaySettingsA>::invoke},
    {"user32.dll", "EnumDisplaySettingsW", 3, &api::Thunk<&EnumDisplaySettingsW>::invoke},
    {"user32.dll", "ChangeDisplaySettingsA", 2, &api::Thunk<&ChangeDisplaySettingsA>::invoke},
    {"user32.dll", "ChangeDisplaySettingsW", 2, &api::Thunk<&ChangeDisplaySettingsW>::invoke},
    {"user32.dll", "ChangeDisplaySettingsExA", 5, &api::Thunk<&ChangeDisplaySettingsExA>::invoke},
    {"user32.dll", "ChangeDisplaySettingsExW", 5, &api::Thunk<&ChangeDisplaySettingsExW>::invoke},
    {"user32.dll", "GetDCEx", 3, &api::Thunk<&GetDCEx>::invoke},
    {"user32.dll", "CreateIconIndirect", 1, &api::Thunk<&CreateIconIndirect>::invoke},
    {"user32.dll", "DestroyCursor", 1, &api::Thunk<&DestroyCursor>::invoke},
    {"user32.dll", "GetDisplayConfigBufferSizes", 3, &api::Thunk<&GetDisplayConfigBufferSizes>::invoke},
    {"user32.dll", "QueryDisplayConfig", 6, &api::Thunk<&QueryDisplayConfig>::invoke},
    {"user32.dll", "DisplayConfigGetDeviceInfo", 1, &api::Thunk<&DisplayConfigGetDeviceInfo>::invoke},
    {"user32.dll", "LoadImageA", 6, &api::Thunk<&LoadImageA>::invoke},
    {"user32.dll", "GetCursor", 0, &api::Thunk<&GetCursor>::invoke},
    {"user32.dll", "GetScrollInfo", 3, &api::Thunk<&GetScrollInfo>::invoke},
    {"user32.dll", "DestroyAcceleratorTable", 1, &api::Thunk<&DestroyAcceleratorTable>::invoke},
    {"user32.dll", "GetNextDlgGroupItem", 3, &api::Thunk<&GetNextDlgGroupItem>::invoke},
    {"user32.dll", "CallMsgFilterA", 2, &api::Thunk<&CallMsgFilterA>::invoke},
    {"user32.dll", "CallMsgFilterW", 2, &api::Thunk<&CallMsgFilterW>::invoke},
    {"user32.dll", "CopyAcceleratorTableA", 3, &api::Thunk<&CopyAcceleratorTableA>::invoke},
    {"user32.dll", "CreateAcceleratorTableA", 2, &api::Thunk<&CreateAcceleratorTableA>::invoke},
    {"user32.dll", "CharPrevA", 2, &api::Thunk<&CharPrevA>::invoke},
    {"user32.dll", "CharPrevExA", 4, &api::Thunk<&CharPrevExA>::invoke},
    {"user32.dll", "BroadcastSystemMessageA", 5, &api::Thunk<&BroadcastSystemMessageA>::invoke},
    {"user32.dll", "BroadcastSystemMessageW", 5, &api::Thunk<&BroadcastSystemMessageW>::invoke},
    {"user32.dll", "BroadcastSystemMessageExA", 6, &api::Thunk<&BroadcastSystemMessageExA>::invoke},
    {"user32.dll", "BroadcastSystemMessageExW", 6, &api::Thunk<&BroadcastSystemMessageExW>::invoke},
    {"user32.dll", "GetClipboardFormatNameW", 3, &api::Thunk<&GetClipboardFormatNameW>::invoke},
    {"user32.dll", "CopyAcceleratorTableW", 3, &api::Thunk<&CopyAcceleratorTableW>::invoke},
    {"user32.dll", "GetMenuDefaultItem", 3, &api::Thunk<&GetMenuDefaultItem>::invoke},
    {"user32.dll", "GetDpiForMonitorInternal", 4, &api::Thunk<&GetDpiForMonitorInternal>::invoke},
    {"user32.dll", "GetProcessDpiAwarenessInternal", 2, &api::Thunk<&GetProcessDpiAwarenessInternal>::invoke},
    {"user32.dll", "SetProcessDpiAwarenessInternal", 1, &api::Thunk<&SetProcessDpiAwarenessInternal>::invoke},
};
extern "C" const size_t user32_api_count = sizeof user32_apis / sizeof user32_apis[0];
static_assert(api::Thunk<&GetKeyboardLayout>::nargs == 1, "GetKeyboardLayout argument count");
static_assert(api::Thunk<&GetKeyboardLayoutList>::nargs == 2, "GetKeyboardLayoutList argument count");
static_assert(api::Thunk<&ActivateKeyboardLayout>::nargs == 2, "ActivateKeyboardLayout argument count");
static_assert(api::Thunk<&LoadKeyboardLayoutA>::nargs == 2, "LoadKeyboardLayoutA argument count");
static_assert(api::Thunk<&LoadKeyboardLayoutA>::nargs == 2, "LoadKeyboardLayoutW argument count");
static_assert(api::Thunk<&GetKeyboardType>::nargs == 1, "GetKeyboardType argument count");
static_assert(api::Thunk<&GetKeyboardLayoutNameA>::nargs == 1, "GetKeyboardLayoutNameA argument count");
static_assert(api::Thunk<&GetKeyboardLayoutNameW>::nargs == 1, "GetKeyboardLayoutNameW argument count");
static_assert(api::Thunk<&MapVirtualKeyA>::nargs == 2, "MapVirtualKeyA argument count");
static_assert(api::Thunk<&MapVirtualKeyW>::nargs == 2, "MapVirtualKeyW argument count");
static_assert(api::Thunk<&MapVirtualKeyExA>::nargs == 3, "MapVirtualKeyExA argument count");
static_assert(api::Thunk<&MapVirtualKeyExW>::nargs == 3, "MapVirtualKeyExW argument count");
static_assert(api::Thunk<&MessageBoxA>::nargs == 4, "MessageBoxA argument count");
static_assert(api::Thunk<&MessageBoxExA>::nargs == 5, "MessageBoxExA argument count");
static_assert(api::Thunk<&MessageBoxExW>::nargs == 5, "MessageBoxExW argument count");
static_assert(api::Thunk<&IsCharAlphaW>::nargs == 1, "IsCharAlphaW argument count");
static_assert(api::Thunk<&CharNextExA>::nargs == 3, "CharNextExA argument count");
static_assert(api::Thunk<&My_wsprintfA>::nargs == 12, "wsprintfA argument count");
static_assert(api::Thunk<&My_wsprintfW>::nargs == 12, "wsprintfW argument count");
static_assert(api::Thunk<&My_wvsprintfA>::nargs == 3, "wvsprintfA argument count");
static_assert(api::Thunk<&My_wvsprintfW>::nargs == 3, "wvsprintfW argument count");
static_assert(api::Thunk<&MessageBoxW>::nargs == 4, "MessageBoxW argument count");
static_assert(api::Thunk<&SystemParametersInfoW>::nargs == 4, "SystemParametersInfoW argument count");
static_assert(api::Thunk<&SystemParametersInfoA>::nargs == 4, "SystemParametersInfoA argument count");
static_assert(api::Thunk<&FlashWindow>::nargs == 2, "FlashWindow argument count");
static_assert(api::Thunk<&CreateWindowExA>::nargs == 12, "CreateWindowExA argument count");
static_assert(api::Thunk<&CreateWindowExW>::nargs == 12, "CreateWindowExW argument count");
static_assert(api::Thunk<&CreateWindowA>::nargs == 11, "CreateWindowA argument count");
static_assert(api::Thunk<&CreateWindowW>::nargs == 11, "CreateWindowW argument count");
static_assert(api::Thunk<&RegisterClassExA>::nargs == 1, "RegisterClassExA argument count");
static_assert(api::Thunk<&RegisterClassExW>::nargs == 1, "RegisterClassExW argument count");
static_assert(api::Thunk<&RegisterClassW>::nargs == 1, "RegisterClassW argument count");
static_assert(api::Thunk<&GetMessageA>::nargs == 4, "GetMessageA argument count");
static_assert(api::Thunk<&GetMessageW>::nargs == 4, "GetMessageW argument count");
static_assert(api::Thunk<&PeekMessageW>::nargs == 5, "PeekMessageW argument count");
static_assert(api::Thunk<&SetWindowContextHelpId>::nargs == 2, "SetWindowContextHelpId argument count");
static_assert(api::Thunk<&CountClipboardFormats>::nargs == 0, "CountClipboardFormats argument count");
static_assert(api::Thunk<&GetMenuStringW>::nargs == 5, "GetMenuStringW argument count");
static_assert(api::Thunk<&ShowOwnedPopups>::nargs == 2, "ShowOwnedPopups argument count");
static_assert(api::Thunk<&WaitForInputIdle>::nargs == 2, "WaitForInputIdle argument count");
static_assert(api::Thunk<&PeekMessageA>::nargs == 5, "PeekMessageA argument count");
static_assert(api::Thunk<&WaitMessage>::nargs == 0, "WaitMessage argument count");
static_assert(api::Thunk<&MsgWaitForMultipleObjects>::nargs == 5, "MsgWaitForMultipleObjects argument count");
static_assert(api::Thunk<&TranslateMessage>::nargs == 1, "TranslateMessage argument count");
static_assert(api::Thunk<&DispatchMessageA>::nargs == 1, "DispatchMessageA argument count");
static_assert(api::Thunk<&DispatchMessageW>::nargs == 1, "DispatchMessageW argument count");
static_assert(api::Thunk<&PostQuitMessage>::nargs == 1, "PostQuitMessage argument count");
static_assert(api::Thunk<&DefWindowProcA>::nargs == 4, "DefWindowProcA argument count");
static_assert(api::Thunk<&DefWindowProcW>::nargs == 4, "DefWindowProcW argument count");
static_assert(api::Thunk<&CreateMDIWindowA>::nargs == 10, "CreateMDIWindowA argument count");
static_assert(api::Thunk<&CreateMDIWindowW>::nargs == 10, "CreateMDIWindowW argument count");
static_assert(api::Thunk<&DefFrameProcA>::nargs == 5, "DefFrameProcA argument count");
static_assert(api::Thunk<&DefFrameProcW>::nargs == 5, "DefFrameProcW argument count");
static_assert(api::Thunk<&DefMDIChildProcA>::nargs == 4, "DefMDIChildProcA argument count");
static_assert(api::Thunk<&DefMDIChildProcW>::nargs == 4, "DefMDIChildProcW argument count");
static_assert(api::Thunk<&ShowWindow>::nargs == 2, "ShowWindow argument count");
static_assert(api::Thunk<&OpenIcon>::nargs == 1, "OpenIcon argument count");
static_assert(api::Thunk<&UpdateWindow>::nargs == 1, "UpdateWindow argument count");
static_assert(api::Thunk<&GetDC>::nargs == 1, "GetDC argument count");
static_assert(api::Thunk<&GetWindowDC>::nargs == 1, "GetWindowDC argument count");
static_assert(api::Thunk<&ReleaseDC>::nargs == 2, "ReleaseDC argument count");
static_assert(api::Thunk<&BeginPaint>::nargs == 2, "BeginPaint argument count");
static_assert(api::Thunk<&EndPaint>::nargs == 2, "EndPaint argument count");
static_assert(api::Thunk<&GetWindowPlacement>::nargs == 2, "GetWindowPlacement argument count");
static_assert(api::Thunk<&SetWindowPlacement>::nargs == 2, "SetWindowPlacement argument count");
static_assert(api::Thunk<&LoadIconW>::nargs == 2, "LoadIconW argument count");
static_assert(api::Thunk<&LoadCursorW>::nargs == 2, "LoadCursorW argument count");
static_assert(api::Thunk<&OemToCharBuffA>::nargs == 3, "OemToCharBuffA argument count");
static_assert(api::Thunk<&OemToCharA>::nargs == 2, "OemToCharA argument count");
static_assert(api::Thunk<&CharToOemW>::nargs == 2, "CharToOemW argument count");
static_assert(api::Thunk<&CharToOemBuffW>::nargs == 3, "CharToOemBuffW argument count");
static_assert(api::Thunk<&OemToCharW>::nargs == 2, "OemToCharW argument count");
static_assert(api::Thunk<&OemToCharBuffW>::nargs == 3, "OemToCharBuffW argument count");
static_assert(api::Thunk<&OemKeyScan>::nargs == 1, "OemKeyScan argument count");
static_assert(api::Thunk<&CharNextA>::nargs == 1, "CharNextA argument count");
static_assert(api::Thunk<&CharNextW>::nargs == 1, "CharNextW argument count");
static_assert(api::Thunk<&GetWindowLongW>::nargs == 2, "GetWindowLongW argument count");
static_assert(api::Thunk<&GetWindowTextA>::nargs == 3, "GetWindowTextA argument count");
static_assert(api::Thunk<&MoveWindow>::nargs == 6, "MoveWindow argument count");
static_assert(api::Thunk<&SendMessageA>::nargs == 4, "SendMessageA argument count");
static_assert(api::Thunk<&ClientToScreen>::nargs == 2, "ClientToScreen argument count");
static_assert(api::Thunk<&LoadAcceleratorsA>::nargs == 2, "LoadAcceleratorsA argument count");
static_assert(api::Thunk<&LoadAcceleratorsW>::nargs == 2, "LoadAcceleratorsW argument count");
static_assert(api::Thunk<&LoadImageW>::nargs == 6, "LoadImageW argument count");
static_assert(api::Thunk<&TranslateAcceleratorW>::nargs == 3, "TranslateAcceleratorW argument count");
static_assert(api::Thunk<&UnregisterClassW>::nargs == 2, "UnregisterClassW argument count");
static_assert(api::Thunk<&SetWindowLongW>::nargs == 3, "SetWindowLongW argument count");
static_assert(api::Thunk<&GetWindowLongPtrW>::nargs == 2, "GetWindowLongPtrW argument count");
static_assert(api::Thunk<&SetWindowLongPtrW>::nargs == 3, "SetWindowLongPtrW argument count");
static_assert(api::Thunk<&CharUpperW>::nargs == 1, "CharUpperW argument count");
static_assert(api::Thunk<&CharLowerW>::nargs == 1, "CharLowerW argument count");
static_assert(api::Thunk<&CharUpperBuffW>::nargs == 2, "CharUpperBuffW argument count");
static_assert(api::Thunk<&CharLowerBuffW>::nargs == 2, "CharLowerBuffW argument count");
static_assert(api::Thunk<&SetWinEventHook>::nargs == 7, "SetWinEventHook argument count");
static_assert(api::Thunk<&NotifyWinEvent>::nargs == 4, "NotifyWinEvent argument count");
static_assert(api::Thunk<&GetDpiForWindow>::nargs == 1, "GetDpiForWindow argument count");
static_assert(api::Thunk<&UnhookWinEvent>::nargs == 1, "UnhookWinEvent argument count");
static_assert(api::Thunk<&CreateDialogIndirectParamA>::nargs == 5, "CreateDialogIndirectParamA argument count");
static_assert(api::Thunk<&CreateDialogIndirectParamA>::nargs == 5, "CreateDialogIndirectParamW argument count");
static_assert(api::Thunk<&DialogBoxIndirectParamA>::nargs == 5, "DialogBoxIndirectParamA argument count");
static_assert(api::Thunk<&MapDialogRect>::nargs == 2, "MapDialogRect argument count");
static_assert(api::Thunk<&SetWindowsHookExW>::nargs == 4, "SetWindowsHookExW argument count");
static_assert(api::Thunk<&CreateDialogParamW>::nargs == 5, "CreateDialogParamW argument count");
static_assert(api::Thunk<&SetTimer>::nargs == 4, "SetTimer argument count");
static_assert(api::Thunk<&KillTimer>::nargs == 2, "KillTimer argument count");
static_assert(api::Thunk<&GetScrollRange>::nargs == 4, "GetScrollRange argument count");
static_assert(api::Thunk<&TranslateMDISysAccel>::nargs == 2, "TranslateMDISysAccel argument count");
static_assert(api::Thunk<&GetTabbedTextExtentA>::nargs == 5, "GetTabbedTextExtentA argument count");
static_assert(api::Thunk<&ChildWindowFromPoint>::nargs == 3, "ChildWindowFromPoint argument count");
static_assert(api::Thunk<&ChildWindowFromPointEx>::nargs == 4, "ChildWindowFromPointEx argument count");
static_assert(api::Thunk<&RealChildWindowFromPoint>::nargs == 3, "RealChildWindowFromPoint argument count");
static_assert(api::Thunk<&GetWindowContextHelpId>::nargs == 1, "GetWindowContextHelpId argument count");
static_assert(api::Thunk<&CloseWindow>::nargs == 1, "CloseWindow argument count");
static_assert(api::Thunk<&RegisterHotKey>::nargs == 4, "RegisterHotKey argument count");
static_assert(api::Thunk<&UnregisterHotKey>::nargs == 2, "UnregisterHotKey argument count");
static_assert(api::Thunk<&MessageBoxIndirectA>::nargs == 1, "MessageBoxIndirectA argument count");
static_assert(api::Thunk<&MessageBoxIndirectW>::nargs == 1, "MessageBoxIndirectW argument count");
static_assert(api::Thunk<&CharToOemBuffA>::nargs == 3, "CharToOemBuffA argument count");
static_assert(api::Thunk<&IsCharLowerA>::nargs == 1, "IsCharLowerA argument count");
static_assert(api::Thunk<&IsCharAlphaA>::nargs == 1, "IsCharAlphaA argument count");
static_assert(api::Thunk<&IsCharUpperA>::nargs == 1, "IsCharUpperA argument count");
static_assert(api::Thunk<&IsCharAlphaNumericA>::nargs == 1, "IsCharAlphaNumericA argument count");
static_assert(api::Thunk<&GetDialogBaseUnits>::nargs == 0, "GetDialogBaseUnits argument count");
static_assert(api::Thunk<&GetMenuStringA>::nargs == 5, "GetMenuStringA argument count");
static_assert(api::Thunk<&SetSysColors>::nargs == 3, "SetSysColors argument count");
static_assert(api::Thunk<&GetSysColor>::nargs == 1, "GetSysColor argument count");
static_assert(api::Thunk<&GetSysColorBrush>::nargs == 1, "GetSysColorBrush argument count");
static_assert(api::Thunk<&GetSystemMetrics>::nargs == 1, "GetSystemMetrics argument count");
static_assert(api::Thunk<&SetMessageQueue>::nargs == 1, "SetMessageQueue argument count");
static_assert(api::Thunk<&EnumWindows>::nargs == 2, "EnumWindows argument count");
static_assert(api::Thunk<&GetActiveWindow>::nargs == 0, "GetActiveWindow argument count");
static_assert(api::Thunk<&GetTopWindow>::nargs == 1, "GetTopWindow argument count");
static_assert(api::Thunk<&GetWindowThreadProcessId>::nargs == 2, "GetWindowThreadProcessId argument count");
static_assert(api::Thunk<&RegisterClassA>::nargs == 1, "RegisterClassA argument count");
static_assert(api::Thunk<&GetClientRect>::nargs == 2, "GetClientRect argument count");
static_assert(api::Thunk<&InvalidateRect>::nargs == 3, "InvalidateRect argument count");
static_assert(api::Thunk<&RedrawWindow>::nargs == 4, "RedrawWindow argument count");
static_assert(api::Thunk<&SetRect>::nargs == 5, "SetRect argument count");
static_assert(api::Thunk<&SetRectEmpty>::nargs == 1, "SetRectEmpty argument count");
static_assert(api::Thunk<&CopyRect>::nargs == 2, "CopyRect argument count");
static_assert(api::Thunk<&OffsetRect>::nargs == 3, "OffsetRect argument count");
static_assert(api::Thunk<&InflateRect>::nargs == 3, "InflateRect argument count");
static_assert(api::Thunk<&IsRectEmpty>::nargs == 1, "IsRectEmpty argument count");
static_assert(api::Thunk<&EqualRect>::nargs == 2, "EqualRect argument count");
static_assert(api::Thunk<&PtInRect>::nargs == 3, "PtInRect argument count");
static_assert(api::Thunk<&IntersectRect>::nargs == 3, "IntersectRect argument count");
static_assert(api::Thunk<&GetUpdateRect>::nargs == 3, "GetUpdateRect argument count");
static_assert(api::Thunk<&GetClientRectW>::nargs == 2, "GetClientRectW argument count");
static_assert(api::Thunk<&GetAsyncKeyState>::nargs == 1, "GetAsyncKeyState argument count");
static_assert(api::Thunk<&VkKeyScanA>::nargs == 1, "VkKeyScanA argument count");
static_assert(api::Thunk<&VkKeyScanW>::nargs == 1, "VkKeyScanW argument count");
static_assert(api::Thunk<&GetCursorPos>::nargs == 1, "GetCursorPos argument count");
static_assert(api::Thunk<&ShowCursor>::nargs == 1, "ShowCursor argument count");
static_assert(api::Thunk<&SetWindowPos>::nargs == 7, "SetWindowPos argument count");
static_assert(api::Thunk<&GetDlgItem>::nargs == 2, "GetDlgItem argument count");
static_assert(api::Thunk<&GetParent>::nargs == 1, "GetParent argument count");
static_assert(api::Thunk<&PostMessageA>::nargs == 4, "PostMessageA argument count");
static_assert(api::Thunk<&SendMessageA>::nargs == 4, "SendMessageA argument count");
static_assert(api::Thunk<&LoadIconA>::nargs == 2, "LoadIconA argument count");
static_assert(api::Thunk<&LoadBitmapA>::nargs == 2, "LoadBitmapA argument count");
static_assert(api::Thunk<&LoadBitmapW>::nargs == 2, "LoadBitmapW argument count");
static_assert(api::Thunk<&LoadCursorA>::nargs == 2, "LoadCursorA argument count");
static_assert(api::Thunk<&GetWindowLongA>::nargs == 2, "GetWindowLongA argument count");
static_assert(api::Thunk<&GetWindowWord>::nargs == 2, "GetWindowWord argument count");
static_assert(api::Thunk<&SetWindowWord>::nargs == 3, "SetWindowWord argument count");
static_assert(api::Thunk<&GetWindow>::nargs == 2, "GetWindow argument count");
static_assert(api::Thunk<&SetWindowLongA>::nargs == 3, "SetWindowLongA argument count");
static_assert(api::Thunk<&GetDesktopWindow>::nargs == 0, "GetDesktopWindow argument count");
static_assert(api::Thunk<&GetWindowRect>::nargs == 2, "GetWindowRect argument count");
static_assert(api::Thunk<&SetCursor>::nargs == 1, "SetCursor argument count");
static_assert(api::Thunk<&PostMessageW>::nargs == 4, "PostMessageW argument count");
static_assert(api::Thunk<&SendMessageW>::nargs == 4, "SendMessageW argument count");
static_assert(api::Thunk<&SetWindowTextW>::nargs == 2, "SetWindowTextW argument count");
static_assert(api::Thunk<&TabbedTextOutA>::nargs == 8, "TabbedTextOutA argument count");
static_assert(api::Thunk<&TabbedTextOutW>::nargs == 8, "TabbedTextOutW argument count");
static_assert(api::Thunk<&TabbedTextOutW>::nargs == 8, "TabbedTextOutW argument count");
static_assert(api::Thunk<&GetKeyboardLayout>::nargs == 1, "GetKeyboardLayout argument count");
static_assert(api::Thunk<&PostThreadMessageA>::nargs == 4, "PostThreadMessageA argument count");
static_assert(api::Thunk<&SetDlgItemTextW>::nargs == 3, "SetDlgItemTextW argument count");
static_assert(api::Thunk<&GetDlgItemTextW>::nargs == 4, "GetDlgItemTextW argument count");
static_assert(api::Thunk<&GetMenuItemRect>::nargs == 4, "GetMenuItemRect argument count");
static_assert(api::Thunk<&DialogBoxParamW>::nargs == 5, "DialogBoxParamW argument count");
static_assert(api::Thunk<&SetFocusFromGuest>::nargs == 1, "SetFocus argument count");
static_assert(api::Thunk<&SystemParametersInfoA>::nargs == 4, "SystemParametersInfoA argument count");
static_assert(api::Thunk<&AdjustWindowRect>::nargs == 3, "AdjustWindowRect argument count");
static_assert(api::Thunk<&AdjustWindowRectEx>::nargs == 4, "AdjustWindowRectEx argument count");
static_assert(api::Thunk<&GetFocus>::nargs == 0, "GetFocus argument count");
static_assert(api::Thunk<&IsWindow>::nargs == 1, "IsWindow argument count");
static_assert(api::Thunk<&SetActiveWindowFromGuest>::nargs == 1, "SetActiveWindow argument count");
static_assert(api::Thunk<&FrameRect>::nargs == 3, "FrameRect argument count");
static_assert(api::Thunk<&FillRect>::nargs == 3, "FillRect argument count");
static_assert(api::Thunk<&Gdi32::DrawTextA>::nargs == 5, "DrawTextA argument count");
static_assert(api::Thunk<&Gdi32::DrawTextW>::nargs == 5, "DrawTextW argument count");
static_assert(api::Thunk<&EnableWindow>::nargs == 2, "EnableWindow argument count");
static_assert(api::Thunk<&LockWindowUpdate>::nargs == 1, "LockWindowUpdate argument count");
static_assert(api::Thunk<&SetDlgItemTextA>::nargs == 3, "SetDlgItemTextA argument count");
static_assert(api::Thunk<&MoveWindow>::nargs == 6, "MoveWindow argument count");
static_assert(api::Thunk<&IsDlgButtonChecked>::nargs == 2, "IsDlgButtonChecked argument count");
static_assert(api::Thunk<&CheckRadioButton>::nargs == 4, "CheckRadioButton argument count");
static_assert(api::Thunk<&GetWindowTextA>::nargs == 3, "GetWindowTextA argument count");
static_assert(api::Thunk<&GetWindowTextLengthA>::nargs == 1, "GetWindowTextLengthA argument count");
static_assert(api::Thunk<&GetDlgCtrlID>::nargs == 1, "GetDlgCtrlID argument count");
static_assert(api::Thunk<&SetPropA>::nargs == 3, "SetPropA argument count");
static_assert(api::Thunk<&GetPropA>::nargs == 2, "GetPropA argument count");
static_assert(api::Thunk<&RemovePropA>::nargs == 2, "RemovePropA argument count");
static_assert(api::Thunk<&ScreenToClient>::nargs == 2, "ScreenToClient argument count");
static_assert(api::Thunk<&MessageBeep>::nargs == 1, "MessageBeep argument count");
static_assert(api::Thunk<&DrawIcon>::nargs == 4, "DrawIcon argument count");
static_assert(api::Thunk<&DrawIconEx>::nargs == 9, "DrawIconEx argument count");
static_assert(api::Thunk<&ShowCaret>::nargs == 1, "ShowCaret argument count");
static_assert(api::Thunk<&HideCaret>::nargs == 1, "HideCaret argument count");
static_assert(api::Thunk<&GrayStringA>::nargs == 9, "GrayStringA argument count");
static_assert(api::Thunk<&DestroyMenu>::nargs == 1, "DestroyMenu argument count");
static_assert(api::Thunk<&SetMenu>::nargs == 2, "SetMenu argument count");
static_assert(api::Thunk<&GetMenu>::nargs == 1, "GetMenu argument count");
static_assert(api::Thunk<&LoadMenuA>::nargs == 2, "LoadMenuA argument count");
static_assert(api::Thunk<&CreateMenu>::nargs == 0, "CreateMenu argument count");
static_assert(api::Thunk<&CreatePopupMenu>::nargs == 0, "CreatePopupMenu argument count");
static_assert(api::Thunk<&AppendMenuW>::nargs == 4, "AppendMenuW argument count");
static_assert(api::Thunk<&LoadMenuW>::nargs == 2, "LoadMenuW argument count");
static_assert(api::Thunk<&AppendMenuA>::nargs == 4, "AppendMenuA argument count");
static_assert(api::Thunk<&InsertMenuItemA>::nargs == 4, "InsertMenuItemA argument count");
static_assert(api::Thunk<&CheckMenuItem>::nargs == 3, "CheckMenuItem argument count");
static_assert(api::Thunk<&EnableMenuItem>::nargs == 3, "EnableMenuItem argument count");
static_assert(api::Thunk<&GetClassInfoA>::nargs == 3, "GetClassInfoA argument count");
static_assert(api::Thunk<&GetClassInfoExA>::nargs == 3, "GetClassInfoExA argument count");
static_assert(api::Thunk<&SetCapture>::nargs == 1, "SetCapture argument count");
static_assert(api::Thunk<&GetCapture>::nargs == 0, "GetCapture argument count");
static_assert(api::Thunk<&ReleaseCapture>::nargs == 0, "ReleaseCapture argument count");
static_assert(api::Thunk<&IsChild>::nargs == 2, "IsChild argument count");
static_assert(api::Thunk<&FindWindowA>::nargs == 2, "FindWindowA argument count");
static_assert(api::Thunk<&FindWindowExA>::nargs == 4, "FindWindowExA argument count");
static_assert(api::Thunk<&FindWindowExW>::nargs == 4, "FindWindowExW argument count");
static_assert(api::Thunk<&GetClassNameA>::nargs == 3, "GetClassNameA argument count");
static_assert(api::Thunk<&GetClassNameW>::nargs == 3, "GetClassNameW argument count");
static_assert(api::Thunk<&FindWindowW>::nargs == 2, "FindWindowW argument count");
static_assert(api::Thunk<&IsDialogMessageA>::nargs == 2, "IsDialogMessageA argument count");
static_assert(api::Thunk<&IsDialogMessageW>::nargs == 2, "IsDialogMessageW argument count");
static_assert(api::Thunk<&CallNextHookEx>::nargs == 4, "CallNextHookEx argument count");
static_assert(api::Thunk<&CallWindowProcA>::nargs == 5, "CallWindowProcA argument count");
static_assert(api::Thunk<&CheckDlgButton>::nargs == 3, "CheckDlgButton argument count");
static_assert(api::Thunk<&ClipCursor>::nargs == 1, "ClipCursor argument count");
static_assert(api::Thunk<&MapWindowPoints>::nargs == 4, "MapWindowPoints argument count");
static_assert(api::Thunk<&SetCursorPos>::nargs == 2, "SetCursorPos argument count");
static_assert(api::Thunk<&SetWindowsHookExA>::nargs == 4, "SetWindowsHookExA argument count");
static_assert(api::Thunk<&UnhookWindowsHookEx>::nargs == 1, "UnhookWindowsHookEx argument count");
static_assert(api::Thunk<&ValidateRect>::nargs == 2, "ValidateRect argument count");
static_assert(api::Thunk<&GetInputState>::nargs == 0, "GetInputState argument count");
static_assert(api::Thunk<&GetMessageTime>::nargs == 0, "GetMessageTime argument count");
static_assert(api::Thunk<&GetMessagePos>::nargs == 0, "GetMessagePos argument count");
static_assert(api::Thunk<&GetClassLongA>::nargs == 2, "GetClassLongA argument count");
static_assert(api::Thunk<&SetClassLongA>::nargs == 3, "SetClassLongA argument count");
static_assert(api::Thunk<&GetClassLongA>::nargs == 2, "GetClassLongW argument count");
static_assert(api::Thunk<&SetClassLongA>::nargs == 3, "SetClassLongW argument count");
static_assert(api::Thunk<&GetForegroundWindow>::nargs == 0, "GetForegroundWindow argument count");
static_assert(api::Thunk<&GetKeyboardState>::nargs == 1, "GetKeyboardState argument count");
static_assert(api::Thunk<&SetKeyboardState>::nargs == 1, "SetKeyboardState argument count");
static_assert(api::Thunk<&KeybdEvent>::nargs == 4, "keybd_event argument count");
static_assert(api::Thunk<&MouseEvent>::nargs == 5, "mouse_event argument count");
static_assert(api::Thunk<&RegisterWindowMessageA>::nargs == 1, "RegisterWindowMessageA argument count");
static_assert(api::Thunk<&RegisterWindowMessageW>::nargs == 1, "RegisterWindowMessageW argument count");
static_assert(api::Thunk<&IsIconic>::nargs == 1, "IsIconic argument count");
static_assert(api::Thunk<&GetSystemMenu>::nargs == 2, "GetSystemMenu argument count");
static_assert(api::Thunk<&ToAscii>::nargs == 5, "ToAscii argument count");
static_assert(api::Thunk<&ToAsciiEx>::nargs == 6, "ToAsciiEx argument count");
static_assert(api::Thunk<&WindowFromPoint>::nargs == 2, "WindowFromPoint argument count");
static_assert(api::Thunk<&CharUpperA>::nargs == 1, "CharUpperA argument count");
static_assert(api::Thunk<&CharToOemA>::nargs == 2, "CharToOemA argument count");
static_assert(api::Thunk<&CharLowerA>::nargs == 1, "CharLowerA argument count");
static_assert(api::Thunk<&CharUpperBuffA>::nargs == 2, "CharUpperBuffA argument count");
static_assert(api::Thunk<&CharLowerBuffA>::nargs == 2, "CharLowerBuffA argument count");
static_assert(api::Thunk<&TranslateAcceleratorA>::nargs == 3, "TranslateAcceleratorA argument count");
static_assert(api::Thunk<&ReuseDDElParam>::nargs == 5, "ReuseDDElParam argument count");
static_assert(api::Thunk<&UnpackDDElParam>::nargs == 4, "UnpackDDElParam argument count");
static_assert(api::Thunk<&PackDDElParam>::nargs == 3, "PackDDElParam argument count");
static_assert(api::Thunk<&DdeInitializeA>::nargs == 4, "DdeInitializeA argument count");
static_assert(api::Thunk<&DdeUninitialize>::nargs == 1, "DdeUninitialize argument count");
static_assert(api::Thunk<&DdeCreateStringHandleA>::nargs == 3, "DdeCreateStringHandleA argument count");
static_assert(api::Thunk<&DdeConnect>::nargs == 4, "DdeConnect argument count");
static_assert(api::Thunk<&DdeDisconnect>::nargs == 1, "DdeDisconnect argument count");
static_assert(api::Thunk<&DdeClientTransaction>::nargs == 8, "DdeClientTransaction argument count");
static_assert(api::Thunk<&DdeNameService>::nargs == 4, "DdeNameService argument count");
static_assert(api::Thunk<&DdePostAdvise>::nargs == 3, "DdePostAdvise argument count");
static_assert(api::Thunk<&DdeCreateDataHandle>::nargs == 7, "DdeCreateDataHandle argument count");
static_assert(api::Thunk<&DdeAddData>::nargs == 4, "DdeAddData argument count");
static_assert(api::Thunk<&DdeGetData>::nargs == 4, "DdeGetData argument count");
static_assert(api::Thunk<&DdeAccessData>::nargs == 2, "DdeAccessData argument count");
static_assert(api::Thunk<&DdeUnaccessData>::nargs == 1, "DdeUnaccessData argument count");
static_assert(api::Thunk<&DdeFreeDataHandle>::nargs == 1, "DdeFreeDataHandle argument count");
static_assert(api::Thunk<&DdeGetLastError>::nargs == 1, "DdeGetLastError argument count");
static_assert(api::Thunk<&DdeQueryStringA>::nargs == 5, "DdeQueryStringA argument count");
static_assert(api::Thunk<&DdeFreeStringHandle>::nargs == 2, "DdeFreeStringHandle argument count");
static_assert(api::Thunk<&DdeKeepStringHandle>::nargs == 2, "DdeKeepStringHandle argument count");
static_assert(api::Thunk<&DdeCmpStringHandles>::nargs == 2, "DdeCmpStringHandles argument count");
static_assert(api::Thunk<&GetMenuCheckMarkDimensions>::nargs == 0, "GetMenuCheckMarkDimensions argument count");
static_assert(api::Thunk<&BeginDeferWindowPos>::nargs == 1, "BeginDeferWindowPos argument count");
static_assert(api::Thunk<&DeferWindowPos>::nargs == 8, "DeferWindowPos argument count");
static_assert(api::Thunk<&EndDeferWindowPos>::nargs == 1, "EndDeferWindowPos argument count");
static_assert(api::Thunk<&ScrollWindow>::nargs == 5, "ScrollWindow argument count");
static_assert(api::Thunk<&ShowScrollBar>::nargs == 3, "ShowScrollBar argument count");
static_assert(api::Thunk<&EnableScrollBar>::nargs == 3, "EnableScrollBar argument count");
static_assert(api::Thunk<&SetScrollRange>::nargs == 5, "SetScrollRange argument count");
static_assert(api::Thunk<&SetScrollPos>::nargs == 4, "SetScrollPos argument count");
static_assert(api::Thunk<&GetScrollPos>::nargs == 2, "GetScrollPos argument count");
static_assert(api::Thunk<&SetScrollInfo>::nargs == 4, "SetScrollInfo argument count");
static_assert(api::Thunk<&GetMenuItemCount>::nargs == 1, "GetMenuItemCount argument count");
static_assert(api::Thunk<&GetMenuItemID>::nargs == 2, "GetMenuItemID argument count");
static_assert(api::Thunk<&GetMenuState>::nargs == 3, "GetMenuState argument count");
static_assert(api::Thunk<&SetMenuItemBitmaps>::nargs == 5, "SetMenuItemBitmaps argument count");
static_assert(api::Thunk<&UnregisterClassA>::nargs == 2, "UnregisterClassA argument count");
static_assert(api::Thunk<&GetNextDlgTabItem>::nargs == 3, "GetNextDlgTabItem argument count");
static_assert(api::Thunk<&IsWindowEnabled>::nargs == 1, "IsWindowEnabled argument count");
static_assert(api::Thunk<&ExcludeUpdateRgn>::nargs == 2, "ExcludeUpdateRgn argument count");
static_assert(api::Thunk<&DrawFocusRect>::nargs == 2, "DrawFocusRect argument count");
static_assert(api::Thunk<&GetKeyNameTextA>::nargs == 3, "GetKeyNameTextA argument count");
static_assert(api::Thunk<&GetKeyNameTextW>::nargs == 3, "GetKeyNameTextW argument count");
static_assert(api::Thunk<&DlgDirListA>::nargs == 5, "DlgDirListA argument count");
static_assert(api::Thunk<&SetForegroundWindow>::nargs == 1, "SetForegroundWindow argument count");
static_assert(api::Thunk<&DestroyWindow>::nargs == 1, "DestroyWindow argument count");
static_assert(api::Thunk<&LoadStringA>::nargs == 4, "LoadStringA argument count");
static_assert(api::Thunk<&LoadStringW>::nargs == 4, "LoadStringW argument count");
static_assert(api::Thunk<&DialogBoxParamA>::nargs == 5, "DialogBoxParamA argument count");
static_assert(api::Thunk<&CreateDialogParamA>::nargs == 5, "CreateDialogParamA argument count");
static_assert(api::Thunk<&SetWindowTextA>::nargs == 2, "SetWindowTextA argument count");
static_assert(api::Thunk<&ExitWindowsEx>::nargs == 2, "ExitWindowsEx argument count");
static_assert(api::Thunk<&EndDialog>::nargs == 2, "EndDialog argument count");
static_assert(api::Thunk<&DefDlgProcA>::nargs == 4, "DefDlgProcA argument count");
static_assert(api::Thunk<&SendDlgItemMessageA>::nargs == 5, "SendDlgItemMessageA argument count");
static_assert(api::Thunk<&SendDlgItemMessageW>::nargs == 5, "SendDlgItemMessageW argument count");
static_assert(api::Thunk<&AppendMenuA>::nargs == 4, "AppendMenuA argument count");
static_assert(api::Thunk<&BringWindowToTop>::nargs == 1, "BringWindowToTop argument count");
static_assert(api::Thunk<&CharUpperBuffA>::nargs == 2, "CharUpperBuffA argument count");
static_assert(api::Thunk<&DeleteMenu>::nargs == 3, "DeleteMenu argument count");
static_assert(api::Thunk<&DrawMenuBar>::nargs == 1, "DrawMenuBar argument count");
static_assert(api::Thunk<&GetLastActivePopup>::nargs == 1, "GetLastActivePopup argument count");
static_assert(api::Thunk<&GetSubMenu>::nargs == 2, "GetSubMenu argument count");
static_assert(api::Thunk<&InsertMenuItemA>::nargs == 4, "InsertMenuItemA argument count");
static_assert(api::Thunk<&LoadMenuIndirectA>::nargs == 1, "LoadMenuIndirectA argument count");
static_assert(api::Thunk<&ModifyMenuA>::nargs == 5, "ModifyMenuA argument count");
static_assert(api::Thunk<&RemoveMenu>::nargs == 3, "RemoveMenu argument count");
static_assert(api::Thunk<&WinHelpA>::nargs == 4, "WinHelpA argument count");
static_assert(api::Thunk<&WinHelpW>::nargs == 4, "WinHelpW argument count");
static_assert(api::Thunk<&SetDlgItemInt>::nargs == 4, "SetDlgItemInt argument count");
static_assert(api::Thunk<&GetDlgItemInt>::nargs == 4, "GetDlgItemInt argument count");
static_assert(api::Thunk<&GetWindowTextLengthW>::nargs == 1, "GetWindowTextLengthW argument count");
static_assert(api::Thunk<&GetClipCursor>::nargs == 1, "GetClipCursor argument count");
static_assert(api::Thunk<&SetParent>::nargs == 2, "SetParent argument count");
static_assert(api::Thunk<&CreateIconFromResource>::nargs == 4, "CreateIconFromResource argument count");
static_assert(api::Thunk<&GetQueueStatus>::nargs == 1, "GetQueueStatus argument count");
static_assert(api::Thunk<&FlashWindowEx>::nargs == 1, "FlashWindowEx argument count");
static_assert(api::Thunk<&SetLayeredWindowAttributes>::nargs == 4, "SetLayeredWindowAttributes argument count");
static_assert(api::Thunk<&AttachThreadInput>::nargs == 3, "AttachThreadInput argument count");
static_assert(api::Thunk<&EnumDisplayDevicesW>::nargs == 4, "EnumDisplayDevicesW argument count");
static_assert(api::Thunk<&GetDoubleClickTime>::nargs == 0, "GetDoubleClickTime argument count");
static_assert(api::Thunk<&RemovePropW>::nargs == 2, "RemovePropW argument count");
static_assert(api::Thunk<&TrackMouseEvent>::nargs == 1, "TrackMouseEvent argument count");
static_assert(api::Thunk<&SetWindowRgn>::nargs == 3, "SetWindowRgn argument count");
static_assert(api::Thunk<&RegisterRawInputDevices>::nargs == 3, "RegisterRawInputDevices argument count");
static_assert(api::Thunk<&GetRawInputData>::nargs == 5, "GetRawInputData argument count");
static_assert(api::Thunk<&ToUnicode>::nargs == 6, "ToUnicode argument count");
static_assert(api::Thunk<&ToUnicodeEx>::nargs == 7, "ToUnicodeEx argument count");
static_assert(api::Thunk<&MonitorFromWindow>::nargs == 2, "MonitorFromWindow argument count");
static_assert(api::Thunk<&DestroyIcon>::nargs == 1, "DestroyIcon argument count");
static_assert(api::Thunk<&GetIconInfo>::nargs == 2, "GetIconInfo argument count");
static_assert(api::Thunk<&GetPropW>::nargs == 2, "GetPropW argument count");
static_assert(api::Thunk<&IsZoomed>::nargs == 1, "IsZoomed argument count");
static_assert(api::Thunk<&GetClassInfoExW>::nargs == 3, "GetClassInfoExW argument count");
static_assert(api::Thunk<&GetMessageExtraInfo>::nargs == 0, "GetMessageExtraInfo argument count");
static_assert(api::Thunk<&MsgWaitForMultipleObjectsEx>::nargs == 5, "MsgWaitForMultipleObjectsEx argument count");
static_assert(api::Thunk<&EnumDisplaySettingsExW>::nargs == 4, "EnumDisplaySettingsExW argument count");
static_assert(api::Thunk<&EnumDisplaySettingsExA>::nargs == 4, "EnumDisplaySettingsExA argument count");
static_assert(api::Thunk<&UpdateLayeredWindow>::nargs == 9, "UpdateLayeredWindow argument count");
static_assert(api::Thunk<&UpdateLayeredWindowIndirect>::nargs == 2, "UpdateLayeredWindowIndirect argument count");
static_assert(api::Thunk<&GetUpdateRgn>::nargs == 3, "GetUpdateRgn argument count");
static_assert(api::Thunk<&SendNotifyMessageA>::nargs == 4, "SendNotifyMessageA argument count");
static_assert(api::Thunk<&SendNotifyMessageW>::nargs == 4, "SendNotifyMessageW argument count");
static_assert(api::Thunk<&SendMessageCallbackA>::nargs == 6, "SendMessageCallbackA argument count");
static_assert(api::Thunk<&SendMessageCallbackW>::nargs == 6, "SendMessageCallbackW argument count");
static_assert(api::Thunk<&ReplyMessage>::nargs == 1, "ReplyMessage argument count");
static_assert(api::Thunk<&CreateDesktopA>::nargs == 6, "CreateDesktopA argument count");
static_assert(api::Thunk<&CreateDesktopW>::nargs == 6, "CreateDesktopW argument count");
static_assert(api::Thunk<&OpenDesktopA>::nargs == 4, "OpenDesktopA argument count");
static_assert(api::Thunk<&OpenDesktopW>::nargs == 4, "OpenDesktopW argument count");
static_assert(api::Thunk<&OpenInputDesktop>::nargs == 3, "OpenInputDesktop argument count");
static_assert(api::Thunk<&CloseDesktop>::nargs == 1, "CloseDesktop argument count");
static_assert(api::Thunk<&GetUserObjectInformationA>::nargs == 5, "GetUserObjectInformationA argument count");
static_assert(api::Thunk<&GetUserObjectInformationW>::nargs == 5, "GetUserObjectInformationW argument count");
static_assert(api::Thunk<&SwitchDesktop>::nargs == 1, "SwitchDesktop argument count");
static_assert(api::Thunk<&GetThreadDesktop>::nargs == 1, "GetThreadDesktop argument count");
static_assert(api::Thunk<&GetProcessWindowStation>::nargs == 0, "GetProcessWindowStation argument count");
static_assert(api::Thunk<&SetThreadDesktop>::nargs == 1, "SetThreadDesktop argument count");
static_assert(api::Thunk<&GetShellWindow>::nargs == 0, "GetShellWindow argument count");
static_assert(api::Thunk<&SetShellWindow>::nargs == 1, "SetShellWindow argument count");
static_assert(api::Thunk<&SetShellWindowEx>::nargs == 2, "SetShellWindowEx argument count");
static_assert(api::Thunk<&InSendMessageEx>::nargs == 1, "InSendMessageEx argument count");
static_assert(api::Thunk<&GetWindowRgn>::nargs == 2, "GetWindowRgn argument count");
static_assert(api::Thunk<&GetClassInfoW>::nargs == 3, "GetClassInfoW argument count");
static_assert(api::Thunk<&SendMessageTimeoutA>::nargs == 7, "SendMessageTimeoutA argument count");
static_assert(api::Thunk<&SendMessageTimeoutA>::nargs == 7, "SendMessageTimeoutW argument count");
static_assert(api::Thunk<&EnumChildWindows>::nargs == 3, "EnumChildWindows argument count");
static_assert(api::Thunk<&LoadCursorFromFileA>::nargs == 1, "LoadCursorFromFileA argument count");
static_assert(api::Thunk<&PrivateExtractIconsA>::nargs == 8, "PrivateExtractIconsA argument count");
static_assert(api::Thunk<&CopyImage>::nargs == 5, "CopyImage argument count");
static_assert(api::Thunk<&CopyIcon>::nargs == 1, "CopyIcon argument count");
static_assert(api::Thunk<&CreateCursor>::nargs == 7, "CreateCursor argument count");
static_assert(api::Thunk<&CreateIcon>::nargs == 7, "CreateIcon argument count");
static_assert(api::Thunk<&GetWindowInfo>::nargs == 2, "GetWindowInfo argument count");
static_assert(api::Thunk<&GetCaretBlinkTime>::nargs == 0, "GetCaretBlinkTime argument count");
static_assert(api::Thunk<&GetMonitorInfoA>::nargs == 2, "GetMonitorInfoA argument count");
static_assert(api::Thunk<&UnionRect>::nargs == 3, "UnionRect argument count");
static_assert(api::Thunk<&SubtractRect>::nargs == 3, "SubtractRect argument count");
static_assert(api::Thunk<&ScrollWindowEx>::nargs == 8, "ScrollWindowEx argument count");
static_assert(api::Thunk<&GetScrollBarInfo>::nargs == 3, "GetScrollBarInfo argument count");
static_assert(api::Thunk<&DefDlgProcW>::nargs == 4, "DefDlgProcW argument count");
static_assert(api::Thunk<&SetCaretPos>::nargs == 2, "SetCaretPos argument count");
static_assert(api::Thunk<&DestroyCaret>::nargs == 0, "DestroyCaret argument count");
static_assert(api::Thunk<&GetGUIThreadInfo>::nargs == 2, "GetGUIThreadInfo argument count");
static_assert(api::Thunk<&ScrollDC>::nargs == 7, "ScrollDC argument count");
static_assert(api::Thunk<&GrayStringW>::nargs == 9, "GrayStringW argument count");
static_assert(api::Thunk<&InvertRect>::nargs == 2, "InvertRect argument count");
static_assert(api::Thunk<&PaintDesktop>::nargs == 1, "PaintDesktop argument count");
static_assert(api::Thunk<&DrawStateW>::nargs == 10, "DrawStateW argument count");
static_assert(api::Thunk<&DrawTextExW>::nargs == 6, "DrawTextExW argument count");
static_assert(api::Thunk<&DrawTextExA>::nargs == 6, "DrawTextExA argument count");
static_assert(api::Thunk<&DrawCaption>::nargs == 4, "DrawCaption argument count");
static_assert(api::Thunk<&DrawEdge>::nargs == 4, "DrawEdge argument count");
static_assert(api::Thunk<&DrawStateA>::nargs == 10, "DrawStateA argument count");
static_assert(api::Thunk<&DrawFrameControl>::nargs == 4, "DrawFrameControl argument count");
static_assert(api::Thunk<&WindowFromDC>::nargs == 1, "WindowFromDC argument count");
static_assert(api::Thunk<&EnumThreadWindows>::nargs == 3, "EnumThreadWindows argument count");
static_assert(api::Thunk<&GetAncestor>::nargs == 2, "GetAncestor argument count");
static_assert(api::Thunk<&GetCaretPos>::nargs == 1, "GetCaretPos argument count");
static_assert(api::Thunk<&CreateCaret>::nargs == 4, "CreateCaret argument count");
static_assert(api::Thunk<&OpenClipboard>::nargs == 1, "OpenClipboard argument count");
static_assert(api::Thunk<&CloseClipboard>::nargs == 0, "CloseClipboard argument count");
static_assert(api::Thunk<&PostThreadMessageW>::nargs == 4, "PostThreadMessageW argument count");
static_assert(api::Thunk<&GetClipboardSequenceNumber>::nargs == 0, "GetClipboardSequenceNumber argument count");
static_assert(api::Thunk<&SetClipboardData>::nargs == 2, "SetClipboardData argument count");
static_assert(api::Thunk<&GetClipboardData>::nargs == 1, "GetClipboardData argument count");
static_assert(api::Thunk<&RegisterClipboardFormatW>::nargs == 1, "RegisterClipboardFormatW argument count");
static_assert(api::Thunk<&RegisterClipboardFormatA>::nargs == 1, "RegisterClipboardFormatA argument count");
static_assert(api::Thunk<&EnumClipboardFormats>::nargs == 1, "EnumClipboardFormats argument count");
static_assert(api::Thunk<&SetMenuItemInfoW>::nargs == 4, "SetMenuItemInfoW argument count");
static_assert(api::Thunk<&SetMenuItemInfoA>::nargs == 4, "SetMenuItemInfoA argument count");
static_assert(api::Thunk<&GetMenuItemInfoW>::nargs == 4, "GetMenuItemInfoW argument count");
static_assert(api::Thunk<&GetMenuItemInfoA>::nargs == 4, "GetMenuItemInfoA argument count");
static_assert(api::Thunk<&InsertMenuItemW>::nargs == 4, "InsertMenuItemW argument count");
static_assert(api::Thunk<&ModifyMenuW>::nargs == 5, "ModifyMenuW argument count");
static_assert(api::Thunk<&GetMenuInfo>::nargs == 2, "GetMenuInfo argument count");
static_assert(api::Thunk<&SetMenuInfo>::nargs == 2, "SetMenuInfo argument count");
static_assert(api::Thunk<&CheckMenuRadioItem>::nargs == 5, "CheckMenuRadioItem argument count");
static_assert(api::Thunk<&HiliteMenuItem>::nargs == 4, "HiliteMenuItem argument count");
static_assert(api::Thunk<&GetComboBoxInfo>::nargs == 2, "GetComboBoxInfo argument count");
static_assert(api::Thunk<&InsertMenuW>::nargs == 5, "InsertMenuW argument count");
static_assert(api::Thunk<&InsertMenuA>::nargs == 5, "InsertMenuA argument count");
static_assert(api::Thunk<&GetWindowTextW>::nargs == 3, "GetWindowTextW argument count");
static_assert(api::Thunk<&SetPropW>::nargs == 3, "SetPropW argument count");
static_assert(api::Thunk<&EmptyClipboard>::nargs == 0, "EmptyClipboard argument count");
static_assert(api::Thunk<&GetClipboardOwner>::nargs == 0, "GetClipboardOwner argument count");
static_assert(api::Thunk<&GetOpenClipboardWindow>::nargs == 0, "GetOpenClipboardWindow argument count");
static_assert(api::Thunk<&GetClipboardViewer>::nargs == 0, "GetClipboardViewer argument count");
static_assert(api::Thunk<&SetClipboardViewer>::nargs == 1, "SetClipboardViewer argument count");
static_assert(api::Thunk<&ChangeClipboardChain>::nargs == 2, "ChangeClipboardChain argument count");
static_assert(api::Thunk<&UnregisterDeviceNotification>::nargs == 1, "UnregisterDeviceNotification argument count");
static_assert(api::Thunk<&RegisterDeviceNotificationW>::nargs == 3, "RegisterDeviceNotificationW argument count");
static_assert(api::Thunk<&RegisterDeviceNotificationA>::nargs == 3, "RegisterDeviceNotificationA argument count");
static_assert(api::Thunk<&IsClipboardFormatAvailable>::nargs == 1, "IsClipboardFormatAvailable argument count");
static_assert(api::Thunk<&GetRawInputDeviceList>::nargs == 3, "GetRawInputDeviceList argument count");
static_assert(api::Thunk<&GetRawInputBuffer>::nargs == 3, "GetRawInputBuffer argument count");
static_assert(api::Thunk<&GetRawInputDeviceInfoA>::nargs == 4, "GetRawInputDeviceInfoA argument count");
static_assert(api::Thunk<&DefRawInputProc>::nargs == 3, "DefRawInputProc argument count");
static_assert(api::Thunk<&DisableProcessWindowsGhosting>::nargs == 0, "DisableProcessWindowsGhosting argument count");
static_assert(api::Thunk<&LoadCursorFromFileW>::nargs == 1, "LoadCursorFromFileW argument count");
static_assert(api::Thunk<&PrivateExtractIconsW>::nargs == 8, "PrivateExtractIconsW argument count");
static_assert(api::Thunk<&DialogBoxIndirectParamW>::nargs == 5, "DialogBoxIndirectParamW argument count");
static_assert(api::Thunk<&CreateIconFromResourceEx>::nargs == 7, "CreateIconFromResourceEx argument count");
static_assert(api::Thunk<&GetClipboardFormatNameA>::nargs == 3, "GetClipboardFormatNameA argument count");
static_assert(api::Thunk<&TrackPopupMenu>::nargs == 7, "TrackPopupMenu argument count");
static_assert(api::Thunk<&TrackPopupMenuEx>::nargs == 6, "TrackPopupMenuEx argument count");
static_assert(api::Thunk<&EndMenu>::nargs == 0, "EndMenu argument count");
static_assert(api::Thunk<&IsMenu>::nargs == 1, "IsMenu argument count");
static_assert(api::Thunk<&InSendMessage>::nargs == 0, "InSendMessage argument count");
static_assert(api::Thunk<&InvalidateRgn>::nargs == 3, "InvalidateRgn argument count");
static_assert(api::Thunk<&DialogBoxIndirectParamA>::nargs == 5, "DialogBoxIndirectParamA argument count");
static_assert(api::Thunk<&GetDlgItemTextA>::nargs == 4, "GetDlgItemTextA argument count");
static_assert(api::Thunk<&GetKeyState>::nargs == 1, "GetKeyState argument count");
static_assert(api::Thunk<&SetWindowWord>::nargs == 3, "SetWindowWord argument count");
static_assert(api::Thunk<&CallWindowProcW>::nargs == 5, "CallWindowProcW argument count");
static_assert(api::Thunk<&IsWindowUnicode>::nargs == 1, "IsWindowUnicode argument count");
static_assert(api::Thunk<&IsWindowVisible>::nargs == 1, "IsWindowVisible argument count");
static_assert(api::Thunk<&SetProcessDPIAware>::nargs == 0, "SetProcessDPIAware argument count");
static_assert(api::Thunk<&MonitorFromPoint>::nargs == 3, "MonitorFromPoint argument count");
static_assert(api::Thunk<&MonitorFromRect>::nargs == 2, "MonitorFromRect argument count");
static_assert(api::Thunk<&GetMonitorInfoW>::nargs == 2, "GetMonitorInfoW argument count");
static_assert(api::Thunk<&EnumDisplayMonitors>::nargs == 4, "EnumDisplayMonitors argument count");
static_assert(api::Thunk<&EnumDisplayDevicesA>::nargs == 4, "EnumDisplayDevicesA argument count");
static_assert(api::Thunk<&EnumDisplaySettingsA>::nargs == 3, "EnumDisplaySettingsA argument count");
static_assert(api::Thunk<&EnumDisplaySettingsW>::nargs == 3, "EnumDisplaySettingsW argument count");
static_assert(api::Thunk<&ChangeDisplaySettingsA>::nargs == 2, "ChangeDisplaySettingsA argument count");
static_assert(api::Thunk<&ChangeDisplaySettingsW>::nargs == 2, "ChangeDisplaySettingsW argument count");
static_assert(api::Thunk<&ChangeDisplaySettingsExA>::nargs == 5, "ChangeDisplaySettingsExA argument count");
static_assert(api::Thunk<&ChangeDisplaySettingsExW>::nargs == 5, "ChangeDisplaySettingsExW argument count");
static_assert(api::Thunk<&GetDCEx>::nargs == 3, "GetDCEx argument count");
static_assert(api::Thunk<&CreateIconIndirect>::nargs == 1, "CreateIconIndirect argument count");
static_assert(api::Thunk<&DestroyCursor>::nargs == 1, "DestroyCursor argument count");
static_assert(api::Thunk<&GetDisplayConfigBufferSizes>::nargs == 3, "GetDisplayConfigBufferSizes argument count");
static_assert(api::Thunk<&QueryDisplayConfig>::nargs == 6, "QueryDisplayConfig argument count");
static_assert(api::Thunk<&DisplayConfigGetDeviceInfo>::nargs == 1, "DisplayConfigGetDeviceInfo argument count");
static_assert(api::Thunk<&LoadImageA>::nargs == 6, "LoadImageA argument count");
static_assert(api::Thunk<&GetCursor>::nargs == 0, "GetCursor argument count");
static_assert(api::Thunk<&GetScrollInfo>::nargs == 3, "GetScrollInfo argument count");
static_assert(api::Thunk<&DestroyAcceleratorTable>::nargs == 1, "DestroyAcceleratorTable argument count");
static_assert(api::Thunk<&GetNextDlgGroupItem>::nargs == 3, "GetNextDlgGroupItem argument count");
static_assert(api::Thunk<&CallMsgFilterA>::nargs == 2, "CallMsgFilterA argument count");
static_assert(api::Thunk<&CallMsgFilterW>::nargs == 2, "CallMsgFilterW argument count");
static_assert(api::Thunk<&CopyAcceleratorTableA>::nargs == 3, "CopyAcceleratorTableA argument count");
static_assert(api::Thunk<&CreateAcceleratorTableA>::nargs == 2, "CreateAcceleratorTableA argument count");
static_assert(api::Thunk<&CharPrevA>::nargs == 2, "CharPrevA argument count");
static_assert(api::Thunk<&CharPrevExA>::nargs == 4, "CharPrevExA argument count");
static_assert(api::Thunk<&BroadcastSystemMessageA>::nargs == 5, "BroadcastSystemMessageA argument count");
static_assert(api::Thunk<&BroadcastSystemMessageW>::nargs == 5, "BroadcastSystemMessageW argument count");
static_assert(api::Thunk<&BroadcastSystemMessageExA>::nargs == 6, "BroadcastSystemMessageExA argument count");
static_assert(api::Thunk<&BroadcastSystemMessageExW>::nargs == 6, "BroadcastSystemMessageExW argument count");
static_assert(api::Thunk<&GetClipboardFormatNameW>::nargs == 3, "GetClipboardFormatNameW argument count");
static_assert(api::Thunk<&CopyAcceleratorTableW>::nargs == 3, "CopyAcceleratorTableW argument count");
static_assert(api::Thunk<&GetMenuDefaultItem>::nargs == 3, "GetMenuDefaultItem argument count");
static_assert(api::Thunk<&GetDpiForMonitorInternal>::nargs == 4, "GetDpiForMonitorInternal argument count");
static_assert(api::Thunk<&GetProcessDpiAwarenessInternal>::nargs == 2, "GetProcessDpiAwarenessInternal argument count");
static_assert(api::Thunk<&SetProcessDpiAwarenessInternal>::nargs == 1, "SetProcessDpiAwarenessInternal argument count");
