#include "screen.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Arcade
{
	void Screen::Steps(std::vector<Step>& a_out, int a_from, int a_to)
	{
		a_out.resize(std::size_t(a_to));
		const float scale = float(a_to) / float(a_from);
		for (int i = 0; i < a_to; ++i) {
			const float at = (float(i) + 0.5f) / scale - 0.5f;
			const int   base = int(std::floor(at));
			// the change from one pixel to the next takes one pixel of the phone
			const float part = std::clamp((at - float(base) - 0.5f) * std::max(1.0f, scale) + 0.5f, 0.0f, 1.0f);
			a_out[std::size_t(i)] = { std::clamp(base, 0, a_from - 1), std::clamp(base + 1, 0, a_from - 1), int(part * 256.0f) };
		}
	}

	void Screen::Draw(Image& a_to, int a_boxH, const std::vector<uint32_t>& a_a, const std::vector<uint32_t>& a_b, int a_w, int a_h)
	{
		const std::size_t bytes = std::size_t(a_w) * std::size_t(a_h) * 4;
		if (a_w <= 0 || a_h <= 0 || a_boxH <= 0 || a_boxH > a_to.h || a_a.size() * 4 < bytes) return;
		if (a_w != m_w || a_h != m_h || a_to.w != m_toW || a_boxH != m_boxH) {
			m_w = a_w, m_h = a_h, m_toW = a_to.w, m_boxH = a_boxH;
			const float s = std::min(float(a_to.w) / float(a_w), float(a_boxH) / float(a_h));
			m_dw = std::clamp(int(float(a_w) * s), 1, a_to.w), m_dh = std::clamp(int(float(a_h) * s), 1, a_boxH);
			Steps(m_x, a_w, m_dw);
			Steps(m_y, a_h, m_dh);
		}
		const auto* a = reinterpret_cast<const uint8_t*>(a_a.data());
		const auto* b = reinterpret_cast<const uint8_t*>(a_b.size() == a_a.size() ? a_b.data() : a_a.data());
		m_mix.resize(bytes);
		for (std::size_t i = 0; i < bytes; ++i) m_mix[i] = uint8_t((a[i] + b[i] + 1) >> 1);

		const std::size_t row = std::size_t(a_to.w) * 4;
		const int         ox = (a_to.w - m_dw) / 2, oy = (a_boxH - m_dh) / 2;
		for (int y = 0; y < a_boxH; ++y) {
			uint8_t* out = a_to.rgba.data() + std::size_t(y) * row;
			for (int x = 0; x < a_to.w; ++x) out[x * 4] = out[x * 4 + 1] = out[x * 4 + 2] = 0, out[x * 4 + 3] = 255;
			if (y < oy || y >= oy + m_dh) continue;
			const Step&    v = m_y[std::size_t(y - oy)];
			const uint8_t* r0 = m_mix.data() + std::size_t(v.from) * std::size_t(a_w) * 4;
			const uint8_t* r1 = m_mix.data() + std::size_t(v.next) * std::size_t(a_w) * 4;
			out += std::size_t(ox) * 4;
			for (int x = 0; x < m_dw; ++x, out += 4) {
				const Step& h = m_x[std::size_t(x)];
				for (int c = 0; c < 3; ++c) {
					const int top = r0[h.from * 4 + c] * (256 - h.part) + r0[h.next * 4 + c] * h.part;
					const int low = r1[h.from * 4 + c] * (256 - h.part) + r1[h.next * 4 + c] * h.part;
					out[c] = uint8_t((top * (256 - v.part) + low * v.part) >> 16);
				}
			}
		}
	}
}
