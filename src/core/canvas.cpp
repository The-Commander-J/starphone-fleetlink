#include "core/canvas.h"

#include "core/util.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>

#define STB_TRUETYPE_IMPLEMENTATION
#if __has_include(<stb_truetype.h>)
#	include <stb_truetype.h>
#else
#	include <stb/stb_truetype.h>
#endif

namespace NetView
{
	namespace
	{
		struct Face
		{
			std::string    data;
			stbtt_fontinfo info{};
			bool           ok = false;
		};

		std::mutex               g_fontLock;
		bool                     g_fontsTried = false;
		std::vector<std::string> g_extra, g_monoExtra;
		Face                     g_latin, g_fallback, g_cjk, g_icons, g_mono;

		void LoadFace(Face& a_face, const std::vector<std::string>& a_paths)
		{
			for (const auto& p : a_paths) {
				auto bytes = ReadFile(PathFromUtf8(p), 64u << 20);
				if (!bytes) continue;
				a_face.data = std::move(*bytes);
				const auto* d = reinterpret_cast<const unsigned char*>(a_face.data.data());
				const int   off = stbtt_GetFontOffsetForIndex(d, 0);
				if (off >= 0 && stbtt_InitFont(&a_face.info, d, off)) {
					a_face.ok = true;
					return;
				}
			}
		}

		// called with g_fontLock held
		void LoadFonts()
		{
			if (g_fontsTried) return;
			g_fontsTried = true;
			// the phone's fonts: Bahnschrift for Latin text, Segoe for the rest, the icon fonts of Windows 11 / 10
			std::vector<std::string> latin = g_extra;
			for (const char* p : { "C:\\Windows\\Fonts\\bahnschrift.ttf", "C:\\Windows\\Fonts\\segoeui.ttf" }) latin.push_back(p);
			LoadFace(g_latin, latin);
			std::vector<std::string> fallback = g_extra;
			for (const char* p : { "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf" }) fallback.push_back(p);
			LoadFace(g_fallback, fallback);
			LoadFace(g_cjk, { "C:\\Windows\\Fonts\\msyh.ttc", "C:\\Windows\\Fonts\\simhei.ttf" });
			LoadFace(g_icons, { "C:\\Windows\\Fonts\\SegoeIcons.ttf", "C:\\Windows\\Fonts\\segmdl2.ttf" });
			std::vector<std::string> mono = g_monoExtra;
			for (const char* p : { "C:\\Windows\\Fonts\\consola.ttf", "C:\\Windows\\Fonts\\lucon.ttf", "C:\\Windows\\Fonts\\cour.ttf" }) mono.push_back(p);
			LoadFace(g_mono, mono);
		}

		// the face that has a code point, and its glyph index
		const Face* FaceFor(uint32_t cp, int& glyph)
		{
			static const Face* const kIcons[] = { &g_icons };
			static const Face* const kText[] = { &g_latin, &g_fallback, &g_cjk };
			const bool               pua = cp >= 0xE000 && cp <= 0xF8FF;
			const auto               begin = pua ? std::begin(kIcons) : std::begin(kText);
			const auto               end = pua ? std::end(kIcons) : std::end(kText);
			for (auto it = begin; it != end; ++it) {
				const Face* f = *it;
				if (f->ok && (glyph = stbtt_FindGlyphIndex(&f->info, int(cp))) != 0) return f;
			}
			return nullptr;
		}

