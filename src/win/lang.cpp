#include "win/lang.h"

#ifndef NOMINMAX
#	define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace WinLang
{
	bool GermanWindows() { return (GetUserDefaultUILanguage() & 0x3FF) == LANG_GERMAN; }

	bool CtrlHeld()
	{
		DWORD pid = 0;
		const HWND fg = GetForegroundWindow();
		if (!fg || !GetWindowThreadProcessId(fg, &pid) || pid != GetCurrentProcessId()) return false;
		return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
	}
}
