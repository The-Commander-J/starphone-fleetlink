// A picture as RGBA pixels: what the canvas draws into and the phone shows (SetImage).
#pragma once

#include <cstdint>
#include <vector>

namespace Fleet
{
	struct Image
	{
		int                  w = 0, h = 0;
		std::vector<uint8_t> rgba;  // w * h * 4, rows top to bottom

		bool Empty() const { return w <= 0 || h <= 0; }
	};
}

#include <string>

namespace Fleet
{
	// decodes JPEG / PNG / GIF / BMP bytes and scales them down (area average, aspect kept) to fit a_maxW x a_maxH;
	// false if the bytes are no picture stb_image knows (from StarPhone Reader)
	bool DecodeFit(const std::string& a_bytes, int a_maxW, int a_maxH, Image& a_out);
}
