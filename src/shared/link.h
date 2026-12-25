// What the plugin and the page host (host/main.cpp) share: one block of shared memory with a triple buffer for the
// page's picture and two small message rings, one per direction. Both sides are built from this file.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace Link
{
	inline constexpr uint32_t kMagic = 0x4E565731;  // "NVW1"; changes with the layout
	inline constexpr int      kMaxSide = 1332;      // the phone's texture is at most this long
	inline constexpr int      kSlots = 3;

	// plugin -> host
	enum class Cmd : uint32_t
	{
		kQuit = 1,
		kOpen,     // text = address; "test:" = the built-in test picture
		kMethod,   // a = Method
		kShow,     // a = 1 the page is on the phone, 0 it is not (paused, silent, not captured)
		kMove,     // a, b = pointer in picture pixels
		kButton,   // a = 1 down, 0 up
		kWheel,    // a = pixels to scroll down
		kText,     // text typed into the selected field, then Enter
		kBack      // one page back; kLeft when there is none
	};

	// host -> plugin
	enum class Msg : uint32_t
	{
		kLog = 1,
		kReady,         // a page can be opened
		kNoRuntime,     // the WebView2 runtime is missing
		kFailed,        // the host cannot go on; text = why
		kMethodFailed,  // a = Method that does not work here; text = why
		kOpened,        // text = address, a = 1 loaded, 0 failed, b = web error code
		kInput,         // a text field was clicked
		kLeft           // Back on the first page
	};

	enum Method : int32_t
	{
		kMethodCapture = 1,  // Windows.Graphics.Capture of the page's visual
		kMethodCast = 2      // the browser's own screencast (JPEG pictures)
	};

	struct Packet
	{
		uint32_t type = 0;
		int32_t  a = 0, b = 0;
		char     text[1500] = {};
	};

	// one writer (at a time), one reader
	struct Ring
	{
		static constexpr uint32_t kSize = 64;
		std::atomic<uint32_t>     head, tail;  // read, written
		Packet                    items[kSize];

		bool Push(uint32_t a_type, int32_t a_a, int32_t a_b, const std::string& a_text)
		{
			const uint32_t t = tail.load(std::memory_order_relaxed);
			if (t - head.load(std::memory_order_acquire) >= kSize) return false;
			Packet& p = items[t % kSize];
			p.type = a_type, p.a = a_a, p.b = a_b;
			const std::size_t n = a_text.size() < sizeof(p.text) - 1 ? a_text.size() : sizeof(p.text) - 1;
			std::memcpy(p.text, a_text.data(), n);
			p.text[n] = 0;
			tail.store(t + 1, std::memory_order_release);
			return true;
		}

		bool Pop(Packet& a_out)
		{
			const uint32_t h = head.load(std::memory_order_relaxed);
			if (h == tail.load(std::memory_order_acquire)) return false;
			a_out = items[h % kSize];
			a_out.text[sizeof(a_out.text) - 1] = 0;
			head.store(h + 1, std::memory_order_release);
			return true;
		}
	};

	struct Shared
	{
		uint32_t magic;
		int32_t  w, h;  // the picture, fixed for the life of the host
		std::atomic<uint32_t> hostPid;

		Ring toHost, toPlugin;

		// triple buffer: `middle` holds a slot index and kFresh when the plugin has not seen it yet
		static constexpr uint32_t kFresh = 4;
		std::atomic<uint32_t>     middle;
		int64_t                   slotTime[kSlots];  // QueryPerformanceCounter when the picture reached the host

		// running totals of the host
		std::atomic<uint64_t> pictures;   // published
		std::atomic<uint64_t> workMicros; // spent on them (copy or decode)
	};

	inline std::size_t PixelBytes(int a_w, int a_h) { return std::size_t(a_w) * std::size_t(a_h) * 4; }
	inline std::size_t PixelStart() { return (sizeof(Shared) + 4095) & ~std::size_t(4095); }
	inline std::size_t TotalBytes(int a_w, int a_h) { return PixelStart() + PixelBytes(a_w, a_h) * kSlots; }
	inline uint8_t*    Pixels(Shared* a_s, uint32_t a_slot)
	{
		return reinterpret_cast<uint8_t*>(a_s) + PixelStart() + PixelBytes(a_s->w, a_s->h) * a_slot;
	}
}
