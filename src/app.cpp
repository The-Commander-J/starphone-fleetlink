#include "app.h"

#include "StarPhoneAPI.h"
#include "core/canvas.h"
#include "core/util.h"

#include <algorithm>
#include <cstdio>
#include <system_error>
#include <utility>

namespace Arcade
{
	using namespace std::chrono_literals;

	namespace
	{
		constexpr Rgb kBack{ 11, 16, 22 }, kInk{ 226, 232, 238 }, kLine{ 46, 58, 70 };

		constexpr const char* kScreen = "screen";
		constexpr std::size_t kMaxCartridge = 32u << 20;  // the largest there is
		constexpr double      kSoundAhead = 0.07;         // seconds of sound waiting: enough for a late frame
		constexpr auto        kPulse = 120ms;             // how long a press counts that only the phone reported

		std::string Num(double a_v, int a_digits = 1)
		{
			char buf[32];
			std::snprintf(buf, sizeof(buf), "%.*f", a_digits, a_v);
			return buf;
		}

		double Ms(std::chrono::steady_clock::duration a_d) { return std::chrono::duration<double, std::milli>(a_d).count(); }

		// the key prompts at the bottom, as in the other apps (8 % of the full screen, 1.5 % gap)
		struct Bar
		{
			int   top, height;
			float font;
			explicit Bar(int a_h)
			{
				const float full = float(a_h) / 0.9235f;
				height = int(full * 0.08f);
				top = a_h - height - int(full * 0.015f);
				font = std::min(std::max(12.0f, full * 0.034f), 20.0f * std::max(0.6f, float(top) / 500.0f));
			}
		};
	}

	App::App(Phone& a_phone, Pads& a_pads, Speaker& a_speaker, std::filesystem::path a_folder) :
		m_phone(a_phone), m_pads(a_pads), m_speaker(a_speaker), m_folder(std::move(a_folder))
	{
		m_thread = std::thread([this]() { Run(); });
	}

	App::~App()
	{
		{
			std::lock_guard lk(m_lock);
			m_quit = true;
		}
		m_wake.notify_one();
		if (m_thread.joinable()) m_thread.join();
	}

	int App::OnEvent(Event a_event)
	{
		const int used = a_event.type == STARPHONE_EVENT_KEY && m_playing.load() ? 1 : 0;
		{
			std::lock_guard lk(m_lock);
			m_events.push_back(std::move(a_event));
		}
		m_wake.notify_one();
		return used;
	}

	void App::OnGameFrame(bool a_menu)
	{
		m_gameFrames.fetch_add(1, std::memory_order_relaxed);
		m_menu = a_menu;
	}

	void App::Run()
	{
		m_german = m_phone.German();
		ReadTitles();
		ListPage();
		for (;;) {
			std::vector<Event> events;
			{
				std::unique_lock lk(m_lock);
				const auto       ready = [this]() { return m_quit.load() || !m_events.empty(); };
				if (m_running) m_wake.wait_until(lk, m_next, ready);
				else m_wake.wait(lk, ready);
				if (m_quit) break;
				events.swap(m_events);
			}
			for (const auto& e : events) Handle(e);
			if (m_running) Step(Clock::now());
		}
		Pause();
	}

	void App::Handle(const Event& a_e)
	{
		switch (a_e.type) {
		case STARPHONE_EVENT_OPEN:
			m_shown = true;
			if (m_playing) Resume();
			else ReadTitles(), ListPage();
			break;
		case STARPHONE_EVENT_CLOSE:
			m_shown = false;
			Pause();
			break;
		case STARPHONE_EVENT_KEY:
			if (m_playing) OnKey(a_e.key);
			break;
		case STARPHONE_EVENT_LINK:
			if (a_e.target.starts_with("title:")) Start(std::size_t(std::atoi(a_e.target.c_str() + 6)));
			else if (a_e.target.starts_with("volume:")) {
				m_volume = std::clamp(std::atoi(a_e.target.c_str() + 7), 0, 2);
				ListPage();
			}
			break;
		default: break;
		}
	}

	// ---- the list ----

