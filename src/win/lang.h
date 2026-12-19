// Windows helpers: the UI language (for "automatic" when the phone's language is not German) and a held Ctrl key.
#pragma once

namespace WinLang
{
	bool GermanWindows();
	// Ctrl is held while the game window has the focus (the phone passes only its six keys to apps)
	bool CtrlHeld();
}
