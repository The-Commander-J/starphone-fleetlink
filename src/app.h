// The Arcade app: a list of the titles in its folder, and the chosen one on a canvas page with the key prompts below.
//
// Everything runs on one thread of its own (Run); the phone's events only go into a queue. The title runs at its own
// speed (about 60 pictures a second); every second picture goes to the phone, which draws about 15 a second.
#pragma once

#include "core/image.h"
#include "engine.h"
#include "screen.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Arcade
{
	inline constexpr const char* kAppId = "thecommanderj.arcade";
	inline constexpr int         kSoundRate = 48000;

	// what the app needs from the phone; called from the app's thread
	class Phone
	{
	public:
		virtual ~Phone() = default;
		virtual void SetPage(const std::string& a_json) = 0;
		virtual void SetImage(const std::string& a_name, const uint8_t* a_rgba, int a_w, int a_h) = 0;
		virtual void CanvasSize(int& a_w, int& a_h) = 0;
		virtual bool German() = 0;
		virtual void Log(const std::string& a_text) = 0;
	};

	// keys and controller, read directly: the phone only reports presses, not what is held
	class Pads
	{
	public:
		struct State
		{
			uint32_t buttons = 0;     // Button bits held now
			uint32_t recent = 0;      // held now or a moment ago
			bool     leave = false;   // the controller's way out (left trigger)
			bool     padBack = false; // the controller's B (which the phone reports as Back) now or a moment ago
		};
		virtual ~Pads() = default;
		virtual void  Capture(bool a_on) = 0;  // on: the used keys do not reach the game
		virtual State Read() = 0;
	};

	class Speaker
	{
	public:
		virtual ~Speaker() = default;
		virtual bool   Open() = 0;   // stereo, 16 bits, kSoundRate
		virtual void   Close() = 0;
		virtual double Queued() = 0;  // seconds of sound not played yet
		virtual void   Play(const int16_t* a_samples, std::size_t a_frames) = 0;
	};

	struct Event
	{
		int         type = 0;  // STARPHONE_EVENT_*
		std::string target;
		int         key = 0;
	};

	class App
	{
	public:
		App(Phone& a_phone, Pads& a_pads, Speaker& a_speaker, std::filesystem::path a_folder);
		~App();

		int  OnEvent(Event a_event);              // the phone's thread; 1 = key used
		void OnGameFrame(bool a_menu);            // the game's thread; a_menu: a menu is over the game, the title waits

	private:
		using Clock = std::chrono::steady_clock;

		struct Title
		{
			std::filesystem::path file;
			std::string           name;
		};

		// since the last line in the log
		struct Counter
		{
			Clock::time_point since = Clock::now();
			uint64_t          gameFrames = 0;
			int               frames = 0, handed = 0, dropped = 0, dry = 0;
			double            runMs = 0, runMax = 0, handMs = 0, handMax = 0;
		};

		void Run();
		void Handle(const Event& a_event);
		void OnKey(int a_key);

		void ReadTitles();
		void ListPage();
		void Start(std::size_t a_index);
		void Resume();
		void Pause();
		void Leave();
		void SaveBattery();
		std::filesystem::path BatteryFile() const;

		uint32_t Buttons();
		void     Step(Clock::time_point a_now);
		void     Sound();
		void     DrawPrompts();
		void     Hand();
		void     LogCounter();
		void     ResetCounter();

		std::string T(const char* a_de, const char* a_en) const { return m_german ? a_de : a_en; }

		Phone&                m_phone;
		Pads&                 m_pads;
		Speaker&              m_speaker;
		std::filesystem::path m_folder;

		std::mutex              m_lock;  // m_events
		std::condition_variable m_wake;
		std::vector<Event>      m_events;
		std::atomic<bool>       m_quit{ false }, m_playing{ false }, m_menu{ false };
		std::atomic<uint64_t>   m_gameFrames{ 0 };

		// the app's thread only
		bool                    m_german = true, m_shown = false, m_running = false, m_soundOpen = false;
		int                     m_volume = 1;  // 0 off, 1 low, 2 full
		std::vector<Title>      m_titles;
		std::unique_ptr<Engine> m_engine;
		Title                   m_title;  // of m_engine
		std::string             m_battery, m_note;
		std::vector<uint32_t>   m_before;  // the picture before the current one
		std::vector<int16_t>    m_sound;
		Screen                  m_screen;
		Image                   m_canvas;
		int                     m_w = 0, m_h = 0, m_boxH = 0;
		Clock::time_point       m_next{}, m_pulseUntil[6]{}, m_batteryCheck{};
		uint64_t                m_frame = 0;
		Counter                 m_count;

		std::thread m_thread;
	};
}
