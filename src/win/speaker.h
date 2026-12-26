// Sound out through Windows (waveOut, the default device). Used from the app's thread only.
#pragma once

#include "app.h"

#include <functional>
#include <memory>

namespace Arcade
{
	class WinSpeaker : public Speaker
	{
	public:
		explicit WinSpeaker(std::function<void(const std::string&)> a_log);
		~WinSpeaker() override;

		bool   Open() override;
		void   Close() override;
		double Queued() override;
		void   Play(const int16_t* a_samples, std::size_t a_frames) override;

	private:
		struct Impl;
		std::unique_ptr<Impl> m;
	};
}