	void App::ReadTitles()
	{
		m_titles.clear();
		std::error_code ec;
		for (std::filesystem::directory_iterator it(m_folder / "Titles", ec), end; !ec && it != end; it.increment(ec)) {
			std::error_code   fileEc;
			const std::string ext = Lower(Utf8(it->path().extension()));
			if (!it->is_regular_file(fileEc) || (ext != ".gb" && ext != ".gbc" && ext != ".gba")) continue;
			std::string name = Utf8(it->path().stem());
			// "Name (Europe) [!]": the notes in brackets are for file managers
			if (const auto at = name.find_first_of("(["); at != std::string::npos && at > 0) name = name.substr(0, at);
			m_titles.push_back({ it->path(), Collapse(name) });
		}
		std::sort(m_titles.begin(), m_titles.end(), [](const Title& a, const Title& b) { return Lower(a.name) < Lower(b.name); });
	}

	void App::ListPage()
	{
		std::string j = "{\"id\":\"list\",\"title\":\"Arcade\",\"blocks\":[";
		if (!m_note.empty()) j += "{\"p\":" + Json(m_note) + "},";
		if (m_titles.empty()) j += "{\"p\":" + Json(T("Keine Titel vorhanden.", "No titles available.")) + "},";
		for (std::size_t i = 0; i < m_titles.size(); ++i) {
			j += "{\"link\":" + Json(m_titles[i].name) + ",\"to\":\"title:" + std::to_string(i) + "\",\"icon\":\"E7FC\"";
			if (m_engine && m_titles[i].file == m_title.file) j += ",\"sub\":" + Json(T("Angehalten", "Paused"));
			j += "},";
		}
		j += "{\"hr\":true},{\"choice\":[" + Json(T("Aus", "Off")) + "," + Json(T("Leise", "Low")) + "," + Json(T("Laut", "Loud")) +
		     "],\"to\":\"volume:{i}\",\"selected\":" + std::to_string(m_volume) + ",\"label\":" + Json(T("Ton", "Sound")) + "}]}";
		m_phone.SetPage(j);
	}

	// ---- a title starts, waits, ends ----

	std::filesystem::path App::BatteryFile() const
	{
		return m_folder / "Memory" / PathFromUtf8(Utf8(m_title.file.filename()) + ".sav");
	}

	void App::Start(std::size_t a_index)
	{
		if (a_index >= m_titles.size() || m_playing) return;
		m_note.clear();
		if (!m_engine || m_title.file != m_titles[a_index].file) {
			m_engine.reset();
			m_title = m_titles[a_index];
			const auto rom = ReadFile(m_title.file, kMaxCartridge);
			m_battery = ReadFile(BatteryFile(), 1u << 20).value_or("");
			auto engine = std::make_unique<Engine>();
			if (!rom || !engine->Load(*rom, m_battery)) {
				m_phone.Log("cannot start " + Utf8(m_title.file.filename()) + (rom ? ": not a cartridge mGBA knows" : ": not readable or too large"));
				m_note = m_title.name + ": " + T("Titel nicht lesbar.", "This title cannot be read.");
				ListPage();
				return;
			}
			m_engine = std::move(engine);
			m_battery = m_engine->Battery();
			m_before.clear();
			m_phone.Log("start " + Utf8(m_title.file.filename()) + " (" + std::to_string(m_engine->W()) + " x " + std::to_string(m_engine->H()) + ", " +
			            Num(m_engine->FramesPerSecond(), 2) + " pictures/s, memory " + std::to_string(m_battery.size()) + " bytes)");
		}
		m_playing = true;
		Resume();
		m_phone.SetPage("{\"id\":\"play\",\"title\":\"Arcade\",\"anim\":\"push\",\"canvas\":\"mem:" + std::string(kScreen) + "\"}");
	}

	void App::Resume()
	{
		if (m_running || !m_engine) return;
		m_phone.CanvasSize(m_w, m_h);
		m_boxH = std::max(16, Bar(m_h).top - 4);
		DrawPrompts();
		Hand();
		m_pads.Capture(true);
		m_soundOpen = m_volume > 0 && m_speaker.Open();
		if (m_volume > 0 && !m_soundOpen) m_phone.Log("sound: no output, playing without");
		for (auto& p : m_pulseUntil) p = {};
		m_running = true;
		m_next = Clock::now();
		m_batteryCheck = m_next + 5s;
		ResetCounter();
	}

