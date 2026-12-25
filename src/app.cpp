#include "app.h"

#include "StarPhoneAPI.h"
#include "core/util.h"
#include "win/mouse.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace NetView
{
	using namespace std::chrono_literals;

	namespace
	{
		constexpr Rgb kBack{ 11, 16, 22 }, kInk{ 226, 232, 238 }, kDim{ 128, 142, 156 }, kLine{ 46, 58, 70 };

		constexpr const char* kYouTube = "https://www.youtube.com/";
		constexpr const char* kTest = "test:";
		constexpr const char* kScreen = "screen";
		constexpr auto        kHostIdle = 3min;  // the host ends when no page was shown for so long

		std::string Num(double a_v, int a_digits = 1)
		{
			char buf[32];
			std::snprintf(buf, sizeof(buf), "%.*f", a_digits, a_v);
			return buf;
		}

		const char* MethodName(int a_method) { return a_method == Link::kMethodCapture ? "capture" : "screencast"; }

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

		// a mouse pointer: rows of (start, length) of the white inside; the dark edge is one pixel around it
		void DrawPointer(uint8_t* a_px, int a_w, int a_h, int a_x, int a_y)
		{
			constexpr int kH = 20;
			auto inside = [](int x, int y) {
				if (x < 0 || y < 0 || y >= kH) return false;
				if (y < 15 && x <= y * 7 / 10 && !(y > 11 && x > 7 - (y - 11) && x < 4)) return true;
				return y >= 12 && x >= 3 + (y - 12) / 2 && x <= 6 + (y - 12) / 2;  // the stem
			};
			for (int y = -1; y <= kH; ++y)
				for (int x = -1; x <= 16; ++x) {
					const int px = a_x + x, py = a_y + y;
					if (px < 0 || py < 0 || px >= a_w || py >= a_h) continue;
					const bool in = inside(x, y);
					if (!in && !inside(x - 1, y) && !inside(x + 1, y) && !inside(x, y - 1) && !inside(x, y + 1)) continue;
					uint8_t* p = a_px + (std::size_t(py) * std::size_t(a_w) + std::size_t(px)) * 4;
					p[0] = p[1] = p[2] = in ? 255 : 10;
				}
		}
	}

	App::App(Phone& a_phone, std::wstring a_hostExe) :
		m_phone(a_phone), m_host(std::move(a_hostExe), [this](const std::string& a) { m_phone.Log(a); })
	{
		m_thread = std::thread([this]() { Run(); });
	}

	App::~App()
	{
		m_quit = true;
		m_host.Wake();
		if (m_thread.joinable()) m_thread.join();
	}

	int App::OnEvent(Event a_event)
	{
		const int used = a_event.type == STARPHONE_EVENT_KEY && m_web.load() ? 1 : 0;
		{
			std::lock_guard lk(m_lock);
			m_events.push_back(std::move(a_event));
		}
		m_host.Wake();
		return used;
	}

	void App::Run()
	{
		m_german = m_phone.German();
		StartPage();
		while (!m_quit) {
			m_host.Wait(m_web ? 100 : 500);
			std::vector<Event> events;
			{
				std::lock_guard lk(m_lock);
				events.swap(m_events);
			}
			for (const auto& e : events) Handle(e);
			Link::Packet p;
			while (m_host.Take(p)) HandleHost(p);

			const auto now = Clock::now();
			if (m_web && m_message.empty()) {
				if (!m_host.Running()) Fail(T("Verbindung getrennt", "Connection lost"), m_host.Error());
				else if (!m_ready && now - m_hostSince > 20s) Fail(T("Keine Antwort", "No answer"), "NetViewHost.exe");
			}
			if (m_web) {
				TakeMouse();
				Draw();
				if (now - m_total.since >= 5s) {
					const Rates r = Read(m_total);
					if (m_havePicture) LogRates("page", r);
					const std::string text = Num(r.shown, 0) + "/s";
					if (text != m_rateText) m_rateText = text, m_dirty = true, DrawBase();
					Reset(m_total);
				}
			} else if (!m_open && m_host.W() && now - m_idleSince > kHostIdle && m_host.Running()) {
				m_phone.Log("host: not needed for a while, closing it");
				m_host.Stop();
				m_ready = false;
			}
			if (m_bench) BenchStep();
		}
		Mouse::Capture(false, {}, [](const std::string&) {});
		m_host.Stop();
	}

	void App::Handle(const Event& a_e)
	{
		// everything but the timer-like traffic: shows what newer phones send (for the mouse)
		if (a_e.type != STARPHONE_EVENT_KEY || a_e.key > STARPHONE_KEY_BACK || a_e.key < STARPHONE_KEY_UP)
			m_phone.Log("event " + std::to_string(a_e.type) + " target '" + a_e.target.substr(0, 40) + "' key " + std::to_string(a_e.key) + " value " + std::to_string(a_e.value));
		switch (a_e.type) {
		case STARPHONE_EVENT_OPEN:
			m_open = true;
			if (m_web) Show(true);
			else StartPage();
			break;
		case STARPHONE_EVENT_CLOSE:
			m_open = false;
			m_idleSince = Clock::now();
			if (m_bench) m_bench = 0, m_result = T("Messung abgebrochen", "Measurement cancelled"), LeaveWeb();
			else if (m_web) Show(false);
			break;
		case STARPHONE_EVENT_KEY:
			if (m_web) OnKey(a_e.key);
			break;
		case STARPHONE_EVENT_TEXT:
			if (a_e.target == "type" && a_e.value == 1 && !a_e.text.empty()) m_host.Send(Link::Cmd::kText, 0, 0, a_e.text);
			break;
		case STARPHONE_EVENT_LINK:
			if (a_e.target == "youtube") OpenWeb(kYouTube);
			else if (a_e.target == "test") OpenWeb(kTest);
			else if (a_e.target.starts_with("open:https://")) OpenWeb(a_e.target.substr(5));
			else if (a_e.target == "way:0" || a_e.target == "way:1") {
				m_method = a_e.target == "way:0" ? Link::kMethodCapture : Link::kMethodCast;
				m_host.Send(Link::Cmd::kMethod, m_method);
				StartPage();
			} else if (a_e.target == "bench") {
				m_phone.Log("measurement: start");
				m_benchFps[1] = m_benchFps[2] = 0;
				m_host.Stop();  // the first part measures without it
				m_ready = false;
				m_result = T("Messung läuft …", "Measuring …");
				StartPage();
				Reset(m_benchCount);
				m_benchUntil = Clock::now() + 6s;
				m_bench = 1;
			}
			break;
		default: break;
		}
	}

	void App::HandleHost(const Link::Packet& a_p)
	{
		switch (Link::Msg(a_p.type)) {
		case Link::Msg::kLog: m_phone.Log(std::string("host: ") + a_p.text); break;
		case Link::Msg::kReady:
			m_ready = true;
			m_phone.Log("host: ready after " + Num(std::chrono::duration<double>(Clock::now() - m_hostSince).count()) + " s");
			break;
		case Link::Msg::kNoRuntime: Fail(T("WebView2-Laufzeit fehlt", "WebView2 runtime missing"), "go.microsoft.com/fwlink/p/?LinkId=2124703"); break;
		case Link::Msg::kFailed: Fail(T("Keine Verbindung", "No connection"), a_p.text); break;
		case Link::Msg::kMethodFailed:
			m_phone.Log(std::string("host: way ") + MethodName(a_p.a) + " does not work here: " + a_p.text);
			if (m_bench) m_benchGiveUp = Clock::now();  // nothing will come: on to the next part
			else if (a_p.a == Link::kMethodCapture && m_method == a_p.a) {
				m_method = Link::kMethodCast;
				m_host.Send(Link::Cmd::kMethod, m_method);
			}
			break;
		case Link::Msg::kOpened:
			m_phone.Log(std::string("page ") + a_p.text + (a_p.a ? " loaded" : " failed, code " + std::to_string(a_p.b)));
			break;
		case Link::Msg::kInput: m_phone.Keyboard("type", T("Suchen", "Search")); break;
		case Link::Msg::kLeft: LeaveWeb(); break;
		}
	}

	// ---- pages ----

	void App::StartPage()
	{
		std::string j = "{\"id\":\"start\",\"title\":\"NetView\",\"blocks\":[";
		j += "{\"link\":\"YouTube\",\"to\":\"youtube\",\"icon\":\"E714\"},";
		j += "{\"link\":" + Json(T("Testbild", "Test picture")) + ",\"to\":\"test\",\"icon\":\"E7F4\"},";
		j += "{\"link\":" + Json(T("Übertragung messen", "Measure the connection")) + ",\"to\":\"bench\",\"icon\":\"E9D9\",\"sub\":" +
		     Json(T("Dauert etwa 40 Sekunden", "Takes about 40 seconds")) + "},";
		j += "{\"choice\":[" + Json(T("Weg 1", "Way 1")) + "," + Json(T("Weg 2", "Way 2")) + "],\"to\":\"way:{i}\",\"selected\":" +
		     std::to_string(m_method == Link::kMethodCapture ? 0 : 1) + ",\"label\":" + Json(T("Übertragung", "Connection")) + "}";
		if (!m_result.empty()) j += ",{\"hr\":true},{\"p\":" + Json(m_result) + "}";
		m_phone.SetPage(j + "]}");
	}

	void App::OpenWeb(const std::string& a_address)
	{
		m_phone.CanvasSize(m_w, m_h);
		m_webH = std::max(16, Bar(m_h).top - 4);
		m_message.clear(), m_detail.clear(), m_rateText.clear();
		m_havePicture = m_down = false;
		m_x = float(m_w) * 0.5f, m_y = float(m_webH) * 0.4f;
		m_web = true;
		DrawBase();
		Hand();
		m_phone.SetPage("{\"id\":\"web\",\"title\":\"NetView\",\"anim\":\"push\",\"canvas\":\"mem:" + std::string(kScreen) + "\"}");
		if (!m_host.Running() || m_host.W() != m_w || m_host.H() != m_webH) {
			m_ready = false;
			m_hostSince = Clock::now();
			if (!m_host.Start(m_w, m_webH)) {
				Fail(T("Keine Verbindung", "No connection"), m_host.Error());
				return;
			}
		}
		m_host.Send(Link::Cmd::kMethod, m_method);
		m_host.Send(Link::Cmd::kOpen, 0, 0, a_address);
		m_phone.Log("open " + a_address + " (" + std::to_string(m_w) + " x " + std::to_string(m_webH) + ", " + MethodName(m_method) + ")");
		Show(true);
	}

	void App::Show(bool a_on)
	{
		m_host.Send(Link::Cmd::kShow, a_on ? 1 : 0);
		Mouse::Capture(a_on, [this]() { m_host.Wake(); }, [this](const std::string& a) { m_phone.Log(a); });
		Reset(m_total);
		m_dirty = true;
	}

	void App::LeaveWeb()
	{
		if (!m_web) return;
		m_web = false;
		m_idleSince = Clock::now();
		Show(false);
		StartPage();
	}

	void App::Fail(const std::string& a_line, const std::string& a_detail)
	{
		m_phone.Log("no page: " + a_line + " (" + a_detail + ")");
		m_message = a_line, m_detail = a_detail;
		m_host.Stop();
		m_ready = false;
		if (m_bench) {
			m_bench = 0;
			m_result = a_line + ". " + a_detail;
			LeaveWeb();
			return;
		}
		m_havePicture = false;
		DrawBase();
		m_dirty = true;
	}

	// ---- input ----

	void App::OnKey(int a_key)
	{
		const auto now = Clock::now();
		if (a_key == STARPHONE_KEY_BACK) {
			if (m_bench) m_bench = 0, m_result = T("Messung abgebrochen", "Measurement cancelled"), LeaveWeb();
			else if (m_ready && m_message.empty()) m_host.Send(Link::Cmd::kBack);
			else LeaveWeb();
			return;
		}
		if (a_key == STARPHONE_KEY_ENTER) {
			// the phone may turn a mouse click into Enter: the click is through already
			if (now - m_lastClick < 350ms) return;
			Click(true);
			Click(false);
			return;
		}
		// the pointer: quicker while the key is held
		m_repeat = now - m_lastKey < 250ms ? std::min(m_repeat + 1, 8) : 0;
		m_lastKey = now;
		const float step = float(m_w) * (0.02f + 0.006f * float(m_repeat));
		if (a_key == STARPHONE_KEY_LEFT) MovePointer(-step, 0);
		if (a_key == STARPHONE_KEY_RIGHT) MovePointer(step, 0);
		// at the upper and lower edge the page scrolls
		if (a_key == STARPHONE_KEY_UP) m_y <= 1 ? m_host.Send(Link::Cmd::kWheel, -m_webH / 4) : MovePointer(0, -step);
		if (a_key == STARPHONE_KEY_DOWN) m_y >= float(m_webH - 2) ? m_host.Send(Link::Cmd::kWheel, m_webH / 4) : MovePointer(0, step);
	}

	void App::MovePointer(float a_dx, float a_dy)
	{
		m_x = std::clamp(m_x + a_dx, 0.0f, float(m_w - 1));
		m_y = std::clamp(m_y + a_dy, 0.0f, float(m_webH - 1));
		m_host.Send(Link::Cmd::kMove, int(m_x), int(m_y));
		m_dirty = true;
	}

	void App::Click(bool a_down)
	{
		m_down = a_down;
		m_host.Send(Link::Cmd::kButton, a_down ? 1 : 0);
	}

	void App::TakeMouse()
	{
		const Mouse::State s = Mouse::Take();
		if (!s.any) return;
		if (s.dx || s.dy) MovePointer(float(s.dx) * 0.6f, float(s.dy) * 0.6f);
		if (s.pressed) m_lastClick = Clock::now();
		for (int i = 0; i < std::max(s.pressed, s.released); ++i) {
			if (i < s.pressed && !m_down) Click(true);
			if (i < s.released && m_down) Click(false);
		}
		if (s.wheel) m_host.Send(Link::Cmd::kWheel, -s.wheel);
	}

	// ---- drawing ----

	void App::DrawBase()
	{
		// prompts and, without a page picture, the message; the page picture stays
		Canvas     c(m_w, m_h);
		const Bar  bar(m_h);
		const int  pad = int(float(m_w) * 24.0f / 636.0f);
		const auto prompts = std::vector<std::pair<std::string, std::string>>{ { "\xE2\x86\x90\xE2\x86\x91\xE2\x86\x93\xE2\x86\x92", T("Zeiger", "Pointer") },
			{ "Enter", T("Öffnen", "Open") }, { T("Rücktaste", "Backspace"), T("Zurück", "Back") } };
		c.Fill(0, 0, m_w, m_h, kBack);
		if (!m_havePicture) {
			const float px = float(m_webH) * 0.055f;
			c.TextCentered(m_w / 2, m_webH / 2 - int(px * 1.2f), m_message.empty() ? T("Verbinde …", "Connecting …") : m_message, px, kInk);
			if (!m_detail.empty()) c.TextCentered(m_w / 2, m_webH / 2 + int(px * 0.4f), c.Fit(m_detail, px * 0.6f, m_w - 2 * pad), px * 0.6f, kDim);
		}
		float pf = bar.font;
		auto  width = [&](float f) {
			int w = m_rateText.empty() ? 0 : c.TextWidth(m_rateText, f * 0.8f) + int(f);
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
		if (!m_rateText.empty()) c.Text(pad, by + int(pf * 0.3f), m_rateText, pf * 0.8f, kDim);

		Image next = c.Take();
		if (m_havePicture && m_screen.w == m_w && m_screen.h == m_h)
			std::memcpy(next.rgba.data(), m_screen.rgba.data(), Link::PixelBytes(m_w, m_webH));
		m_screen = std::move(next);
	}

	void App::Draw()
	{
		double age = 0;
		if (const uint8_t* px = m_message.empty() ? m_host.Picture(age) : nullptr) {
			if (!m_havePicture) {
				m_phone.Log("first picture " + Num(std::chrono::duration<double>(Clock::now() - m_total.since).count()) + " s after the page was asked for");
				m_havePicture = true;
				DrawBase();
				Reset(m_total);
			}
			std::memcpy(m_screen.rgba.data(), px, Link::PixelBytes(m_w, m_webH));
			for (Counter* c : { &m_total, &m_benchCount }) ++c->shown, c->ageMs += age;
			m_dirty = true;
		}
		if (m_dirty) Hand();
	}

	void App::Hand()
	{
		m_out = m_screen.rgba;
		if (m_havePicture) DrawPointer(m_out.data(), m_w, m_webH, int(m_x), int(m_y));
		const auto from = Clock::now();
		m_phone.SetImage(kScreen, m_out.data(), m_w, m_h);
		const double ms = std::chrono::duration<double, std::milli>(Clock::now() - from).count();
		for (Counter* c : { &m_total, &m_benchCount }) ++c->handed, c->handMs += ms, c->handMax = std::max(c->handMax, ms);
		m_dirty = false;
	}

	// ---- measuring ----

	void App::Reset(Counter& a_c)
	{
		a_c = {};
		a_c.gameFrames = m_gameFrames.load();
		a_c.hostPictures = m_host.Pictures();
		a_c.hostMicros = m_host.WorkMicros();
	}

	App::Rates App::Read(const Counter& a_c)
	{
		Rates r;
		r.seconds = std::max(0.001, std::chrono::duration<double>(Clock::now() - a_c.since).count());
		r.game = double(m_gameFrames.load() - a_c.gameFrames) / r.seconds;
		const auto pictures = m_host.Pictures() - std::min(m_host.Pictures(), a_c.hostPictures);
		r.host = double(pictures) / r.seconds;
		r.hostMs = pictures ? double(m_host.WorkMicros() - a_c.hostMicros) / 1000.0 / double(pictures) : 0;
		r.shown = a_c.shown / r.seconds;
		r.handMs = a_c.handed ? a_c.handMs / a_c.handed : 0;
		r.handMax = a_c.handMax;
		r.ageMs = a_c.shown ? a_c.ageMs / a_c.shown : 0;
		return r;
	}

	void App::LogRates(const char* a_what, const Rates& a_r)
	{
		m_phone.Log(std::string(a_what) + " [" + MethodName(m_method) + "]: browser " + Num(a_r.host) + "/s, to the phone " + Num(a_r.shown) + "/s, copy or decode " + Num(a_r.hostMs, 2) +
		            " ms, waiting " + Num(a_r.ageMs, 2) + " ms, SetImage " + Num(a_r.handMs, 2) + " ms (max " + Num(a_r.handMax, 2) + "), game " + Num(a_r.game) + " frames/s, over " +
		            Num(a_r.seconds) + " s");
	}

	// 1: the game alone, 2: way 1, 3: way 2; the first seconds of a way do not count
	void App::BenchStep()
	{
		const auto now = Clock::now();
		const int  part = m_bench;
		if (part >= 2 && !m_havePicture && now < m_benchGiveUp) {
			Reset(m_benchCount);
			m_benchUntil = now + 15s;
			return;
		}
		if (m_havePicture || part == 1) {
			if (now < m_benchUntil) {
				if (part >= 2 && m_benchUntil - now > 12s) Reset(m_benchCount);  // warming up
				return;
			}
		}
		const Rates r = Read(m_benchCount);
		LogRates(part == 1 ? "measured, no page" : "measured", r);
		if (part >= 2) m_benchFps[part - 1] = r.shown;
		if (part == 3) {
			m_bench = 0;
			m_method = m_benchFps[2] > m_benchFps[1] * 1.15 ? Link::kMethodCast : Link::kMethodCapture;
			m_result = T("Weg 1: ", "Way 1: ") + Num(m_benchFps[1], 0) + T(" Bilder/s. Weg 2: ", " pictures/s. Way 2: ") + Num(m_benchFps[2], 0) + T(" Bilder/s.", " pictures/s.");
			m_phone.Log("measurement: done, using " + std::string(MethodName(m_method)));
			LeaveWeb();
			return;
		}
		m_bench = part + 1;
		m_method = part == 1 ? Link::kMethodCapture : Link::kMethodCast;
		OpenWeb(kTest);
		Reset(m_benchCount);
		m_benchUntil = Clock::now() + 15s;
		m_benchGiveUp = Clock::now() + 25s;
	}
}
