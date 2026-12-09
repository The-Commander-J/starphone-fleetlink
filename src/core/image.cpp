// Avatar pictures: decoded with stb_image and scaled down (taken from StarPhone Reader, src/core/image.cpp).

#include "core/image.h"

#include "core/util.h"

#include <algorithm>
#include <cmath>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 16384
#if __has_include(<stb_image.h>)
#	include <stb_image.h>
#else
#	include <stb/stb_image.h>
#endif

namespace Fleet
{
	bool DecodeFit(const std::string& a_bytes, int a_maxW, int a_maxH, Image& a_out)
	{
		if (a_bytes.empty() || a_bytes.size() > 0x7FFFFFFF || a_maxW <= 0 || a_maxH <= 0) return false;
		int  w = 0, h = 0, n = 0;
		auto px = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(a_bytes.data()), int(a_bytes.size()), &w, &h, &n, 4);
		if (!px) return false;
		const double scale = std::min({ 1.0, double(a_maxW) / w, double(a_maxH) / h });
		const int    ow = std::max(1, int(std::lround(w * scale))), oh = std::max(1, int(std::lround(h * scale)));
		a_out.w = ow;
		a_out.h = oh;
		a_out.rgba.assign(std::size_t(ow) * std::size_t(oh) * 4, 0);
		// each output pixel averages the source pixels it covers (cheap and sharp enough for downscaling)
		for (int y = 0; y < oh; ++y) {
			const int y0 = int(int64_t(y) * h / oh), y1 = std::max(y0 + 1, int(int64_t(y + 1) * h / oh));
			for (int x = 0; x < ow; ++x) {
				const int x0 = int(int64_t(x) * w / ow), x1 = std::max(x0 + 1, int(int64_t(x + 1) * w / ow));
				uint32_t  sum[4] = {};
				for (int sy = y0; sy < y1; ++sy) {
					const stbi_uc* row = px + (std::size_t(sy) * std::size_t(w) + std::size_t(x0)) * 4;
					for (int sx = x0; sx < x1; ++sx, row += 4)
						for (int c = 0; c < 4; ++c) sum[c] += row[c];
				}
				const uint32_t cnt = uint32_t((y1 - y0) * (x1 - x0));
				auto*          o = &a_out.rgba[(std::size_t(y) * std::size_t(ow) + std::size_t(x)) * 4];
				for (int c = 0; c < 4; ++c) o[c] = uint8_t(sum[c] / cnt);
			}
		}
		stbi_image_free(px);
		return true;
	}
}