		uint32_t NextCp(const std::string& s, std::size_t& i)
		{
			const auto c = static_cast<unsigned char>(s[i]);
			int        len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
			if (i + std::size_t(len) > s.size()) len = 1;
			uint32_t cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
			for (int k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + std::size_t(k)]) & 0x3F);
			i += std::size_t(len);
			return cp;
		}

		float Ascent(float px)
		{
			if (!g_latin.ok) return px * 0.8f;
			int a = 0, d = 0, g = 0;
			stbtt_GetFontVMetrics(&g_latin.info, &a, &d, &g);
			return float(a) * stbtt_ScaleForPixelHeight(&g_latin.info, px);
		}

		Rgb Mix(Rgb a, Rgb b, float t)
		{
			return { uint8_t(a.r + (b.r - a.r) * t), uint8_t(a.g + (b.g - a.g) * t), uint8_t(a.b + (b.b - a.b) * t) };
		}
	}

	void SetFontSearch(const std::vector<std::string>& a_paths)
	{
		std::lock_guard lk(g_fontLock);
		g_extra = a_paths;
	}

	void SetMonoFontSearch(const std::vector<std::string>& a_paths)
	{
		std::lock_guard lk(g_fontLock);
		g_monoExtra = a_paths;
	}

	bool FontsLoaded()
	{
		std::lock_guard lk(g_fontLock);
		LoadFonts();
		return g_latin.ok || g_fallback.ok;
	}

	Canvas::Canvas(int a_w, int a_h)
	{
		m_img.w = std::max(1, a_w);
		m_img.h = std::max(1, a_h);
		m_img.rgba.assign(std::size_t(m_img.w) * std::size_t(m_img.h) * 4, 255);
	}

	void Canvas::Blend(int x, int y, Rgb c, float a)
	{
		if (x < 0 || y < 0 || x >= m_img.w || y >= m_img.h || y < m_clipY0 || y >= m_clipY1 || a <= 0.0f) return;
		auto* p = &m_img.rgba[(std::size_t(y) * std::size_t(m_img.w) + std::size_t(x)) * 4];
		if (a >= 1.0f) {
			p[0] = c.r, p[1] = c.g, p[2] = c.b;
		} else {
			p[0] = uint8_t(p[0] + (c.r - p[0]) * a);
			p[1] = uint8_t(p[1] + (c.g - p[1]) * a);
			p[2] = uint8_t(p[2] + (c.b - p[2]) * a);
		}
		p[3] = 255;
	}

	void Canvas::Clip(int a_y0, int a_y1)
	{
		m_clipY0 = std::max(0, a_y0);
		m_clipY1 = std::min(m_img.h, a_y1);
	}

	void Canvas::NoClip()
	{
		m_clipY0 = 0;
		m_clipY1 = m_img.h;
	}

	void Canvas::VGradient(int x, int y, int w, int h, Rgb a, Rgb b)
	{
		for (int j = 0; j < h; ++j) {
			const Rgb c = Mix(a, b, h > 1 ? float(j) / float(h - 1) : 0.0f);
			for (int i = 0; i < w; ++i) Blend(x + i, y + j, c, 1.0f);
		}
	}

	void Canvas::Fill(int x, int y, int w, int h, Rgb c, float a)
	{
		for (int j = std::max(y, m_clipY0); j < std::min(y + h, m_clipY1); ++j)
			for (int i = std::max(0, x); i < std::min(x + w, m_img.w); ++i) Blend(i, j, c, a);
	}

	void Canvas::Frame(int x, int y, int w, int h, int t, Rgb c)
	{
		Fill(x, y, w, t, c);
		Fill(x, y + h - t, w, t, c);
		Fill(x, y + t, t, h - 2 * t, c);
		Fill(x + w - t, y + t, t, h - 2 * t, c);
	}

	void Canvas::Cover(const Image& im, int x, int y, int w, int h)
	{
		if (im.Empty() || w <= 0 || h <= 0) return;
		// scale to cover the box, centred
		const float s = std::max(float(w) / float(im.w), float(h) / float(im.h));
		const float ox = (float(im.w) * s - float(w)) / 2.0f, oy = (float(im.h) * s - float(h)) / 2.0f;
		for (int j = std::max(0, m_clipY0 - y); j < h && y + j < m_clipY1; ++j) {
			const float sy = std::clamp((float(j) + oy + 0.5f) / s - 0.5f, 0.0f, float(im.h - 1));
			const int   y0 = int(sy), y1 = std::min(im.h - 1, y0 + 1);
			const float fy = sy - float(y0);
			for (int i = 0; i < w; ++i) {
				const float sx = std::clamp((float(i) + ox + 0.5f) / s - 0.5f, 0.0f, float(im.w - 1));
				const int   x0 = int(sx), x1 = std::min(im.w - 1, x0 + 1);
				const float fx = sx - float(x0);
				auto px = [&](int xx, int yy, int c) { return float(im.rgba[(std::size_t(yy) * std::size_t(im.w) + std::size_t(xx)) * 4 + std::size_t(c)]); };
				uint8_t     out[3];
				for (int c = 0; c < 3; ++c) {
					const float top = px(x0, y0, c) * (1 - fx) + px(x1, y0, c) * fx;
					const float bot = px(x0, y1, c) * (1 - fx) + px(x1, y1, c) * fx;
					out[c] = uint8_t(std::clamp(top * (1 - fy) + bot * fy, 0.0f, 255.0f));
				}
				Blend(x + i, y + j, { out[0], out[1], out[2] }, 1.0f);
			}
		}
	}

	int Canvas::TextWidth(const std::string& s, float px) const
	{
		std::lock_guard lk(g_fontLock);
		LoadFonts();
		float w = 0;
		for (std::size_t i = 0; i < s.size();) {
			const uint32_t cp = NextCp(s, i);
			int            g = 0;
			const Face*    f = FaceFor(cp, g);
			if (!f) continue;
			int adv = 0, lsb = 0;
			stbtt_GetGlyphHMetrics(&f->info, g, &adv, &lsb);
			w += float(adv) * stbtt_ScaleForPixelHeight(&f->info, px);
		}
		return int(std::ceil(w));
	}

	std::vector<float> Canvas::Positions(const std::string& s, float px) const
	{
		std::vector<float> pos(s.size() + 1, 0.0f);
		std::lock_guard    lk(g_fontLock);
		LoadFonts();
		float w = 0;
		for (std::size_t i = 0; i < s.size();) {
			const std::size_t at = i;
			const uint32_t    cp = NextCp(s, i);
			for (std::size_t k = at; k < i; ++k) pos[k] = w;
			int         g = 0;
			const Face* f = FaceFor(cp, g);
			if (!f) continue;
			int adv = 0, lsb = 0;
			stbtt_GetGlyphHMetrics(&f->info, g, &adv, &lsb);
			w += float(adv) * stbtt_ScaleForPixelHeight(&f->info, px);
		}
		pos[s.size()] = w;
		return pos;
	}

	int Canvas::Text(int x, int y, const std::string& s, float px, Rgb c, float alpha)
	{
		std::lock_guard lk(g_fontLock);
		LoadFonts();
		const float baseline = float(y) + Ascent(px);
		float       pen = float(x);
		for (std::size_t i = 0; i < s.size();) {
			const uint32_t cp = NextCp(s, i);
			int            g = 0;
			const Face*    f = FaceFor(cp, g);
			if (!f) continue;
			const float scale = stbtt_ScaleForPixelHeight(&f->info, px);
			int         adv = 0, lsb = 0;
			stbtt_GetGlyphHMetrics(&f->info, g, &adv, &lsb);
			int            bw = 0, bh = 0, bx = 0, by = 0;
			const float    shift = pen - std::floor(pen);
			unsigned char* bmp = stbtt_GetGlyphBitmapSubpixel(&f->info, scale, scale, shift, 0.0f, g, &bw, &bh, &bx, &by);
			if (bmp) {
				const int gx = int(std::floor(pen)) + bx, gy = int(std::lround(baseline)) + by;
				for (int j = 0; j < bh; ++j)
					for (int k = 0; k < bw; ++k)
						if (const unsigned char v = bmp[j * bw + k]) Blend(gx + k, gy + j, c, alpha * float(v) / 255.0f);
				stbtt_FreeBitmap(bmp, nullptr);
			}
			pen += float(adv) * scale;
		}
		return int(pen) - x;
	}

	void Canvas::MonoText(float x, int y, const std::string& s, float px, float cell, Rgb c, float alpha)
	{
		std::lock_guard lk(g_fontLock);
		LoadFonts();
		const float baseline = float(y) + Ascent(px);
		float       cellX = x;
		for (std::size_t i = 0; i < s.size(); cellX += cell) {
			const uint32_t cp = NextCp(s, i);
			if (cp == ' ') continue;
			int         g = 0;
			const Face* f = nullptr;
			if (g_mono.ok && (g = stbtt_FindGlyphIndex(&g_mono.info, int(cp))) != 0) f = &g_mono;
			else f = FaceFor(cp, g);
			if (!f) continue;
			const float scale = stbtt_ScaleForPixelHeight(&f->info, px);
			int         adv = 0, lsb = 0;
			stbtt_GetGlyphHMetrics(&f->info, g, &adv, &lsb);
			const float    pen = cellX + (cell - float(adv) * scale) / 2;
			int            bw = 0, bh = 0, bx = 0, by = 0;
			const float    shift = pen - std::floor(pen);
			unsigned char* bmp = stbtt_GetGlyphBitmapSubpixel(&f->info, scale, scale, shift, 0.0f, g, &bw, &bh, &bx, &by);
			if (bmp) {
				const int gx = int(std::floor(pen)) + bx, gy = int(std::lround(baseline)) + by;
				for (int j = 0; j < bh; ++j)
					for (int k = 0; k < bw; ++k)
						if (const unsigned char v = bmp[j * bw + k]) Blend(gx + k, gy + j, c, alpha * float(v) / 255.0f);
				stbtt_FreeBitmap(bmp, nullptr);
			}
		}
	}

	void Canvas::TextCentered(int cx, int y, const std::string& s, float px, Rgb c) { Text(cx - TextWidth(s, px) / 2, y, s, px, c); }

	std::string Canvas::Fit(const std::string& s, float px, int maxW) const
	{
		if (TextWidth(s, px) <= maxW) return s;
		std::string cut = s;
		while (!cut.empty()) {
			// drop the last code point
			std::size_t e = cut.size() - 1;
			while (e > 0 && (static_cast<unsigned char>(cut[e]) & 0xC0) == 0x80) --e;
			cut.erase(e);
			const auto t = Trim(cut) + "\xE2\x80\xA6";
			if (TextWidth(t, px) <= maxW) return t;
		}
		return "\xE2\x80\xA6";
	}

	std::vector<std::string> Canvas::Wrap(const std::string& s, float px, int maxW, int maxLines) const
	{
		std::vector<std::string> lines;
		std::string              line;
		const auto               words = Split(Collapse(s), ' ');
		for (std::size_t i = 0; i < words.size(); ++i) {
			const auto& w = words[i];
			const auto  next = line.empty() ? w : line + " " + w;
			if (line.empty() || TextWidth(next, px) <= maxW) {
				line = next;
				continue;
			}
			lines.push_back(line);
			line = w;
			if (int(lines.size()) == maxLines - 1) {
				// the rest goes into the last line, cut to fit
				for (std::size_t k = i + 1; k < words.size(); ++k) line += " " + words[k];
				break;
			}
		}
		if (!line.empty()) lines.push_back(line);
		if (int(lines.size()) > maxLines) lines.resize(std::size_t(maxLines));
		for (auto& l : lines) l = Fit(l, px, maxW);
		return lines;
	}

	bool Canvas::Icon(uint32_t cp, int cx, int cy, float px, Rgb c)
	{
		{
			std::lock_guard lk(g_fontLock);
			LoadFonts();
			if (!g_icons.ok || !stbtt_FindGlyphIndex(&g_icons.info, int(cp))) return false;
		}
		std::string s;
		AppendUtf8(s, cp);
		Text(cx - TextWidth(s, px) / 2, cy - int(px / 2), s, px, c);
		return true;
	}
}