	void App::Pause()
	{
		if (!m_running) return;
		LogCounter();
		m_running = false;
		m_pads.Capture(false);
		if (m_soundOpen) m_speaker.Close();
		m_soundOpen = false;
		SaveBattery();
	}

	void App::Leave()
	{
		Pause();
		m_playing = false;
		ListPage();
	}

	// the cartridge's own memory (high scores, progress), written when it changed
	void App::SaveBattery()
	{
		if (!m_engine) return;
		std::string now = m_engine->Battery();
		if (now.empty() || now == m_battery) return;
		std::error_code ec;
		const auto      file = BatteryFile();
		auto            fresh = file;
		fresh += ".new";
		std::filesystem::create_directories(file.parent_path(), ec);
		if (!WriteFile(fresh, now)) {
			m_phone.Log("memory: cannot write " + Utf8(fresh));
			return;
		}
		std::filesystem::rename(fresh, file, ec);  // the old file stays whole until the new one is complete
		if (ec) {
			m_phone.Log("memory: cannot replace " + Utf8(file) + ": " + std::to_string(ec.value()));
			return;
		}
		m_battery = std::move(now);
	}

	// ---- keys ----

	void App::OnKey(int a_key)
	{
		// The keys are read directly (Buttons); this is for what only the phone sees: a controller without XInput.
		static constexpr uint32_t kBits[6] = { kUp, kDown, kLeft, kRight, kA, kB };
		if (a_key < STARPHONE_KEY_UP || a_key > STARPHONE_KEY_BACK) return;
		const Pads::State s = m_pads.Read();
		if (a_key == STARPHONE_KEY_BACK) {
			if (!s.padBack) Leave();  // the controller's B belongs to the title, the keyboard's Back leaves
			return;
		}
		const int i = a_key - STARPHONE_KEY_UP;
		if (!(s.recent & kBits[i])) m_pulseUntil[i] = Clock::now() + kPulse;
	}

	uint32_t App::Buttons()
	{
		const Pads::State s = m_pads.Read();
		if (s.leave) {
			Leave();
			return 0;
		}
		static constexpr uint32_t kBits[6] = { kUp, kDown, kLeft, kRight, kA, kB };
		uint32_t                  out = s.buttons;
		const auto                now = Clock::now();
		for (int i = 0; i < 6; ++i)
			if (now < m_pulseUntil[i]) out |= kBits[i];
		// a real pad cannot press both ways at once; some titles break on it
		if ((out & (kLeft | kRight)) == (kLeft | kRight)) out &= ~uint32_t(kLeft | kRight);
		if ((out & (kUp | kDown)) == (kUp | kDown)) out &= ~uint32_t(kUp | kDown);
		return out;
	}

	// ---- running ----

