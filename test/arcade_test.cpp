// Drives the app through a fake phone with the real titles: list, start, held keys, sound, leaving, the cartridge's
// memory. Writes pictures as PNG.   ArcadeTest <folder with Titles> <folder for pictures> [font.ttf]
#include "StarPhoneAPI.h"
#include "app.h"
#include "core/canvas.h"
#include "core/util.h"
#ifdef _WIN32
#	include "win/pads.h"
#	include "win/speaker.h"
#endif

#define STB_IMAGE_WRITE_IMPLEMENTATION
#if __has_include(<stb_image_write.h>)
#	include <stb_image_write.h>
#else
#	include <stb/stb_image_write.h>
#endif

#include <cmath>
#include <cstdio>
#include <functional>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace
{
	class FakePhone : public Arcade::Phone
	{
	public:
		void SetPage(const std::string& a_json) override
		{
			std::lock_guard lk(lock);
			page = a_json;
		}
		void SetImage(const std::string&, const uint8_t* a_rgba, int a_w, int a_h) override
		{
			std::lock_guard lk(lock);
			px.assign(a_rgba, a_rgba + std::size_t(a_w) * std::size_t(a_h) * 4);
			w = a_w, h = a_h;
			++images;
		}
		void CanvasSize(int& a_w, int& a_h) override { a_w = 636, a_h = 566; }
		bool German() override { return true; }
		void Log(const std::string& a_text) override
		{
			std::lock_guard lk(lock);
			std::printf("  %s\n", a_text.c_str());
			std::fflush(stdout);
		}
		std::vector<uint8_t> Pixels()
		{
			std::lock_guard lk(lock);
			return px;
		}
		std::string Page()
		{
			std::lock_guard lk(lock);
			return page;
		}
		int Images()
		{
			std::lock_guard lk(lock);
			return images;
		}
		void Save(const std::filesystem::path& a_file)
		{
			std::lock_guard lk(lock);
			if (w) stbi_write_png(a_file.string().c_str(), w, h, 4, px.data(), w * 4);
		}

	private:
		std::mutex           lock;
		std::string          page;
		std::vector<uint8_t> px;
		int                  w = 0, h = 0, images = 0;
	};

	class FakePads : public Arcade::Pads
	{
	public:
		void  Capture(bool a_on) override { on = a_on; }
		State Read() override
		{
			State s;
			s.buttons = s.recent = held.load();
			s.leave = leave.load();
			s.padBack = padBack.load();
			return s;
		}
		std::atomic<uint32_t> held{ 0 };
		std::atomic<bool>     on{ false }, leave{ false }, padBack{ false };
	};

	// plays in real time, as a sound card does
	class FakeSpeaker : public Arcade::Speaker
	{
	public:
		bool   Open() override { return open = true; }
		void   Close() override { open = false, end = {}; }
		double Queued() override { return std::max(0.0, std::chrono::duration<double>(end - Clock::now()).count()); }
		void   Play(const int16_t* a_samples, std::size_t a_frames) override
		{
			end = std::max(end, Clock::now()) + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(a_frames) / Arcade::kSoundRate));
			frames += a_frames;
			for (std::size_t i = 0; i < a_frames * 2; ++i) peak = std::max(peak.load(), std::abs(int(a_samples[i])));
		}
		std::atomic<bool>        open{ false };
		std::atomic<std::size_t> frames{ 0 };
		std::atomic<int>         peak{ 0 };

	private:
		Clock::time_point end{};
	};

	int g_failed = 0;
	void Check(bool a_ok, const std::string& a_what)
	{
		std::printf("%s: %s\n", a_ok ? "ok" : "FAILED", a_what.c_str());
		std::fflush(stdout);
		if (!a_ok) ++g_failed;
	}

	bool Until(const std::function<bool()>& a_done, std::chrono::milliseconds a_max = 5s)
	{
		const auto end = Clock::now() + a_max;
		while (!a_done())
			if (Clock::now() > end) return false;
			else std::this_thread::sleep_for(10ms);
		return true;
	}

	// two engines get the same presses through the title's menus, then one holds a_held: how many pictures differ
	int Differs(const std::string& a_rom, uint32_t a_held)
	{
		Arcade::Engine a, b;
		if (!a.Load(a_rom, "") || !b.Load(a_rom, "")) return -1;
		int n = 0;
		for (int i = 0; i < 900; ++i) {
			const uint32_t menu = i > 60 && i < 700 && i % 60 < 5 ? uint32_t(i % 120 < 60 ? Arcade::kStart : Arcade::kA) : 0u;
			a.Frame(menu);
			b.Frame(i >= 700 ? a_held : menu);
			n += a.Picture() != b.Picture();
		}
		return n;
	}
}

