#include "win/mouse.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <mutex>

namespace NetView::Mouse
{
	namespace
	{
		std::mutex            g_lock;  // g_state, g_wake
		State                 g_state;
		std::function<void()> g_wake;
		std::atomic_bool      g_on{ false };
		std::atomic_bool      g_down{ false };  // the page has the left button down: its release belongs to the page
		HHOOK                 g_hook = nullptr;

		// true: the event was for the page
		bool OnRaw(const RAWMOUSE& a_m)
		{
			const USHORT b = a_m.usButtonFlags;
			const bool   on = g_on.load();
			if (!on && !(g_down.load() && (b & RI_MOUSE_LEFT_BUTTON_UP))) return false;
			std::lock_guard lk(g_lock);
			if (!(a_m.usFlags & MOUSE_MOVE_ABSOLUTE)) g_state.dx += a_m.lLastX, g_state.dy += a_m.lLastY;
			if (on && (b & RI_MOUSE_LEFT_BUTTON_DOWN)) g_down = true, ++g_state.pressed;
			if (b & RI_MOUSE_LEFT_BUTTON_UP) {
				if (!g_down.exchange(false)) return false;  // pressed before the page was there: the game gets the release
				++g_state.released;
			}
			if (b & RI_MOUSE_WHEEL) g_state.wheel += SHORT(a_m.usButtonData);
			// the release of another button goes on to the game: nothing stays pressed there
			if (b & (RI_MOUSE_RIGHT_BUTTON_UP | RI_MOUSE_MIDDLE_BUTTON_UP | RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP)) return false;
			g_state.any = true;
			if (g_wake) g_wake();
			return true;
		}

		LRESULT CALLBACK OnMessage(int a_code, WPARAM a_remove, LPARAM a_msg)
		{
			if (a_code == HC_ACTION && a_remove == PM_REMOVE && (g_on.load() || g_down.load())) {
				MSG* m = reinterpret_cast<MSG*>(a_msg);
				if (m->message == WM_INPUT) {
					RAWINPUT ri{};
					UINT     size = sizeof(ri);
					if (GetRawInputData(reinterpret_cast<HRAWINPUT>(m->lParam), RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
						ri.header.dwType == RIM_TYPEMOUSE && OnRaw(ri.data.mouse))
						m->message = WM_NULL;
				}
			}
			return CallNextHookEx(nullptr, a_code, a_remove, a_msg);
		}

		struct Found
		{
			HWND hwnd = nullptr;
			LONG area = 0;
		};

		BOOL CALLBACK OnWindow(HWND a_hwnd, LPARAM a_found)
		{
			DWORD pid = 0;
			GetWindowThreadProcessId(a_hwnd, &pid);
			if (pid != GetCurrentProcessId() || !IsWindowVisible(a_hwnd) || GetWindow(a_hwnd, GW_OWNER)) return TRUE;
			RECT r{};
			GetWindowRect(a_hwnd, &r);
			auto*      f = reinterpret_cast<Found*>(a_found);
			const LONG area = (r.right - r.left) * (r.bottom - r.top);
			if (area > f->area) f->hwnd = a_hwnd, f->area = area;
			return TRUE;
		}
	}

	void Capture(bool a_on, const std::function<void()>& a_wake, const std::function<void(const std::string&)>& a_log)
	{
		if (a_on && !g_hook) {
			Found f;
			EnumWindows(&OnWindow, reinterpret_cast<LPARAM>(&f));
			if (f.hwnd) g_hook = SetWindowsHookExW(WH_GETMESSAGE, &OnMessage, nullptr, GetWindowThreadProcessId(f.hwnd, nullptr));
			a_log(g_hook ? "mouse: hook on the game window's thread" : f.hwnd ? "mouse: no hook, error " + std::to_string(GetLastError()) : "mouse: no game window found");
		}
		{
			std::lock_guard lk(g_lock);
			g_state = {};
			g_wake = a_wake;
		}
		g_on = a_on && g_hook;
	}

	State Take()
	{
		std::lock_guard lk(g_lock);
		State           out = g_state;
		g_state = {};
		return out;
	}
}
