// The PC mouse while a page is on the phone: moves, the left button and the wheel go to the page and not to the game.
// A message hook on the game window's thread, as StarPhone Notes does for the keyboard. Windows only, no game headers.
#pragma once

#include <functional>
#include <string>

namespace NetView::Mouse
{
	struct State
	{
		int  dx = 0, dy = 0;  // moved since the last Take, in mouse counts
		int  wheel = 0;       // notches * 120, up is positive
		int  pressed = 0, released = 0;  // left button, since the last Take
		bool any = false;
	};

	// a_wake is called on the game window's thread when something came in: must be quick
	void  Capture(bool a_on, const std::function<void()>& a_wake, const std::function<void(const std::string&)>& a_log);
	State Take();
}