int main(int argc, char** argv)
{
	if (argc < 3) return 2;
	const std::filesystem::path source = argv[1], out = argv[2];
	std::filesystem::create_directories(out);
	if (argc > 3) Arcade::SetFontSearch({ argv[3] });

	// a folder of our own: the app writes the cartridges' memory
	const auto folder = out / "arcade";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "Titles");
	std::filesystem::copy(source / "Titles", folder / "Titles", std::filesystem::copy_options::recursive);
	Arcade::WriteFile(folder / "Titles" / "Broken (Test).gb", std::string(40000, 'x'));
	const auto libbet = Arcade::ReadFile(folder / "Titles" / "Libbet and the Magic Floor.gb").value_or("");
	const auto tobu = Arcade::ReadFile(folder / "Titles" / "Tobu Tobu Girl.gb").value_or("");

	// the engine by itself
	{
		Arcade::Engine e;
		Check(e.Load(libbet, ""), "Libbet loads");
		Check(e.W() == 160 && e.H() == 144, "its picture is 160 x 144");
		Check(std::abs(e.FramesPerSecond() - 59.7275) < 0.01, "it wants 59.73 pictures a second");
		std::vector<int16_t> sound;
		for (int i = 0; i < 300; ++i) e.Frame(0), e.TakeSound(sound, 48000);
		Check(std::abs(double(sound.size()) / 2 / 48000 - 300 / 59.7275) < 0.1, "the sound is as long as the pictures");
		Check(Differs(libbet, Arcade::kDown | Arcade::kA) > 0, "Libbet follows two held keys");
		Check(Differs(tobu, Arcade::kStart) > 0, "Tobu Tobu Girl follows a held key");

		Arcade::Engine t;
		Check(t.Load(tobu, ""), "Tobu Tobu Girl loads");
		for (int i = 0; i < 200; ++i) t.Frame(0);
		Check(t.Battery().size() == 8192, "it has 8 KB of memory");
		std::string    memory(8192, '\x5A');
		Arcade::Engine again;
		again.Load(tobu, memory);
		Check(again.Battery() == memory, "the memory comes back when the title is loaded");
		Arcade::Engine none;
		Check(!none.Load(std::string(40000, 'x'), "") && !none.Load("", ""), "other files are refused");
	}

	FakePhone   phone;
	FakePads    pads;
	FakeSpeaker speaker;
	{
		Arcade::App app(phone, pads, speaker, folder);
		const auto  key = [&](int a_key) { return app.OnEvent({ STARPHONE_EVENT_KEY, "", a_key }); };
		const auto  link = [&](const char* a_to) { app.OnEvent({ STARPHONE_EVENT_LINK, a_to, 0 }); };
		app.OnEvent({ STARPHONE_EVENT_OPEN, "", 0 });
		Check(Until([&]() { return phone.Page().find("Tobu Tobu Girl") != std::string::npos; }), "the list shows the titles");
		Check(phone.Page().find("(Test)") == std::string::npos, "without the notes in brackets");
		Check(key(STARPHONE_KEY_DOWN) == 0, "the list leaves the keys to the phone");

		link("title:0");
		Check(Until([&]() { return phone.Page().find("nicht lesbar") != std::string::npos; }), "a broken file is reported on the list");

		link("title:2");
		Check(Until([&]() { return phone.Page().find("canvas") != std::string::npos; }) && pads.on && speaker.open, "a title starts, with keys and sound");
		const int before = phone.Images();
		std::this_thread::sleep_for(6s);
		const double rate = (phone.Images() - before) / 6.0;
		std::printf("  pictures to the phone: %.1f/s\n", rate);
		Check(rate > 25 && rate < 32, "about 30 pictures a second go to the phone");
		Check(speaker.peak > 200, "sound comes out (peak " + std::to_string(speaker.peak.load()) + ")");
		phone.Save(out / "tobu.png");
		Check(key(STARPHONE_KEY_ENTER) == 1, "the title takes the keys");

		app.OnGameFrame(true);
		std::this_thread::sleep_for(200ms);
		const int still = phone.Images();
		std::this_thread::sleep_for(500ms);
		Check(phone.Images() == still, "a menu over the game holds the title");
		app.OnGameFrame(false);

		pads.padBack = true;
		key(STARPHONE_KEY_BACK);
		std::this_thread::sleep_for(200ms);
		Check(pads.on, "the controller's B does not leave");
		pads.padBack = false;

		app.OnEvent({ STARPHONE_EVENT_CLOSE, "", 0 });
		Check(Until([&]() { return !pads.on && !speaker.open; }), "putting the phone away stops keys and sound");
		const int away = phone.Images();
		std::this_thread::sleep_for(300ms);
		Check(phone.Images() == away, "nothing is drawn while it is away");
		app.OnEvent({ STARPHONE_EVENT_OPEN, "", 0 });
		Check(Until([&]() { return phone.Images() > away + 5; }) && pads.on, "it goes on when the phone is back");

		key(STARPHONE_KEY_BACK);
		Check(Until([&]() { return phone.Page().find("Angehalten") != std::string::npos; }) && !pads.on, "Back leads to the list, the title is paused");
		Check(std::filesystem::exists(folder / "Memory" / "Tobu Tobu Girl.gb.sav"), "the cartridge's memory is on disk");

		link("title:1");
		Check(Until([&]() { return pads.on.load(); }), "another title starts");
		std::this_thread::sleep_for(2500ms);
		phone.Save(out / "libbet-titel.png");
		for (int i = 0; i < 6; ++i) {
			pads.held = i % 2 ? Arcade::kA : Arcade::kStart;
			std::this_thread::sleep_for(150ms);
			pads.held = 0;
			std::this_thread::sleep_for(900ms);
		}
		phone.Save(out / "libbet.png");
		pads.leave = true;
		Check(Until([&]() { return !pads.on; }), "the controller's trigger leaves");
	}

#ifdef _WIN32
	// the Windows parts: whatever this PC has must not break anything
	{
		const auto         log = [](const std::string& a) { std::printf("  %s\n", a.c_str()); };
		Arcade::WinPads    winPads(log);
		Arcade::WinSpeaker winSpeaker(log);
		winPads.Capture(true);
		winPads.Read();
		winPads.Capture(false);
		const bool open = winSpeaker.Open();
		std::printf("  sound device: %s\n", open ? "yes" : "none");
		if (open) {
			const std::vector<int16_t> quiet(4800 * 2);
			winSpeaker.Play(quiet.data(), 4800);
			Check(winSpeaker.Queued() > 0.05, "the sound device takes samples");
			Check(Until([&]() { return winSpeaker.Queued() == 0; }), "and plays them");
		}
		winSpeaker.Close();
	}
#endif
	std::printf("%d failed\n", g_failed);
	return g_failed ? 1 : 0;
}
