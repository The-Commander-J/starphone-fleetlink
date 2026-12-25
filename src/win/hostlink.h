// The plugin's end of the page host (host/main.cpp): starts the program, sends it commands, takes its pictures.
// Windows only, no game headers (<windows.h> does not mix with CommonLibSF). Used by one thread, except Wake().
#pragma once

#include "shared/link.h"

#include <functional>
#include <string>

namespace NetView
{
	class HostLink
	{
	public:
		// a_exe: full path of NetViewHost.exe; a_log may be called from Start and Take
		HostLink(std::wstring a_exe, std::function<void(const std::string&)> a_log);
		~HostLink();
		HostLink(const HostLink&) = delete;
		HostLink& operator=(const HostLink&) = delete;

		// the program with a picture of a_w x a_h; false when it could not be started (Error says why)
		bool Start(int a_w, int a_h);
		void Stop();
		bool Running();  // started and not ended by itself
		int  W() const { return m_w; }
		int  H() const { return m_h; }
		const std::string& Error() const { return m_error; }

		void Send(Link::Cmd a_cmd, int a_a = 0, int a_b = 0, const std::string& a_text = {});
		bool Take(Link::Packet& a_out);

		// the newest picture if there is a new one (valid until the next call), else nullptr; a_ageMs: how long ago the
		// host got it
		const uint8_t* Picture(double& a_ageMs);

		uint64_t Pictures() const { return m_shared ? m_shared->pictures.load() : 0; }
		uint64_t WorkMicros() const { return m_shared ? m_shared->workMicros.load() : 0; }

		// waits for a picture, a message or Wake()
		void Wait(unsigned a_ms);
		void Wake();

	private:
		bool Launch(const std::wstring& a_args);

		std::wstring                            m_exe;
		std::function<void(const std::string&)> m_log;
		std::string                             m_error;
		Link::Shared*                           m_shared = nullptr;
		void *                                  m_map = nullptr, *m_toHost = nullptr, *m_toPlugin = nullptr, *m_wake = nullptr, *m_process = nullptr;
		int                                     m_w = 0, m_h = 0, m_run = 0;
		uint32_t                                m_slot = 2;
		uint64_t                                m_startedAt = 0;
	};
}
