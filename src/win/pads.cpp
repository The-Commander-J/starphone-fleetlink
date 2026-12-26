#include "win/pads.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <windows.h>

#include <atomic>

namespace Arcade
{
	namespace
	{
		struct Key
		{
			int      vk;
			uint32_t button;
		};
		constexpr Key kKeys[] = {
			{ VK_UP, kUp }, { VK_DOWN, kDown }, { VK_LEFT, kLeft }, { VK_RIGHT, kRight },
			{ 'W', kUp }, { 'S', kDown }, { 'A', kLeft }, { 'D', kRight },
			{ VK_RETURN, kA }, { 'K', kA }, { VK_SPACE, kB }, { 'J', kB },
			{ VK_TAB, kStart }, { 'X', kSelect }, { 'Q', kL }, { 'E', kR },
		};

		bool IsOurs(UINT a_vk)
		{
			if (a_vk == VK_BACK) return true;
			for (const auto& k : kKeys)
				if (UINT(k.vk) == a_vk) return true;
			return false;
		}

		std::atomic_bool g_on{ false };
		HHOOK            g_hook = nullptr;

		LRESULT CALLBACK OnMessage(int a_code, WPARAM a_remove, LPARAM a_msg)
		{
			if (a_code == HC_ACTION && a_remove == PM_REMOVE && g_on.load()) {
				MSG* m = reinterpret_cast<MSG*>(a_msg);
				if (m->message == WM_INPUT) {
					RAWINPUT ri{};
					UINT     size = sizeof(ri);
					// releases go on to the game: no key stays down there
					if (GetRawInputData(reinterpret_cast<HRAWINPUT>(m->lParam), RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
						ri.header.dwType == RIM_TYPEKEYBOARD && !(ri.data.keyboard.Flags & RI_KEY_BREAK) && IsOurs(ri.data.keyboard.VKey))
						m->message = WM_NULL;
				} else if (m->message == WM_KEYDOWN && IsOurs(UINT(m->wParam))) {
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

		// our window is in front: GetAsyncKeyState also answers for keys typed elsewhere
		bool InFront()
		{
			DWORD pid = 0;
			GetWindowThreadProcessId(GetForegroundWindow(), &pid);
			return pid == GetCurrentProcessId();
		}

		bool Down(int a_vk) { return (GetAsyncKeyState(a_vk) & 0x8000) != 0; }

		// XInput, loaded at run time
		struct XState
		{
			DWORD packet;
			WORD  buttons;
			BYTE  lt, rt;
			SHORT lx, ly, rx, ry;
		};
		using XInputGetState_t = DWORD(WINAPI*)(DWORD, XState*);

		XInputGetState_t XInput()
		{
			static const XInputGetState_t fn = []() -> XInputGetState_t {
				for (const wchar_t* dll : { L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll" }) {
					HMODULE m = GetModuleHandleW(dll);
					if (!m) m = LoadLibraryW(dll);
					if (m)
						if (auto* f = reinterpret_cast<XInputGetState_t>(GetProcAddress(m, "XInputGetState"))) return f;
				}
				return nullptr;
			}();
			return fn;
		}

		constexpr Key kPad[] = {
			{ 0x0001, kUp }, { 0x0002, kDown }, { 0x0004, kLeft }, { 0x0008, kRight },
			{ 0x1000, kA }, { 0x2000, kB }, { 0x4000, kSelect }, { 0x8000, kStart },  // A, B, X, Y
			{ 0x0100, kL }, { 0x0200, kR },
		};
		constexpr BYTE kTrigger = 128;
	}

	void WinPads::Capture(bool a_on)
	{
		if (a_on && !g_hook) {
			Found f;
			EnumWindows(&OnWindow, reinterpret_cast<LPARAM>(&f));
			if (f.hwnd) g_hook = SetWindowsHookExW(WH_GETMESSAGE, &OnMessage, nullptr, GetWindowThreadProcessId(f.hwnd, nullptr));
			m_log(g_hook ? "keys: hook on the game window's thread" : f.hwnd ? "keys: no hook, error " + std::to_string(GetLastError()) : "keys: no game window found");
		}
		m_blocked = 0;
		if (a_on) m_blocked = Read().buttons;
		m_on = a_on;
		g_on = a_on;
	}

	Pads::State WinPads::Read()
	{
		State      s;
		const auto now = Clock::now();
		if (InFront()) {
			if (!Down(VK_MENU))  // Alt + Tab
				for (const auto& k : kKeys)
					if (Down(k.vk)) s.buttons |= k.button;
			if (const auto get = XInput()) {
				XState x{};
				if (m_pad < 0 && now >= m_padSearch) {
					m_padSearch = now + std::chrono::seconds(3);
					for (DWORD i = 0; i < 4 && m_pad < 0; ++i)
						if (get(i, &x) == ERROR_SUCCESS) m_pad = int(i);
					if (m_pad >= 0 && !m_padSeen) m_padSeen = true, m_log("controller in slot " + std::to_string(m_pad));
				}
				if (m_pad >= 0) {
					if (get(DWORD(m_pad), &x) == ERROR_SUCCESS) {
						for (const auto& k : kPad)
							if (x.buttons & k.vk) s.buttons |= k.button;
						if (x.buttons & 0x2000) m_lastPadBack = now;
						s.leave = x.lt >= kTrigger;
					} else m_pad = -1;
				}
			}
		}
		m_blocked &= s.buttons;  // released once: counts again
		constexpr auto kMoment = std::chrono::milliseconds(200);
		for (int i = 0; i < 10; ++i) {
			if (s.buttons & (1u << i)) m_last[i] = now;
			if (now - m_last[i] < kMoment) s.recent |= 1u << i;
		}
		s.padBack = now - m_lastPadBack < kMoment;
		if (m_on) s.buttons &= ~m_blocked;
		return s;
	}
}