	void App::Step(Clock::time_point a_now)
	{
		if (a_now < m_next) return;  // woken by an event
		const auto length = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / m_engine->FramesPerSecond()));
		if (m_menu) {  // a menu is over the game: wait
			m_next = a_now + 50ms;
			return;
		}
		if (a_now - m_next > 6 * length) {  // far behind (loading, a stutter): go on from here instead of racing
			m_count.dropped += int((a_now - m_next) / length);
			m_next = a_now;
		}
		while (m_next <= a_now) {
			const uint32_t buttons = Buttons();
			if (!m_running) return;  // left
			const auto from = Clock::now();
			m_before = m_engine->Picture();
			m_engine->Frame(buttons);
			const double ms = Ms(Clock::now() - from);
			m_count.runMs += ms, m_count.runMax = std::max(m_count.runMax, ms);
			++m_count.frames, ++m_frame;
			m_next += length;
			Sound();
			if (m_frame % 2 == 0 && m_next > a_now) Hand();
		}
		if (a_now >= m_batteryCheck) {
			m_batteryCheck = a_now + 5s;
			SaveBattery();
			LogCounter();
			ResetCounter();
		}
	}

	void App::Sound()
	{
		m_sound.clear();
		double rate = kSoundRate;
		double queued = 0;
		if (m_soundOpen) {
			// the PC's sound clock and ours differ a little: up to 0.5 % more or fewer samples keep the queue even
			queued = m_speaker.Queued();
			rate *= 1.0 + std::clamp((kSoundAhead - queued) / kSoundAhead, -1.0, 1.0) * 0.005;
		}
		m_engine->TakeSound(m_sound, rate);
		if (!m_soundOpen || m_sound.empty()) return;
		if (queued <= 0.0) {
			++m_count.dry;
			const std::vector<int16_t> silence(std::size_t(kSoundAhead * kSoundRate) * 2);
			m_speaker.Play(silence.data(), silence.size() / 2);
		} else if (queued > kSoundAhead * 3) return;  // too far ahead: leave this bit out
		if (m_volume == 1)
			for (auto& v : m_sound) v = int16_t(v * 2 / 5);
		m_speaker.Play(m_sound.data(), m_sound.size() / 2);
	}

	// ---- drawing ----

	void App::DrawPrompts()
	{
		Canvas     c(m_w, m_h);
		const Bar  bar(m_h);
		const int  pad = int(float(m_w) * 24.0f / 636.0f);
		const auto prompts = std::vector<std::pair<std::string, std::string>>{ { "Enter", "A" }, { T("Leertaste", "Space"), "B" }, { "Tab", "Start" },
			{ T("R\xC3\xBC" "cktaste", "Backspace"), T("Zur\xC3\xBC" "ck", "Back") } };
		c.Fill(0, 0, m_w, m_h, kBack);
		float pf = bar.font;
		auto  width = [&](float f) {
			int w = 0;
			for (const auto& [key, label] : prompts) w += c.TextWidth(label, f) + c.TextWidth(key, f * 0.85f) + int(f * 0.8f) + int(f * 0.4f) + int(f * 1.1f);
			return w;
		};
		while (pf > 8.0f && width(pf) > m_w - 2 * pad) pf *= 0.94f;
		c.Fill(pad, bar.top, m_w - 2 * pad, 1, kLine);
		const int boxH = int(pf * 1.45f), by = bar.top + (bar.height - boxH) / 2;
		int       x = m_w - pad;
		for (auto it = prompts.rbegin(); it != prompts.rend(); ++it) {
			x -= c.TextWidth(it->second, pf);
			c.Text(x, by + int(pf * 0.2f), it->second, pf, kInk);
			const int kw = c.TextWidth(it->first, pf * 0.85f) + int(pf * 0.8f);
			x -= kw + int(pf * 0.4f);
			c.Frame(x, by, kw, boxH, 2, kInk);
			c.Text(x + int(pf * 0.4f), by + int(pf * 0.28f), it->first, pf * 0.85f, kInk);
			x -= int(pf * 1.1f);
		}
		m_canvas = c.Take();
	}

	void App::Hand()
	{
		const auto from = Clock::now();
		m_screen.Draw(m_canvas, m_boxH, m_engine->Picture(), m_before, m_engine->W(), m_engine->H());
		m_phone.SetImage(kScreen, m_canvas.rgba.data(), m_w, m_h);
		const double ms = Ms(Clock::now() - from);
		++m_count.handed, m_count.handMs += ms, m_count.handMax = std::max(m_count.handMax, ms);
	}

	// ---- measuring ----

	void App::ResetCounter()
	{
		m_count = {};
		m_count.gameFrames = m_gameFrames.load();
	}

	void App::LogCounter()
	{
		const double s = std::chrono::duration<double>(Clock::now() - m_count.since).count();
		if (s < 1.0 || !m_count.frames) return;
		m_phone.Log("title " + Num(m_count.frames / s) + " pictures/s, to the phone " + Num(m_count.handed / s) + "/s, game " +
		            Num(double(m_gameFrames.load() - m_count.gameFrames) / s, 0) + " frames/s; one picture " + Num(m_count.runMs / m_count.frames, 2) +
		            " ms (max " + Num(m_count.runMax, 2) + "), handing over " + Num(m_count.handMs / std::max(1, m_count.handed), 2) + " ms (max " +
		            Num(m_count.handMax, 2) + "), left out " + std::to_string(m_count.dropped) + ", sound ran dry " + std::to_string(m_count.dry) +
		            " times, queue " + Num(m_soundOpen ? m_speaker.Queued() * 1000 : 0, 0) + " ms");
	}
}
