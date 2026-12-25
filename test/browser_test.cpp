// Drives the app through a fake phone with the real page host: the measurement, the test picture, a click on a text
// field, YouTube. Writes the last picture of each step as PNG.
//   BrowserTest <NetViewHost.exe> <folder for pictures> [web]
#include "StarPhoneAPI.h"
#include "app.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#if __has_include(<stb_image_write.h>)
#	include <stb_image_write.h>
#else
#	include <stb/stb_image_write.h>
#endif

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <set>
#include <utility>

using namespace std::chrono_literals;

namespace
{
	class FakePhone : public NetView::Phone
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
		void Keyboard(const std::string& a_tag, const std::string&) override
		{
			std::lock_guard lk(lock);
			keyboard = a_tag;
		}
		void CanvasSize(int& a_w, int& a_h) override { a_w = 636, a_h = 566; }
		bool German() override { return true; }
		void Log(const std::string& a_text) override
		{
			std::lock_guard lk(lock);
			std::printf("  %s\n", a_text.c_str());
			std::fflush(stdout);
			log += a_text + "\n";
		}

		// different colours in the page's area: an empty picture has few
		std::size_t Colours()
		{
			std::lock_guard      lk(lock);
			std::set<uint32_t>   seen;
			for (std::size_t i = 0; i + 3 < px.size() * 85 / 100; i += 4 * 7) seen.insert(uint32_t(px[i] | (px[i + 1] << 8) | (px[i + 2] << 16)));
			return seen.size();
		}
		void Save(const std::filesystem::path& a_file)
		{
			std::lock_guard lk(lock);
			if (w) stbi_write_png(a_file.string().c_str(), w, h, 4, px.data(), w * 4);
		}
		bool Logged(const std::string& a_text, int a_times = 1)
		{
			std::lock_guard lk(lock);
			for (std::size_t at = log.find(a_text); at != std::string::npos; at = log.find(a_text, at + 1))
				if (--a_times <= 0) return true;
			return false;
		}
		std::string TakeKeyboard()
		{
			std::lock_guard lk(lock);
			return std::exchange(keyboard, {});
		}

		std::mutex           lock;
		std::string          page, keyboard, log;
		std::vector<uint8_t> px;
		int                  w = 0, h = 0, images = 0;
	};

	int g_failed = 0;
	void Check(bool a_ok, const char* a_what)
	{
		std::printf("%s: %s\n", a_ok ? "ok" : "FAILED", a_what);
		std::fflush(stdout);
		if (!a_ok) ++g_failed;
	}

	bool Until(std::chrono::seconds a_max, const std::function<bool()>& a_done)
	{
		const auto end = std::chrono::steady_clock::now() + a_max;
		while (!a_done())
			if (std::chrono::steady_clock::now() > end) return false;
			else std::this_thread::sleep_for(50ms);
		return true;
	}
}

int wmain(int argc, wchar_t** argv)
{
	if (argc < 3) return 2;
	const std::filesystem::path out = argv[2];
	std::filesystem::create_directories(out);

	FakePhone phone;
	{
		NetView::App app(phone, std::filesystem::absolute(argv[1]).wstring());
		const auto   link = [&](const char* a_to) { app.OnEvent({ STARPHONE_EVENT_LINK, a_to, "", 0, 0 }); };
		const auto   key = [&](int a_key) { return app.OnEvent({ STARPHONE_EVENT_KEY, "", "", a_key, 0 }); };
		app.OnEvent({ STARPHONE_EVENT_OPEN, "", "", 0, 0 });
		std::this_thread::sleep_for(300ms);
		Check(key(STARPHONE_KEY_DOWN) == 0, "the start page leaves the keys to the phone");

		link("bench");
		std::this_thread::sleep_for(8s);
		Check(Until(110s, [&]() { return phone.Logged("measurement: done"); }), "the measurement ends");
		phone.Save(out / "testbild.png");
		Check(phone.Colours() > 20, "the test picture is on the phone");
		std::printf("result page: %s\n", phone.page.c_str());

		link("test");
		Check(Until(20s, [&]() { return phone.Logged("open test:", 3) && phone.Colours() > 20; }), "the test picture opens again");
		Check(key(STARPHONE_KEY_DOWN) == 1, "a page takes the keys");
		app.OnEvent({ STARPHONE_EVENT_CLOSE, "", "", 0, 0 });
		std::this_thread::sleep_for(1s);
		const int before = phone.images;
		std::this_thread::sleep_for(2s);
		Check(phone.images - before <= 1, "nothing is drawn while the phone is away");
		app.OnEvent({ STARPHONE_EVENT_OPEN, "", "", 0, 0 });
		std::this_thread::sleep_for(3s);
		Check(phone.images - before > 5, "it goes on when the phone is back");

		if (argc > 3) {
			// needs the internet: reported, does not fail the build
			link("open:https://interactive-examples.mdn.mozilla.net/media/cc0-videos/flower.mp4");
			Until(15s, [&]() { return phone.Logged("flower.mp4 loaded"); });
			std::this_thread::sleep_for(1s);
			const int from = phone.images;
			std::this_thread::sleep_for(3s);
			std::printf("video: %.1f pictures/s\n", (phone.images - from) / 3.0);
			phone.Save(out / "video.png");
			link("youtube");
			const bool ok = Until(40s, [&]() { return phone.Logged("youtube.com/ loaded"); });
			std::this_thread::sleep_for(5s);
			phone.Save(out / "youtube.png");
			std::printf("youtube %s, %zu colours\n", ok ? "loaded" : "did not load", phone.Colours());
			// one step is 2 % of the width; slower than the key repeat, so it stays that
			const auto steps = [&](int a_key, int a_n) {
				for (int i = 0; i < a_n; ++i) key(a_key), std::this_thread::sleep_for(270ms);
			};
			steps(STARPHONE_KEY_UP, 14);
			steps(STARPHONE_KEY_LEFT, 4);
			key(STARPHONE_KEY_ENTER);
			const bool field = Until(5s, [&]() { return phone.TakeKeyboard() == "type"; });
			std::printf("search field %s\n", field ? "clicked, keyboard asked for" : "not hit");
			app.OnEvent({ STARPHONE_EVENT_TEXT, "type", "big buck bunny 60fps", 0, 1 });
			std::this_thread::sleep_for(6s);
			phone.Save(out / "youtube-search.png");
			steps(STARPHONE_KEY_DOWN, 13);
			key(STARPHONE_KEY_ENTER);
			std::this_thread::sleep_for(16s);
			phone.Save(out / "youtube-video.png");
		}
	}
	std::printf("%d failed\n", g_failed);
	return g_failed ? 1 : 0;
}
