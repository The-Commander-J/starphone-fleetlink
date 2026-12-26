#include "win/speaker.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>

namespace Arcade
{
	namespace
	{
		constexpr std::size_t kBlocks = 32;

		struct Block
		{
			WAVEHDR              head{};
			std::vector<int16_t> data;
			std::size_t          frames = 0;
			bool                 used = false;
		};
	}

	struct WinSpeaker::Impl
	{
		std::function<void(const std::string&)> log;
		HWAVEOUT                                out = nullptr;
		std::array<Block, kBlocks>              blocks;

		void Collect()
		{
			for (auto& b : blocks)
				if (b.used && (b.head.dwFlags & WHDR_DONE)) {
					waveOutUnprepareHeader(out, &b.head, sizeof(WAVEHDR));
					b.used = false;
				}
		}
	};

	WinSpeaker::WinSpeaker(std::function<void(const std::string&)> a_log) : m(std::make_unique<Impl>()) { m->log = std::move(a_log); }
	WinSpeaker::~WinSpeaker() { Close(); }

	bool WinSpeaker::Open()
	{
		if (m->out) return true;
		WAVEFORMATEX f{};
		f.wFormatTag = WAVE_FORMAT_PCM;
		f.nChannels = 2;
		f.nSamplesPerSec = kSoundRate;
		f.wBitsPerSample = 16;
		f.nBlockAlign = 4;
		f.nAvgBytesPerSec = kSoundRate * 4;
		const MMRESULT r = waveOutOpen(&m->out, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
		if (r != MMSYSERR_NOERROR) {
			m->log("sound: waveOutOpen says " + std::to_string(r));
			m->out = nullptr;
		}
		return m->out != nullptr;
	}

	void WinSpeaker::Close()
	{
		if (!m->out) return;
		waveOutReset(m->out);  // marks every block as done
		m->Collect();
		waveOutClose(m->out);
		m->out = nullptr;
	}

	double WinSpeaker::Queued()
	{
		if (!m->out) return 0;
		m->Collect();
		std::size_t frames = 0;
		for (const auto& b : m->blocks)
			if (b.used) frames += b.frames;
		return double(frames) / kSoundRate;
	}

	void WinSpeaker::Play(const int16_t* a_samples, std::size_t a_frames)
	{
		if (!m->out || !a_frames) return;
		const auto it = std::find_if(m->blocks.begin(), m->blocks.end(), [](const Block& b) { return !b.used; });
		if (it == m->blocks.end()) return;
		it->data.assign(a_samples, a_samples + a_frames * 2);
		it->frames = a_frames;
		it->head = {};
		it->head.lpData = reinterpret_cast<LPSTR>(it->data.data());
		it->head.dwBufferLength = DWORD(it->data.size() * sizeof(int16_t));
		if (waveOutPrepareHeader(m->out, &it->head, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) return;
		if (waveOutWrite(m->out, &it->head, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
			waveOutUnprepareHeader(m->out, &it->head, sizeof(WAVEHDR));
			return;
		}
		it->used = true;
	}
}
