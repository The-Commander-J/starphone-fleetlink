// A picture as RGBA pixels: what the canvas draws into and the phone shows (SetImage).
#pragma once

#include <cstdint>
#include <vector>

namespace NetView
{
	struct Image
	{
		int                  w = 0, h = 0;
		std::vector<uint8_t> rgba;  // w * h * 4, rows top to bottom

		bool Empty() const { return w <= 0 || h <= 0; }
	};
}
