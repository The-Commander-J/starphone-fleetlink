// The keyboard and the controller while a title runs, read directly (held keys, several at once). A message hook on
// the game window's thread keeps the used keys away from the game, as StarPhone Notes does. No game headers here:
// <windows.h> does not mix with CommonLibSF.
#pragma once

#include "app.h"

#include <chrono>
#include <functional>

namespace Arcade
{
	class WinPads : public Pads
	{
	public:
		explicit WinPads(std::function<void(const std::string&)> a_log) : m_log(std::move(a_log)) {}

		void  Capture(bool a_on) override;
		State Read() override;

	private:
		using Clock = std::chrono::steady_clock;

		std::function<void(const std::string&)> m_log;
		bool              m_on = false, m_padSeen = false;
		int               m_pad = -1;            // the XInput slot in use
		Clock::time_point m_padSearch{};         // asking an empty slot is slow: only now and then
		uint32_t          m_blocked = 0;         // held since before the title came up: not its presses
		Clock::time_point m_last[10]{}, m_lastPadBack{};
	};
}
