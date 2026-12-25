// The NetView app: a start page in the phone's own style, and web pages drawn by the page host (win/hostlink.h) as a
// canvas page with a pointer and the key prompts. Measures how many pictures a second reach the phone.
//
// All work runs on one thread of its own (Run); the phone's events only go into a queue.
#pragma once

#include "core/canvas.h"
#include "win/hostlink.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace NetView
{
	inline constexpr const char* kAppId = "thecommanderj.netview";

	// what the app needs from the phone; called from the app's thread
	class Phone
	{
	public:
		virtual ~Phone() = default;
		virtual void SetPage(const std::string& a_json) = 0;
		virtual void SetImage(const std::string& a_name, const uint8_t* a_rgba, int a_w, int a_h) = 0;
		virtual void Keyboard(const std::string& a_tag, const std::string& a_hint) = 0;
		virtual void CanvasSize(int& a_w, int& a_h) = 0;
		virtual bool German() = 0;
		virtual void Log(const std::string& a_text) = 0;
	};

	struct Event
	{
		int         type = 0;  // STARPHONE_EVENT_*
		std::string target, text;
		int         key = 0, value = 0;
	};

	class App
	{
	public:
		App(Phone& a_phone, std::wstring a_hostExe);
		~App();

		int  OnEvent(Event a_event);  // the phone's thread; 1 = key used
		void OnGameFrame() { m_gameFrames.fetch_add(1, std::memory_order_relaxed); }

		bool Measuring() const { return m_bench.load() != 0; }

	private:
		using Clock = std::chrono::steady_clock;

		// counts between two moments, for the log and the measurement
		struct Counter
		{
			Clock::time_point since = Clock::now();
			uint64_t          gameFrames = 0, hostPictures = 0, hostMicros = 0;
			int               shown = 0;           // page pictures handed to the phone
			double            handMs = 0, handMax = 0, ageMs = 0;
			int               handed = 0;          // all pictures handed over (also for the pointer)
		};
		struct Rates
		{
			double seconds = 0, game = 0, host = 0, shown = 0, hostMs = 0, handMs = 0, handMax = 0, ageMs = 0;
		};

		void Run();
		void Handle(const Event& a_event);
		void HandleHost(const Link::Packet& a_p);
		void OnKey(int a_key);
		void TakeMouse();
		void MovePointer(float a_dx, float a_dy);
		void Click(bool a_down);

		void StartPage();
		void OpenWeb(const std::string& a_address);
		void LeaveWeb();
		void Show(bool a_on);
		void Fail(const std::string& a_line, const std::string& a_detail);

		void  Draw();
		void  DrawBase();
		void  Hand();
		void  Reset(Counter& a_c);
		Rates Read(const Counter& a_c);
		void  LogRates(const char* a_what, const Rates& a_r);
		void  BenchStep();

		std::string T(const char* a_de, const char* a_en) const { return m_german ? a_de : a_en; }

		Phone&     m_phone;
		HostLink   m_host;
		std::mutex m_lock;  // m_events
		std::vector<Event>    m_events;
		std::atomic<bool>     m_quit{ false }, m_web{ false };
		std::atomic<int>      m_bench{ 0 };
		std::atomic<uint64_t> m_gameFrames{ 0 };

		// the app's thread only
		bool              m_german = true, m_open = false, m_ready = false, m_havePicture = false, m_dirty = false, m_down = false;
		int               m_w = 0, m_h = 0, m_webH = 0, m_method = Link::kMethodCapture;
		float             m_x = 0, m_y = 0;
		int               m_repeat = 0;
		Clock::time_point m_lastKey{}, m_lastClick{}, m_hostSince{}, m_idleSince{}, m_benchUntil{}, m_benchGiveUp{};
		std::string       m_message, m_detail, m_result, m_rateText;
		Image             m_screen;    // page picture + prompts, without the pointer
		std::vector<uint8_t> m_out;    // with it
		Counter           m_total, m_benchCount;
		double            m_benchFps[3] = {};

		std::thread m_thread;
	};
}
