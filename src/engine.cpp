#include "engine.h"

// How the library is built (.github/workflows/build.yml): mCore's layout depends on it, and the flags.h it installs
// leaves ENABLE_DIRECTORIES out.
#define ENABLE_VFS
#define ENABLE_DIRECTORIES
#define M_CORE_GB
#define M_CORE_GBA

#include <mgba-util/audio-buffer.h>
#include <mgba-util/audio-resampler.h>
#include <mgba-util/vfs.h>
#include <mgba/core/config.h>
#include <mgba/core/core.h>
#include <mgba/core/log.h>

#include <cstdlib>
#include <cstring>

namespace Arcade
{
	namespace
	{
		constexpr std::size_t kStride = 256;  // as large as any of the systems draws (with the Super Game Boy's border)
		constexpr std::size_t kLines = 224;
		constexpr std::size_t kSoundBuffer = 4096;

		void NoLog(mLogger*, int, mLogLevel, const char*, va_list) {}
		mLogger g_logger{ &NoLog, nullptr };
	}

	struct Engine::Impl
	{
		mCore*                core = nullptr;
		bool                  loaded = false;
		std::vector<uint32_t> buffer = std::vector<uint32_t>(kStride * kLines);
		std::vector<uint32_t> picture;
		unsigned              w = 0, h = 0;
		mAudioBuffer          sound{};
		mAudioResampler       resampler{};

		void CopyPicture()
		{
			core->currentVideoSize(core, &w, &h);
			picture.resize(std::size_t(w) * h);
			for (unsigned y = 0; y < h; ++y) std::memcpy(&picture[std::size_t(y) * w], &buffer[y * kStride], w * sizeof(uint32_t));
		}
	};

	Engine::Engine() : m(std::make_unique<Impl>())
	{
		mLogSetDefaultLogger(&g_logger);
		mAudioBufferInit(&m->sound, kSoundBuffer, 2);
		mAudioResamplerInit(&m->resampler, mINTERPOLATOR_COSINE);
	}

	Engine::~Engine()
	{
		if (m->core) {
			mCoreConfigDeinit(&m->core->config);
			m->core->deinit(m->core);
		}
		mAudioResamplerDeinit(&m->resampler);
		mAudioBufferDeinit(&m->sound);
	}

	bool Engine::Load(std::string_view a_rom, std::string_view a_battery)
	{
		if (m->core || a_rom.size() < 0x150) return false;
		VFile* rom = VFileMemChunk(a_rom.data(), a_rom.size());
		if (!rom) return false;
		mCore* core = mCoreFindVF(rom);
		if (!core) {
			rom->close(rom);
			return false;
		}
		if (!core->init(core)) {
			std::free(core);
			rom->close(rom);
			return false;
		}
		m->core = core;
		mCoreInitConfig(core, nullptr);
		core->setVideoBuffer(core, m->buffer.data(), kStride);

		// not mCoreLoadConfig: that reads the settings of an mGBA installed on this PC
		mCoreOptions opts{};
		opts.useBios = false;
		opts.volume = 0x100;
		opts.audioBuffers = 1024;
		mCoreConfigLoadDefaults(&core->config, &opts);
		mCoreConfigSetDefaultValue(&core->config, "idleOptimization", "detect");
		mCoreConfigSetDefaultIntValue(&core->config, "sgb.borders", 0);
		mCoreLoadForeignConfig(core, &core->config);

		if (!core->loadROM(core, rom)) return false;
		core->loadSave(core, VFileMemChunk(a_battery.data(), a_battery.size()));
		core->reset(core);
		m->loaded = true;
		m->CopyPicture();
		mAudioResamplerSetDestination(&m->resampler, &m->sound, 48000);
		return true;
	}

	void Engine::Frame(uint32_t a_buttons)
	{
		if (!m->loaded) return;
		m->core->setKeys(m->core, a_buttons);
		m->core->runFrame(m->core);
		m->CopyPicture();
	}

	void Engine::Reset()
	{
		if (m->loaded) m->core->reset(m->core);
	}

	int Engine::W() const { return int(m->w); }
	int Engine::H() const { return int(m->h); }

	double Engine::FramesPerSecond() const
	{
		return m->loaded ? double(m->core->frequency(m->core)) / double(m->core->frameCycles(m->core)) : 60.0;
	}

	const std::vector<uint32_t>& Engine::Picture() const { return m->picture; }

	void Engine::TakeSound(std::vector<int16_t>& a_out, double a_rate)
	{
		if (!m->loaded) return;
		// the source rate can change while a GBA title runs
		mAudioResamplerSetSource(&m->resampler, m->core->getAudioBuffer(m->core), m->core->audioSampleRate(m->core), true);
		mAudioResamplerSetDestination(&m->resampler, &m->sound, a_rate);
		mAudioResamplerProcess(&m->resampler);
		const std::size_t n = mAudioBufferAvailable(&m->sound), at = a_out.size();
		a_out.resize(at + n * 2);
		if (n) a_out.resize(at + mAudioBufferRead(&m->sound, a_out.data() + at, n) * 2);
	}

	std::string Engine::Battery() const
	{
		if (!m->loaded) return {};
		void*             data = nullptr;
		const std::size_t size = m->core->savedataClone(m->core, &data);
		std::string       out;
		if (data) out.assign(static_cast<const char*>(data), size);
		std::free(data);
		return out;
	}
}
