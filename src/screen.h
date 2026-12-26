// Puts a title's small picture into a box of the phone's canvas: enlarged with sharp pixels (only the pixel edges are
// mixed), in its own proportions, black around it.
#pragma once

#include "core/image.h"

#include <cstdint>
#include <vector>

namespace Arcade
{
	class Screen
	{
	public:
		// a_a and a_b (w x h, bytes R G B x) are averaged: the phone shows about every fourth picture, and what a title
		// draws only every other picture (flicker for see-through things) would be missing or stay on otherwise
		void Draw(Image& a_to, int a_boxH, const std::vector<uint32_t>& a_a, const std::vector<uint32_t>& a_b, int a_w, int a_h);

	private:
		struct Step
		{
			int from = 0, next = 0, part = 0;  // part / 256 of next
		};
		static void Steps(std::vector<Step>& a_out, int a_from, int a_to);

		std::vector<Step>    m_x, m_y;
		std::vector<uint8_t> m_mix;
		int                  m_w = 0, m_h = 0, m_toW = 0, m_boxH = 0, m_dw = 0, m_dh = 0;
	};
}
