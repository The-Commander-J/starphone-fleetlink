// One title running in mGBA: Game Boy, Game Boy Color, Game Boy Advance. Plain C++, no Windows or game headers.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Arcade
{
	// mGBA's key bits (the same for all three systems)
	enum Button : uint32_t
	{
		kA = 1u << 0,
		kB = 1u << 1,
		kSelect = 1u << 2,
		kStart = 1u << 3,
		kRight = 1u << 4,
		kLeft = 1u << 5,
		kUp = 1u << 6,
		kDown = 1u << 7,
		kR = 1u << 8,
		kL = 1u << 9,
	};

	class Engine
	{
	public:
		Engine();
		~Engine();
		Engine(const Engine&) = delete;
		Engine& operator=(const Engine&) = delete;

		// a_rom: the cartridge's bytes; a_battery: what its battery memory held (may be empty). False: not a cartridge
		bool Load(std::string_view a_rom, std::string_view a_battery);

		void Frame(uint32_t a_buttons);  // one picture further
		void Reset();

		int                          W() const;
		int                          H() const;
		double                       FramesPerSecond() const;
		const std::vector<uint32_t>& Picture() const;  // W x H, bytes R G B x

		// the sound since the last call, stereo, resampled to a_rate; appended to a_out
		void TakeSound(std::vector<int16_t>& a_out, double a_rate);

		// the battery memory now (empty: the cartridge has none)
		std::string Battery() const;

	private:
		struct Impl;
		std::unique_ptr<Impl> m;
	};
}
