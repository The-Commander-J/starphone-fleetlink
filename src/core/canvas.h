// Drawing for the canvas pages: an RGBA canvas and text through stb_truetype (the phone's own Windows
// fonts). Taken from StarPhone Reader (src/core/canvas.*), without its tile grid.
#pragma once

#include "core/image.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace NetView
{
	struct Rgb
	{
		uint8_t r = 0, g = 0, b = 0;
	};

	// fonts are loaded once (thread-safe); text is skipped when none is found
	// a_paths: more font files to try before the Windows fonts folder (the tests pass Linux fonts)
	void SetFontSearch(const std::vector<std::string>& a_paths);
	// a fixed-width font for the options page (Consolas, else Lucida Console / Courier New); without one, MonoText
	// sets the normal font into the same cells. a_paths: font files to try first (the tests)
	void SetMonoFontSearch(const std::vector<std::string>& a_paths);
	bool FontsLoaded();

	class Canvas
	{
	public:
		Canvas(int a_w, int a_h);

		int          W() const { return m_img.w; }
		int          H() const { return m_img.h; }
		const Image& Pixels() const { return m_img; }
		Image&&      Take() { return std::move(m_img); }
		Image&       Mut() { return m_img; }  // for effects that move pixels (glitch slices)
		void         Dot(int x, int y, Rgb a_c, float a_alpha = 1.0f) { Blend(x, y, a_c, a_alpha); }

		// later drawing only touches rows a_y0 .. a_y1 - 1
		void Clip(int a_y0, int a_y1);
		void NoClip();

		void VGradient(int x, int y, int w, int h, Rgb a_top, Rgb a_bottom);
		void Fill(int x, int y, int w, int h, Rgb a_c, float a_alpha = 1.0f);
		void Frame(int x, int y, int w, int h, int a_thick, Rgb a_c);
		// the picture scaled to cover the box (cropped at the long side), bilinear
		void Cover(const Image& a_im, int x, int y, int w, int h);

		// UTF-8 text at baseline-independent top a_y; returns the width drawn
		int  Text(int x, int y, const std::string& a_utf8, float a_px, Rgb a_c, float a_alpha = 1.0f);
		int  TextWidth(const std::string& a_utf8, float a_px) const;
		// text on a grid: every code point centred in a cell a_cell wide, from x (the fixed-width font if there is one)
		void MonoText(float x, int y, const std::string& a_utf8, float a_px, float a_cell, Rgb a_c, float a_alpha = 1.0f);
		// the pen position before each byte of the text (size + 1 values; inside a code point: the position before it)
		std::vector<float> Positions(const std::string& a_utf8, float a_px) const;
		void TextCentered(int a_cx, int y, const std::string& a_utf8, float a_px, Rgb a_c);
		// the text cut with "…" to fit a_maxW
		std::string Fit(const std::string& a_utf8, float a_px, int a_maxW) const;
		// word-wrapped lines (at most a_maxLines, the last one cut with "…")
		std::vector<std::string> Wrap(const std::string& a_utf8, float a_px, int a_maxW, int a_maxLines) const;
		// one icon (Segoe Fluent Icons / MDL2 code point) centred at a_cx, a_cy; false if no icon font has it
		bool Icon(uint32_t a_cp, int a_cx, int a_cy, float a_px, Rgb a_c);

	private:
		void Blend(int x, int y, Rgb c, float a);

		Image m_img;
		int   m_clipY0 = 0, m_clipY1 = 1 << 30;
	};
}
