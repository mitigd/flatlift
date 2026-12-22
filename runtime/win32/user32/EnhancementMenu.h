#pragma once
namespace User32 {
void InitializeEnhancementMenu(const char *exe);
void ResetEnhancementInput();
void FlInputClearEvents();
void ClearRawInputEvents();
void TickEnhancementMenu();
}
