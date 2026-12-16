#include "core/draw.h"
#include "core/image.h"

#include <algorithm>
#include <cmath>

namespace Fleet
{
	namespace
	{
		using namespace Ink;
		const Rgb kTileArtBg{ 12, 17, 23 };
		const Rgb kSelBg{ 31, 42, 54 }, kButton{ 20, 27, 36 }, kButtonLine{ 47, 57, 70 }, kPanelBg{ 18, 25, 34 }, kCard{ 26, 35, 48 },
			kPilotBg{ 21, 41, 30 }, kWarnInk{ 235, 120, 110 }, kRedBg{ 42, 21, 23 }, kTitleBlue{ 74, 159, 224 };

		// ---- geometry: as in Squad Link (docs/display-masse.md) ----
		float Ref(int W, int H) { return W > H ? std::min(float(H) * 1.07f, float(W) * 737.0f / 775.0f) : float(std::min(W, H)); }

		struct Geo
		{
			int   W = 0, H = 0;
			bool  wide = false;
			float s = 1;
			int   pad = 0;
			float hf = 0;
			int   headerBottom = 0;
			int   promptTop = 0, promptH = 0;
			float pf = 0;
		};

		Geo G(int W, int H)
		{
			Geo g;
			g.W = W, g.H = H;
			g.wide = W > H;
			const float m = Ref(W, H);
			g.s = m / 737.0f;
			g.pad = int(m * 0.05f);
			g.hf = m * 0.075f;
			const int hy = int(float(H) * 0.018f);
			g.headerBottom = hy + int(g.hf * 1.22f) + std::max(3, H / 260) + int(18 * g.s);
			const float full = float(H) / 0.9235f;
			g.promptH = int(full * 0.08f);
			g.promptTop = H - g.promptH - int(full * 0.015f);
			g.pf = std::max(12.0f, std::min(full * 0.034f, 25.0f * g.s));
			return g;
		}

		Rgb Mix(Rgb a, Rgb b, float t)
		{
			return Rgb{ uint8_t(a.r + (b.r - a.r) * t), uint8_t(a.g + (b.g - a.g) * t), uint8_t(a.b + (b.b - a.b) * t) };
		}

		// ---- anti-aliased shapes (the canvas only fills boxes) ----
		void Stroke(Canvas& c, float x0, float y0, float x1, float y1, float a_w, Rgb col, float a_alpha = 1.0f, float a_dash = 0)
		{
			const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
			if (len < 0.01f) return;
			const float hw = std::max(0.5f, a_w * 0.5f);
			const int   bx0 = int(std::floor(std::min(x0, x1) - hw - 1)), bx1 = int(std::ceil(std::max(x0, x1) + hw + 1));
			const int   by0 = int(std::floor(std::min(y0, y1) - hw - 1)), by1 = int(std::ceil(std::max(y0, y1) + hw + 1));
			for (int y = std::max(0, by0); y <= std::min(c.H() - 1, by1); ++y)
				for (int x = std::max(0, bx0); x <= std::min(c.W() - 1, bx1); ++x) {
					const float px = float(x) + 0.5f, py = float(y) + 0.5f;
					const float t = std::clamp(((px - x0) * dx + (py - y0) * dy) / (len * len), 0.0f, 1.0f);
					if (a_dash > 0 && std::fmod(t * len, a_dash * 2) > a_dash) continue;
					const float ex = px - (x0 + t * dx), ey = py - (y0 + t * dy);
					const float cov = std::clamp(hw + 0.5f - std::sqrt(ex * ex + ey * ey), 0.0f, 1.0f);
					if (cov > 0) c.Fill(x, y, 1, 1, col, cov * a_alpha);
				}
		}

		// a filled convex polygon (4 x 4 samples a pixel)
		void Poly(Canvas& c, const std::vector<std::pair<float, float>>& p, Rgb col, float a_alpha = 1.0f)
		{
			if (p.size() < 3) return;
			float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
			for (auto& q : p) minx = std::min(minx, q.first), maxx = std::max(maxx, q.first), miny = std::min(miny, q.second), maxy = std::max(maxy, q.second);
			// orientation
			float area = 0;
			for (std::size_t i = 0; i < p.size(); ++i) {
				const auto& a = p[i];
				const auto& b = p[(i + 1) % p.size()];
				area += a.first * b.second - b.first * a.second;
			}
			const float sgn = area >= 0 ? 1.0f : -1.0f;
			for (int y = std::max(0, int(miny)); y <= std::min(c.H() - 1, int(maxy) + 1); ++y)
				for (int x = std::max(0, int(minx)); x <= std::min(c.W() - 1, int(maxx) + 1); ++x) {
					int hits = 0;
					for (int sy = 0; sy < 4; ++sy)
						for (int sx = 0; sx < 4; ++sx) {
							const float px = float(x) + (float(sx) + 0.5f) / 4, py = float(y) + (float(sy) + 0.5f) / 4;
							bool        in = true;
							for (std::size_t i = 0; i < p.size() && in; ++i) {
								const auto& a = p[i];
								const auto& b = p[(i + 1) % p.size()];
								in = sgn * ((b.first - a.first) * (py - a.second) - (b.second - a.second) * (px - a.first)) >= 0;
							}
							hits += in;
						}
					if (hits) c.Fill(x, y, 1, 1, col, a_alpha * float(hits) / 16.0f);
				}
		}

		void PolyLine(Canvas& c, const std::vector<std::pair<float, float>>& p, float w, Rgb col, bool a_closed = true)
		{
			for (std::size_t i = 0; i + (a_closed ? 0 : 1) < p.size(); ++i) {
				const auto& a = p[i];
				const auto& b = p[(i + 1) % p.size()];
				Stroke(c, a.first, a.second, b.first, b.second, w, col);
			}
		}

		void Disc(Canvas& c, float cx, float cy, float r, Rgb col, float a_alpha = 1.0f)
		{
			for (int y = std::max(0, int(cy - r - 1)); y <= std::min(c.H() - 1, int(cy + r + 1)); ++y)
				for (int x = std::max(0, int(cx - r - 1)); x <= std::min(c.W() - 1, int(cx + r + 1)); ++x) {
					const float d = std::hypot(float(x) + 0.5f - cx, float(y) + 0.5f - cy);
					const float cov = std::clamp(r + 0.5f - d, 0.0f, 1.0f);
					if (cov > 0) c.Fill(x, y, 1, 1, col, cov * a_alpha);
				}
		}

		void Ellipse(Canvas& c, float cx, float cy, float rx, float ry, float w, Rgb col, float a_alpha = 1.0f, bool a_dashed = false)
		{
			const int n = std::max(48, int((rx + ry) * 0.5f));
			for (int i = 0; i < n; ++i) {
				if (a_dashed && i % 2) continue;
				const float a0 = 6.2831853f * float(i) / float(n), a1 = 6.2831853f * float(i + 1) / float(n);
				Stroke(c, cx + rx * std::cos(a0), cy + ry * std::sin(a0), cx + rx * std::cos(a1), cy + ry * std::sin(a1), w, col, a_alpha);
			}
		}

		// "taking effect": eight dots in a ring, a bright one going round (a_step: the animation step)
		void Spinner(Canvas& c, float cx, float cy, float r, int a_step, Rgb col)
		{
			for (int k = 0; k < 8; ++k) {
				const float a = float(k) * 0.785398f - 1.5708f;
				const int   behind = ((a_step % 8) - k + 8) % 8;  // 0: the bright head
				Disc(c, cx + r * std::cos(a), cy + r * std::sin(a), r * 0.26f, col, behind == 0 ? 1.0f : std::max(0.15f, 0.8f - 0.12f * float(behind)));
			}
		}

		void FillEllipse(Canvas& c, float cx, float cy, float rx, float ry, Rgb col, float a_alpha)
		{
			for (int y = std::max(0, int(cy - ry)); y <= std::min(c.H() - 1, int(cy + ry)); ++y) {
				const float t = (float(y) + 0.5f - cy) / ry;
				if (std::fabs(t) > 1) continue;
				const float hw = rx * std::sqrt(1 - t * t);
				c.Fill(int(cx - hw), y, int(2 * hw), 1, col, a_alpha);
			}
		}

		// ---- symbols ----
		void Triangle(Canvas& c, float cx, float cy, float r, Rgb col, bool a_filled)
		{
			std::vector<std::pair<float, float>> p = { { cx, cy - r }, { cx + r * 0.95f, cy + r * 0.75f }, { cx - r * 0.95f, cy + r * 0.75f } };
			if (a_filled) Poly(c, p, col);
			else PolyLine(c, p, std::max(1.3f, r * 0.22f), col);
		}

		void Arrow(Canvas& c, float cx, float cy, float r, Rgb col)  // the player's own ship
		{
			Poly(c, { { cx, cy - r }, { cx + r * 0.85f, cy + r * 0.8f }, { cx, cy + r * 0.4f } }, col);
			Poly(c, { { cx, cy - r }, { cx, cy + r * 0.4f }, { cx - r * 0.85f, cy + r * 0.8f } }, col);
		}

		void Square(Canvas& c, float cx, float cy, float r, Rgb col, bool a_filled)
		{
			std::vector<std::pair<float, float>> p = { { cx - r, cy - r }, { cx + r, cy - r }, { cx + r, cy + r }, { cx - r, cy + r } };
			if (a_filled) Poly(c, p, col);
			else PolyLine(c, p, std::max(1.3f, r * 0.25f), col);
		}

		void Diamond(Canvas& c, float cx, float cy, float r, Rgb col, bool a_filled)
		{
			std::vector<std::pair<float, float>> p = { { cx, cy - r }, { cx + r, cy }, { cx, cy + r }, { cx - r, cy } };
			if (a_filled) Poly(c, p, col);
			else PolyLine(c, p, std::max(1.2f, r * 0.25f), col);
		}

		void Planet(Canvas& c, float cx, float cy, float r)
		{
			for (int i = int(r); i > 0; --i) {
				const float t = float(i) / r;
				Disc(c, cx - (1 - t) * r * 0.3f, cy - (1 - t) * r * 0.3f, float(i), Mix(Rgb{ 127, 166, 201 }, Rgb{ 42, 61, 82 }, t));
			}
			Ellipse(c, cx, cy, r, r, 1.0f, kPlanet, 0.8f);
		}

		void WarnTriangle(Canvas& c, float cx, float cy, float r, Rgb col, Rgb ink)
		{
			Poly(c, { { cx, cy - r }, { cx + r * 1.05f, cy + r * 0.8f }, { cx - r * 1.05f, cy + r * 0.8f } }, col);
			c.Fill(int(cx - r * 0.09f), int(cy - r * 0.45f), std::max(1, int(r * 0.2f)), int(r * 0.7f), ink);
			c.Fill(int(cx - r * 0.09f), int(cy + r * 0.38f), std::max(1, int(r * 0.2f)), std::max(1, int(r * 0.2f)), ink);
		}

		// a warning sign drawn as an outline with an exclamation mark in the same colour (illegal targets)
		void WarnOutline(Canvas& c, float cx, float cy, float r, Rgb col)
		{
			const float w = std::max(1.5f, r * 0.14f);
			PolyLine(c, { { cx, cy - r }, { cx + r * 1.1f, cy + r * 0.85f }, { cx - r * 1.1f, cy + r * 0.85f } }, w, col, true);
			Stroke(c, cx, cy - r * 0.42f, cx, cy + r * 0.22f, w * 1.15f, col);
			Disc(c, cx, cy + r * 0.52f, w * 0.75f, col);
		}

		void DrawGlyph(Canvas& c, Glyph a_g, float cx, float cy, float r, Rgb col)
		{
			switch (a_g) {
			case Glyph::kShip: Triangle(c, cx, cy + r * 0.1f, r * 0.85f, col, true); break;
			case Glyph::kFleet:
				Triangle(c, cx, cy - r * 0.35f, r * 0.5f, col, true);
				Triangle(c, cx - r * 0.65f, cy + r * 0.45f, r * 0.45f, col, true);
				Triangle(c, cx + r * 0.65f, cy + r * 0.45f, r * 0.45f, col, true);
				break;
			case Glyph::kInventory: {
				// a crate seen from the corner (Squad Link's inventory icon)
				const float k = r / 11.0f;
				auto        P = [&](float x, float y) { return std::make_pair(cx + (x - 12) * k, cy + (y - 12) * k); };
				const float w = std::max(1.3f, 1.8f * k);
				PolyLine(c, { P(12, 2), P(21, 7), P(21, 17), P(12, 22), P(3, 17), P(3, 7) }, w, col);
				PolyLine(c, { P(3, 7), P(12, 12), P(21, 7) }, w, col, false);
				Stroke(c, P(12, 12).first, P(12, 12).second, P(12, 22).first, P(12, 22).second, w, col);
				break;
			}
			case Glyph::kWarn: WarnTriangle(c, cx, cy, r * 0.9f, col, Rgb{ 14, 19, 27 }); break;
			default: break;
			}
		}

		// a camera (line icon): no picture yet
		void Camera(Canvas& c, float cx, float cy, float r, Rgb col)
		{
			const float w = std::max(1.3f, r * 0.12f);
			const float x0 = cx - r, x1 = cx + r, y0 = cy - r * 0.55f, y1 = cy + r * 0.7f;
			PolyLine(c, { { x0, y0 }, { cx - r * 0.35f, y0 }, { cx - r * 0.22f, y0 - r * 0.3f }, { cx + r * 0.22f, y0 - r * 0.3f }, { cx + r * 0.35f, y0 },
							{ x1, y0 }, { x1, y1 }, { x0, y1 } },
				w, col);
			Ellipse(c, cx, cy + r * 0.08f, r * 0.42f, r * 0.42f, w, col);
			Disc(c, x1 - r * 0.28f, y0 + r * 0.25f, r * 0.08f, col);
		}

		// a stop sign (line icon): a circle with a bar across
		void Stop(Canvas& c, float cx, float cy, float r, Rgb col)
		{
			const float w = std::max(1.5f, r * 0.16f);
			Ellipse(c, cx, cy, r, r, w, col);
			Stroke(c, cx - r * 0.7f, cy + r * 0.7f, cx + r * 0.7f, cy - r * 0.7f, w, col);
		}

		// ---- the page frame ----
		const Image& Backdrop(int W, int H)
		{
			// near-black with a faint star chart grid and a few stars (made once per size)
			static Image img;
			if (img.w == W && img.h == H) return img;
			Canvas    c(W, H);
			const int grid = std::max(20, int(Ref(W, H) * 0.065f));
			for (int y = 0; y < H; ++y) {
				Rgb row = Mix(kBgTop, kBgBottom, float(y) / float(std::max(1, H - 1)));
				if (y % 4 == 0) row = Mix(row, kInk, 0.02f);
				c.Fill(0, y, W, 1, row);
			}
			for (int x = grid; x < W; x += grid) c.Fill(x, 0, 1, H, kInk, 0.025f);
			for (int y = grid; y < H; y += grid) c.Fill(0, y, W, 1, kInk, 0.025f);
			uint32_t n = 2463534242u;
			for (int i = 0; i < W * H / 6000; ++i) {
				n ^= n << 13, n ^= n >> 17, n ^= n << 5;
				const int x = int(n % uint32_t(W));
				n ^= n << 13, n ^= n >> 17, n ^= n << 5;
				const int y = int(n % uint32_t(H));
				c.Fill(x, y, 1, 1, Rgb{ 143, 180, 217 }, 0.25f + float(n % 40) / 100.0f);
			}
			img = c.Take();
			return img;
		}

		void Begin(Canvas& c) { c.Cover(Backdrop(c.W(), c.H()), 0, 0, c.W(), c.H()); }

		// "FleetLink": "Link" in blue; at the right a combat pill and a dim note
		void Header(Canvas& c, const Geo& g, const std::string& a_title, const std::string& a_right, bool a_combat = false, const std::string& a_combat_label = "")
		{
			const int   hy = int(float(g.H) * 0.018f);
			const float cf = g.hf * 0.4f;
			int         rx = g.W - g.pad;
			if (!a_right.empty()) {
				const std::string r = c.Fit(a_right, cf, g.W / 2);
				rx -= c.TextWidth(r, cf);
				c.Text(rx, hy + int(g.hf * 0.3f), r, cf, kDim);
				rx -= int(12 * g.s);
			}
			if (a_combat) {
				const float pf = 14.0f * g.s;
				const std::string t = "X " + a_combat_label;
				const int   pw = c.TextWidth(t, pf) + int(18 * g.s), ph = int(26 * g.s);
				const int   px = rx - pw, py = hy + int(g.hf * 0.3f) - int(3 * g.s);
				c.Fill(px, py, pw, ph, kRedLine);
				c.Text(px + int(9 * g.s), py + int(5 * g.s), t, pf, kInk);
			}
			if (a_title == "FleetLink") {
				const int x = g.pad + c.Text(g.pad, hy, "Fleet", g.hf, kInk);
				c.Text(x, hy, "Link", g.hf, kTitleBlue);
			} else c.Text(g.pad, hy, a_title, g.hf, kInk);
			const int sy = hy + int(g.hf * 1.22f), sw = std::max(8, int(Ref(g.W, g.H)) / 22);
			for (int i = 0; i < 4; ++i) c.Fill(g.pad + i * sw, sy, sw, std::max(3, g.H / 260), kStripe[i]);
		}

		void DrawPrompts(Canvas& c, const Geo& g, const Prompts& v, const std::string& a_left = "", Rgb a_leftColor = kDim)
		{
			float pf = g.pf;
			auto  width = [&](float f) {
                int w = 0;
                for (const auto& [key, label] : v)
                    w += c.TextWidth(label, f) + c.TextWidth(key, f * 0.85f) + int(f * 0.8f) + int(f * 0.4f) + int(f * 1.1f);
                if (!a_left.empty()) w += std::min(c.TextWidth(a_left, f * 0.6f), int(g.W * 0.3f)) + int(f);
                return w;
			};
			while (pf > 8.0f && width(pf) > g.W - 2 * g.pad) pf *= 0.94f;
			c.Fill(g.pad, g.promptTop, g.W - 2 * g.pad, 1, kLine);
			const int boxH = int(pf * 1.45f), by = g.promptTop + (g.promptH - boxH) / 2;
			int       x = g.W - g.pad;
			for (auto it = v.rbegin(); it != v.rend(); ++it) {
				x -= c.TextWidth(it->second, pf);
				c.Text(x, by + int(pf * 0.2f), it->second, pf, kInk);
				const int kw = c.TextWidth(it->first, pf * 0.85f) + int(pf * 0.8f);
				x -= kw + int(pf * 0.4f);
				c.Frame(x, by, kw, boxH, 2, kInk);
				c.Text(x + int(pf * 0.4f), by + int(pf * 0.28f), it->first, pf * 0.85f, kInk);
				x -= int(pf * 1.1f);
			}
			if (!a_left.empty()) {
				const float lf = std::max(10.0f, 13.0f * g.s);
				c.Text(g.pad, by + int(pf * 0.35f), c.Fit(a_left, lf, std::max(0, x - g.pad - int(pf * 0.5f))), lf, a_leftColor);
			}
		}

		// a bar of segments: hull (green) or shield (blue)
		void Segments(Canvas& c, int x, int y, int w, int h, float a_v, Rgb col, int n = 7)
		{
			const int gap = std::max(1, h / 3), sw = std::max(2, (w - gap * (n - 1)) / n);
			const int on = a_v < 0 ? 0 : int(std::ceil(a_v * float(n) - 0.01f));
			for (int i = 0; i < n; ++i) c.Fill(x + i * (sw + gap), y, sw, h, i < on ? col : Rgb{ 42, 49, 60 });
		}

		Rgb HullColor(float v) { return v < 0.3f ? kRedLine : v < 0.6f ? kYellow : kGreenLine; }

		int Chip(Canvas& c, int a_right, int y, const std::string& t, Rgb line, Rgb ink, float f, bool a_fill = false)
		{
			const int w = c.TextWidth(t, f) + int(f * 1.1f), h = int(f * 1.7f), x = a_right - w;
			if (a_fill) c.Fill(x, y, w, h, line);
			else c.Frame(x, y, w, h, std::max(1, int(f / 8)), line);
			c.TextCentered(x + w / 2, y + int(f * 0.3f), t, f, a_fill ? kInk : ink);
			return w;
		}

		void Shade(Canvas& c, int x, int y, int w, int h) { c.Fill(x, y, w, h, Rgb{ 0, 0, 0 }, 0.62f); }

		// diagonal warning stripes (red on dark) between two thin red lines
		void HazardBand(Canvas& c, int x, int y, int w, int h, float s)
		{
			const Rgb stripe{ 214, 74, 58 }, dark{ 30, 16, 18 };
			c.Fill(x, y, w, h, dark);
			const int period = std::max(8, int(18 * s)), on = period / 2;
			for (int r = 0; r < h; ++r)
				for (int sx = x - period - ((h - r) % period); sx < x + w; sx += period) {
					const int a = std::max(sx, x), b = std::min(sx + on, x + w);
					if (b > a) c.Fill(a, y + r, b - a, 1, stripe);
				}
			const int line = std::max(1, int(1.5f * s));
			c.Fill(x, y, w, line, stripe);
			c.Fill(x, y + h - line, w, line, stripe);
		}

		void DrawMenu(Canvas& c, const Geo& g, const Menu& m, int x, int y, int w)
		{
			if (!m.open) return;
			const float s = g.s, tf = 12.0f * s, f = 17.0f * s, nf = 13.0f * s;
			const int   rowH = int(38 * s), pad = int(14 * s);
			const int   ind = m.red ? int(36 * s) : 0;  // the warning triangle in front of an illegal order
			std::vector<std::string> note = m.note.empty() ? std::vector<std::string>{} : c.Wrap(m.note, nf, w - 2 * pad - ind, 3);
			// long lists (a crew member and many ships) scroll: a window of rows around the selection
			const int   n = int(m.items.size());
			const int   band = m.red ? std::max(6, int(11 * s)) : 0;  // hazard stripes above and below an illegal order
			const int   fixed = int(34 * s) + int(10 * s) + 2 * band + (note.empty() ? 0 : int(note.size()) * int(nf * 1.45f) + int(16 * s));
			const int   vis = std::clamp((g.promptTop - int(14 * s) - fixed) / std::max(1, rowH), 3, std::max(3, n));
			const int   shown = std::min(n, vis);
			const int   first = n > vis ? std::clamp(m.sel - vis / 2, 0, n - vis) : 0;
			const int   h = fixed + rowH * shown;
			y = std::clamp(y, int(8 * s), g.promptTop - h - int(6 * s));
			const Rgb edge = m.red ? kRedLine : kInk;
			c.Fill(x, y, w, h, m.red ? kRedBg : Rgb{ 24, 32, 43 });
			c.Frame(x, y, w, h, std::max(2, int(2 * s)), edge);
			if (band) {
				HazardBand(c, x, y, w, band, s);
				HazardBand(c, x, y + h - band, w, band, s);
				y += band;
			}
			std::string more;
			if (n > vis) more = std::string(first > 0 ? "\xe2\x96\xb2" : "") + (first + vis < n ? "\xe2\x96\xbc" : "") + " " + std::to_string(m.sel + 1) + "/" + std::to_string(n);
			const int mw = more.empty() ? 0 : c.TextWidth(more, tf);
			c.Text(x + pad, y + int(11 * s), c.Fit(m.title, tf, w - 2 * pad - mw - int(8 * s)), tf, m.red ? kRed : kDim);
			if (mw) c.Text(x + w - pad - mw, y + int(11 * s), more, tf, kDim);
			int ry = y + int(34 * s);
			for (int i = first; i < first + shown; ++i, ry += rowH) {
				const Button& b = m.items[std::size_t(i)];
				if (i == m.sel) {
					c.Fill(x + 3, ry, w - 6, rowH, Rgb{ 42, 54, 68 });
					c.Frame(x + 3, ry, w - 6, rowH, std::max(2, int(2 * s)), kInk);
				}
				int tx = x + pad;
				if (b.glyph != Glyph::kNone) {
					DrawGlyph(c, b.glyph, float(tx) + 11 * s, float(ry) + float(rowH) / 2, 10 * s, b.enabled ? b.glyphColor : kGrey);
					tx += int(30 * s);
				}
				const Rgb ink = !b.enabled ? Rgb{ 93, 103, 117 } : b.danger ? kWarnInk : kInk;
				const int rw = b.right.empty() ? 0 : c.TextWidth(b.right, 13.0f * s);
				c.Text(tx, ry + int(9 * s), c.Fit(b.label, f, x + w - pad - rw - tx - int(8 * s)), f, ink);
				if (rw) c.Text(x + w - pad - rw, ry + int(12 * s), b.right, 13.0f * s, kDim);
			}
			if (!note.empty()) {
				int ny = ry + int(8 * s);
				c.Fill(x + pad, ny - int(4 * s), w - 2 * pad, 1, m.red ? Rgb{ 90, 42, 42 } : kLine);
				if (m.red) WarnOutline(c, float(x + pad) + 13 * s, float(ny) + 5 * s + nf * 0.6f, 13 * s, kRed);
				for (const auto& l : note) {
					c.Text(x + pad + ind, ny + int(4 * s), l, nf, m.red ? kRed : kDim);
					ny += int(nf * 1.45f);
				}
			}
		}

		// the detail panel at the right of the map and of the ship list
		void DrawPanel(Canvas& c, const Geo& g, const Panel& p, int x, int y, int w, int h)
		{
			if (!p.show) return;
			const float s = g.s;
			c.Fill(x, y, w, h, kPanelBg, 0.9f);
			c.Fill(x, y, std::max(3, int(4 * s)), h, p.edge);
			const int ix = x + int(18 * s), iw = w - int(30 * s);
			int       cy = y + int(12 * s);
			c.Text(ix, cy, c.Fit(p.title, 23.0f * s, iw), 23.0f * s, p.titleColor);
			cy += int(30 * s);
			if (p.spin >= 0) {
				Spinner(c, float(ix) + 7 * s, float(cy) + 8 * s, 6 * s, p.spin, kBlue);
				c.Text(ix + int(20 * s), cy, c.Fit(p.busyText, 13.5f * s, iw - int(20 * s)), 13.5f * s, kBlue);
				cy += int(24 * s);
			}
			if (!p.sub.empty()) {
				c.Text(ix, cy, c.Fit(p.sub, 13.5f * s, iw), 13.5f * s, kDim);
				cy += int(24 * s);
			}
			if (p.photoSlot) {
				const int ph = std::min(int(150 * s), iw * 9 / 16);
				if (!p.photo.Empty()) {
					c.Cover(p.photo, ix, cy, iw, ph);
					c.Frame(ix, cy, iw, ph, 1, kButtonLine);
				} else {
					for (int xx = ix; xx < ix + iw; xx += 6) c.Fill(xx, cy, 3, 1, kGrey), c.Fill(xx, cy + ph - 1, 3, 1, kGrey);
					for (int yy = cy; yy < cy + ph; yy += 6) c.Fill(ix, yy, 1, 3, kGrey), c.Fill(ix + iw - 1, yy, 1, 3, kGrey);
					Camera(c, float(ix + iw / 2), float(cy + ph / 2) - 14 * s, 15 * s, kDim);
					c.TextCentered(ix + iw / 2, cy + ph / 2 + int(10 * s), c.Fit(p.photoEmpty, 14.0f * s, iw - 10), 14.0f * s, kDim);
				}
				if (p.photoFocus) c.Frame(ix - 3, cy - 3, iw + 6, ph + 6, std::max(2, int(2.5f * s)), kInk);
				cy += ph + int(12 * s);
			}
			const int lw = int(92 * s);
			auto      bar = [&](const std::string& a_label, float v, Rgb col, const std::string& a_text) {
                c.Text(ix, cy, a_label, 14.0f * s, kDim);
                if (!a_text.empty()) c.Text(ix + lw, cy, a_text, 14.0f * s, kYellow);
                else Segments(c, ix + lw, cy + int(4 * s), std::min(iw - lw, int(150 * s)), std::max(4, int(8 * s)), v, col);
                cy += int(24 * s);
			};
			if (p.hull > -2) bar(p.hullLabel, p.hull, p.hull >= 0 ? HullColor(p.hull) : kGrey, "");
			if (p.shield > -2 || !p.shieldText.empty()) bar(p.shieldLabel, p.shield, kBlueLine, p.shieldText);
			// the sections get the room above the facts and the fields; lists that do not fit end in "+N Angreifer"
			const int secH = int(23 * s), lineH = int(22 * s);
			int       bottom = y + h - int(12 * s) - int(6 * s);
			if (!p.hint.empty()) bottom -= int(30 * s);
			for (const Field& f : p.fields) bottom -= int(34 * s) + int(6 * s) + (f.button ? 0 : int(17 * s));
			bottom -= int(p.facts.size()) * int(24 * s);
			std::vector<std::size_t> shown;
			for (const auto& sec : p.sections) shown.push_back(sec.second.size());
			auto cut = [&](std::size_t i) { return i < p.more.size() && !p.more[i].empty(); };
			auto need = [&] {
				int t = 0;
				for (std::size_t i = 0; i < shown.size(); ++i)
					t += secH + int(shown[i] + (shown[i] < p.sections[i].second.size() ? 1 : 0)) * lineH;
				return t;
			};
			while (cy + need() > bottom) {
				std::size_t best = shown.size();
				for (std::size_t i = 0; i < shown.size(); ++i)
					if (cut(i) && shown[i] > 1 && (best == shown.size() || shown[i] > shown[best])) best = i;
				if (best == shown.size()) break;
				--shown[best];
			}
			for (std::size_t si = 0; si < p.sections.size(); ++si) {
				const auto& [title, lines] = p.sections[si];
				cy += int(4 * s);
				c.Text(ix, cy, title, 11.5f * s, kDim);
				if (lines.size() > 1 && cut(si)) {
					const std::string n = std::to_string(lines.size());
					c.Text(ix + iw - c.TextWidth(n, 11.5f * s), cy, n, 11.5f * s, kDim);
				}
				cy += int(19 * s);
				for (std::size_t li = 0; li < shown[si]; ++li) {
					const Line& l = lines[li];
					const int rw = l.right.empty() ? 0 : c.TextWidth(l.right, 14.5f * s);
					c.Text(ix, cy, c.Fit(l.text, 15.5f * s, iw - rw - int(8 * s)), 15.5f * s, l.color);
					if (rw) c.Text(ix + iw - rw, cy + int(1 * s), l.right, 14.5f * s, kDim);
					cy += lineH;
				}
				if (shown[si] < lines.size()) {
					const std::string t = "+" + std::to_string(lines.size() - shown[si]) + " " + p.more[si];
					const Rgb col = lines[shown[si]].color;
					const int tw = c.TextWidth(t, 13.5f * s);
					for (int xx = ix; xx < ix + tw + int(12 * s); xx += 6) c.Fill(xx, cy - int(2 * s), 3, 1, col), c.Fill(xx, cy + int(17 * s), 3, 1, col);
					c.Text(ix + int(6 * s), cy, t, 13.5f * s, col);
					cy += lineH;
				}
			}
			for (std::size_t fi = 0; fi < p.facts.size(); ++fi) {
				const auto& [label, value] = p.facts[fi];
				c.Text(ix, cy + int(4 * s), label, 14.0f * s, kDim);
				int vw = c.Text(ix + lw, cy + int(4 * s), c.Fit(value, 15.0f * s, iw - lw), 15.0f * s, kInk);
				if (fi + 1 == p.facts.size() && !p.chips.empty()) {
					// the roles on board, as on the crew board
					int       x = ix + lw + vw + int(12 * s);
					const int chw = int(34 * s), chh = int(16 * s);
					for (const auto& [t, col] : p.chips) {
						if (x + chw > ix + iw) break;
						c.Fill(x, cy + int(5 * s), chw, chh, col);
						c.TextCentered(x + chw / 2, cy + int(7 * s), t, 10.0f * s, Rgb{ 14, 19, 27 });
						x += chw + 2;
					}
				}
				cy += int(24 * s);
			}
			// fields at the bottom
			int fy = y + h - int(12 * s);
			if (!p.hint.empty()) {
				fy -= int(30 * s);
				c.Fill(ix, fy, iw, 1, kLine);
				c.TextCentered(ix + iw / 2, fy + int(9 * s), c.Fit(p.hint, 13.5f * s, iw), 13.5f * s, kDim);
			}
			const int fh = int(34 * s), lh = int(17 * s);
			for (int i = int(p.fields.size()) - 1; i >= 0; --i) {
				const Field& f = p.fields[std::size_t(i)];
				fy -= fh + int(6 * s);
				const int top = fy;
				const bool sel = i == p.field;
				if (f.button) {
					c.Fill(ix, top, iw, fh, kButton);
					c.Frame(ix, top, iw, fh, std::max(1, int(1.5f * s)), f.danger ? kRedLine : kButtonLine);
					c.TextCentered(ix + iw / 2, top + int(8 * s), f.value, 15.5f * s, f.danger ? kWarnInk : kInk);
				} else {
					c.Fill(ix, top, iw, fh, sel ? Rgb{ 34, 47, 62 } : kButton);
					c.Frame(ix, top, iw, fh, 1, kButtonLine);
					c.Text(ix + int(10 * s), top + int(8 * s), "<", 15.5f * s, kInk);
					const int aw = c.TextWidth(">", 15.5f * s);
					c.Text(ix + iw - int(10 * s) - aw, top + int(8 * s), ">", 15.5f * s, kInk);
					c.TextCentered(ix + iw / 2, top + int(8 * s), c.Fit(f.value, 15.5f * s, iw - int(50 * s)), 15.5f * s, f.color);
					fy -= lh;
					c.Text(ix, fy + int(1 * s), f.label, 11.5f * s, kDim);
				}
				if (sel) c.Frame(ix - 3, top - 3, iw + 6, fh + 6, std::max(2, int(2.5f * s)), kInk);
			}
		}
	}

	namespace
	{
		// the status bar under the map (landscape): the selection with hull, shield and facts at the left, then one column
		// per section (ZIEL, ANGEGRIFFEN VON, INHALT); a list that does not fit ends in "+N Angreifer"
		void DrawStatusBar(Canvas& c, const Geo& g, const Panel& p, int x, int y, int w, int h)
		{
			if (!p.show) return;
			const float s = g.s;
			c.Fill(x, y, w, h, kPanelBg, 0.9f);
			c.Fill(x, y, w, std::max(3, int(3 * s)), p.edge);
			const int pad = int(14 * s), gap = int(18 * s);
			const int ix = x + pad, iw = w - 2 * pad, top = y + int(12 * s);
			int       bottom = y + h - int(8 * s);
			if (!p.hint.empty()) {
				const int hy = bottom - int(18 * s);
				c.Fill(ix, hy - int(5 * s), iw, 1, kLine);
				c.TextCentered(ix + iw / 2, hy, c.Fit(p.hint, 12.5f * s, iw), 12.5f * s, kDim);
				bottom = hy - int(9 * s);
			}
			// the selection
			const int w1 = p.sections.empty() ? iw : int(float(iw) * 0.36f);
			int       cy = top;
			c.Text(ix, cy, c.Fit(p.title, 21.0f * s, w1), 21.0f * s, p.titleColor);
			cy += int(28 * s);
			if (p.spin >= 0) {
				Spinner(c, float(ix) + 6 * s, float(cy) + 7 * s, 5 * s, p.spin, kBlue);
				c.Text(ix + int(16 * s), cy, c.Fit(p.busyText, 12.5f * s, w1 - int(16 * s)), 12.5f * s, kBlue);
				cy += int(20 * s);
			} else if (!p.sub.empty()) {
				c.Text(ix, cy, c.Fit(p.sub, 12.5f * s, w1), 12.5f * s, kDim);
				cy += int(20 * s);
			}
			cy += int(4 * s);
			const int lw = int(74 * s), rowH = int(20 * s);
			auto      row = [&](const std::string& a_label) {
                c.Text(ix, cy, c.Fit(a_label, 13.0f * s, lw - int(4 * s)), 13.0f * s, kDim);
			};
			if (p.hull > -2) {
				row(p.hullLabel);
				Segments(c, ix + lw, cy + int(4 * s), std::min(w1 - lw, int(150 * s)), std::max(4, int(7 * s)), p.hull, p.hull >= 0 ? HullColor(p.hull) : kGrey);
				cy += rowH;
			}
			if (p.shield > -2 || !p.shieldText.empty()) {
				row(p.shieldLabel);
				if (!p.shieldText.empty()) c.Text(ix + lw, cy, p.shieldText, 13.0f * s, kYellow);
				else Segments(c, ix + lw, cy + int(4 * s), std::min(w1 - lw, int(150 * s)), std::max(4, int(7 * s)), p.shield, kBlueLine);
				cy += rowH;
			}
			for (const auto& [label, value] : p.facts) {
				if (cy + rowH > bottom) break;
				row(label);
				c.Text(ix + lw, cy, c.Fit(value, 13.5f * s, w1 - lw), 13.5f * s, kInk);
				cy += rowH;
			}
			// the sections, side by side: two share the room 40 : 60 (the target, the attackers), else evenly
			const int n = int(p.sections.size());
			if (!n) return;
			int       sx = ix + w1 + gap;
			const int rest = ix + iw - sx;
			for (int si = 0; si < n; ++si) {
				const auto& [title, lines] = p.sections[std::size_t(si)];
				const int   sw = n == 2 ? (si == 0 ? int(float(rest - gap) * 0.4f) : rest - gap - int(float(rest - gap) * 0.4f)) : (rest - gap * (n - 1)) / n;
				const bool  cut = std::size_t(si) < p.more.size() && !p.more[std::size_t(si)].empty();
				int         ly = top + int(2 * s);
				c.Text(sx, ly, c.Fit(title, 11.0f * s, sw - int(30 * s)), 11.0f * s, kDim);
				if (cut && lines.size() > 1) {
					const std::string k = std::to_string(lines.size());
					c.Text(sx + sw - c.TextWidth(k, 11.0f * s), ly, k, 11.0f * s, kDim);
				}
				ly += int(20 * s);
				const int lh = int(22 * s);
				const int fit = std::max(1, (bottom - ly) / lh);
				std::size_t shown = std::min(lines.size(), std::size_t(fit));
				if (cut && lines.size() > shown) shown = std::size_t(std::max(1, fit - 1));
				for (std::size_t li = 0; li < shown; ++li) {
					const Line& l = lines[li];
					const int   rw = l.right.empty() ? 0 : c.TextWidth(l.right, 12.5f * s);
					c.Text(sx, ly, c.Fit(l.text, 14.5f * s, sw - rw - int(8 * s)), 14.5f * s, l.color);
					if (rw) c.Text(sx + sw - rw, ly + int(2 * s), l.right, 12.5f * s, kDim);
					c.Fill(sx, ly + lh - int(3 * s), sw, 1, Rgb{ 28, 37, 48 });
					ly += lh;
				}
				if (cut && shown < lines.size()) {
					const std::string t = "+" + std::to_string(lines.size() - shown) + " " + p.more[std::size_t(si)];
					const Rgb         col = lines[shown].color;
					const int         tw = c.TextWidth(t, 13.0f * s) + int(12 * s);
					const int         by = ly + int(2 * s), bh = int(19 * s);
					for (int xx = sx; xx < sx + tw; xx += 6) c.Fill(xx, by, 3, 1, col), c.Fill(xx, by + bh, 3, 1, col);
					for (int yy = by; yy < by + bh; yy += 6) c.Fill(sx, yy, 1, 3, col), c.Fill(sx + tw, yy, 1, 3, col);
					c.Text(sx + int(6 * s), by + int(3 * s), t, 13.0f * s, col);
				}
				sx += sw + gap;
			}
		}
	}

	// ---- the map's projection ----
	void MapGeo::Project(float x, float y, float z, float& a_fx, float& a_fy, float& a_ty) const
	{
		// the plane: a tilted disc, ahead is up; beyond the range the point sits on the rim
		float d = std::sqrt(x * x + y * y), k = rx / range;
		if (d * k > rx * 0.98f && d > 0) {
			const float f = rx * 0.98f / (d * k);
			x *= f, y *= f, z *= f;
		}
		a_fx = cx + x * k;
		a_fy = cy - y * k * ry / rx;
		a_ty = a_fy - std::clamp(z * zScale, -ry * 1.4f, ry * 1.4f);
	}

	namespace
	{
		// the stacked start page (landscape): live pictures over the whole tile, the title at the top left
		void Badges(Canvas& c, float s, const Tile& t, int right, int y)
		{
			// one under the other: the symbol, then the number, right-aligned
			const float f = 15.0f * s;
			int         nw = 0;
			for (const auto& b : t.badges) nw = std::max(nw, c.TextWidth(b.text, f));
			for (const auto& b : t.badges) {
				const int   tx = right - c.TextWidth(b.text, f);
				const float gx = float(right - nw) - 14 * s, gy = float(y) + 9 * s;
				c.Text(tx, y, b.text, f, b.color);
				if (b.glyph == 1) Square(c, gx, gy, 5 * s, b.color, true);
				else if (b.glyph == 2) Diamond(c, gx, gy, 5.5f * s, b.color, false);
				else Triangle(c, gx, gy, 6 * s, b.color, true);
				y += int(24 * s);
			}
		}

		void MiniMap(Canvas& c, float s, const HomeScene& v, float cx, float cy, float rx, float ry, float a)
		{
			const Rgb holo{ 79, 214, 208 };
			FillEllipse(c, cx, cy, rx, ry, holo, 0.05f * a);
			FillEllipse(c, cx, cy, rx * 0.5f, ry * 0.5f, holo, 0.035f * a);
			for (int i = 1; i <= 3; ++i) Ellipse(c, cx, cy, rx + float(i) * 1.5f * s, ry + float(i) * 1.5f * s, 1.5f * s, holo, 0.1f / float(i) * a);
			Ellipse(c, cx, cy, rx, ry, 1.4f * s, holo, 0.9f * a);
			for (int d = 0; d < 360; d += 15) {  // the bearing scale, coarser
				const float an = float(d) * 0.0174533f, sx = std::sin(an), sy = -std::cos(an);
				const bool  major = d % 90 == 0;
				const float r1 = 1.0f + (major ? 0.06f : 0.03f);
				Stroke(c, cx + sx * rx * 1.01f, cy + sy * ry * 1.01f, cx + sx * rx * r1, cy + sy * ry * r1, 1.0f * s, holo, (major ? 0.8f : 0.45f) * a);
			}
			for (const float side : { -1.0f, 1.0f }) {
				const float an = side * 0.785398f;
				Stroke(c, cx, cy, cx + std::sin(an) * rx * 0.96f, cy - std::cos(an) * ry * 0.96f, 1.0f * s, holo, 0.22f * a);
			}
			Ellipse(c, cx, cy, rx / 3, ry / 3, 0.9f * s, holo, 0.35f * a, true);
			Ellipse(c, cx, cy, rx * 2 / 3, ry * 2 / 3, 0.8f * s, holo, 0.22f * a, true);
			if (v.mapRing > 0) {
				const float rr = std::clamp(v.mapRing / v.mapRange, 0.05f, 1.0f);
				Ellipse(c, cx, cy, rx * rr, ry * rr, 1.0f, kGreenLine, 0.5f * a, true);
			}
			MapGeo m;
			m.cx = cx, m.cy = cy, m.rx = rx, m.ry = ry, m.range = v.mapRange, m.zScale = ry / v.mapRange;
			struct P
			{
				const MapContact* k;
				float             fx, fy, ty;
			};
			std::vector<P> pts;
			for (const auto& k : v.map) {
				if (k.kind == Kind::kPlanet || k.side == Side::kPlayer) continue;
				P p{ &k, 0, 0, 0 };
				m.Project(k.x, k.y, k.z, p.fx, p.fy, p.ty);
				pts.push_back(p);
			}
			std::sort(pts.begin(), pts.end(), [](const P& a1, const P& b1) { return a1.fy < b1.fy; });
			auto color = [](const MapContact& k) {
				if (k.kind == Kind::kCargo) return kInk;
				return k.side == Side::kFleet ? Radar::kFriend : k.side == Side::kEnemy ? Radar::kFoe : Radar::kNeutral;
			};
			for (const auto& p : pts) {
				const Rgb col = color(*p.k);
				FillEllipse(c, p.fx, p.fy, 2.5f * s, 1.3f * s, col, 0.6f * a);
				if (std::fabs(p.ty - p.fy) > 3) Stroke(c, p.fx, p.fy, p.fx, p.ty, 1.2f * s, Mix(kPanelBg, col, a), 0.8f, p.ty > p.fy ? 2.5f * s : 0);
			}
			for (const auto& p : pts) {
				const Rgb  col = Mix(kPanelBg, color(*p.k), a);
				const bool above = p.k->z >= -20;
				if (Radar::kHalo > 0) FillEllipse(c, p.fx, p.ty, 6.5f * s, 6.5f * s, Rgb{ 5, 8, 12 }, Radar::kHalo * a);
				if (p.k->kind == Kind::kStation) Square(c, p.fx, p.ty, 5 * s, col, above);
				else if (p.k->kind == Kind::kCargo) Diamond(c, p.fx, p.ty, 4.5f * s, col, false);
				else Triangle(c, p.fx, p.ty, 5.5f * s, col, above);
			}
			Arrow(c, cx, cy - 3 * s, 7 * s, Mix(kPanelBg, kGreen, a));
		}

		void MiniBoard(Canvas& c, float s, const HomeScene& v, int x, int y, int w, int h)
		{
			const int n = std::max(1, int(v.board.size())), gap = int(8 * s);
			const int cw = (w - gap * (n - 1)) / n, rh = int(22 * s);
			for (int i = 0; i < n && i < int(v.board.size()); ++i) {
				const MiniColumn& col = v.board[std::size_t(i)];
				const int          cx = x + i * (cw + gap);
				c.Fill(cx, y, cw, std::max(2, int(3 * s)), col.free ? kYellow : kBlueLine);
				c.Text(cx, y + int(7 * s), c.Fit(col.title, 12.0f * s, cw), 12.0f * s, col.free ? kYellow : kDim);
				int ry = y + int(28 * s);
				for (std::size_t k = 0; k < col.crew.size(); ++k) {
					if (ry + rh > y + h) {
						c.Text(cx + int(4 * s), ry + int(2 * s), "+" + std::to_string(col.crew.size() - k), 11.5f * s, kDim);
						break;
					}
					const bool pilot = col.crew[k].second;
					c.Fill(cx, ry, cw, rh - int(4 * s), pilot ? kPilotBg : kCard);
					if (pilot) c.Frame(cx, ry, cw, rh - int(4 * s), 1, kGreenLine);
					c.Text(cx + int(6 * s), ry + int(3 * s), c.Fit(col.crew[k].first, 11.5f * s, cw - int(12 * s)), 11.5f * s, kInk);
					ry += rh;
				}
			}
		}

		// the fleet tile's picture (variant C, Michael's choice): carried in the DLL, decoded once
		const Image& FleetArt()
		{
			static const Image art = []() {
				static const unsigned char bytes[] = {
#include "core/fleet_art.inc"
				};
				Image im;
				if (!DecodeFit(std::string(reinterpret_cast<const char*>(bytes), sizeof(bytes)), 800, 640, im)) im = {};
				return im;
			}();
			return art;
		}

		// over the picture: dark at the bottom (into the tile) and behind the title, a faint grid, corner marks
		void ArtOverlay(Canvas& c, float s, int x, int y, int w, int h)
		{
			const int st = std::max(2, int(3 * s));
			for (int yy = 0; yy < h; yy += 2) {
				const float fy = float(yy) / float(h);
				const float keep = std::pow(std::clamp((1.0f - fy) / 0.45f, 0.0f, 1.0f), 1.2f);
				if (keep < 1.0f) c.Fill(x, y + yy, w, std::min(2, h - yy), kTileArtBg, 1.0f - keep);
				if (fy < 0.42f)
					for (int xx = 0; xx < w; xx += st) {
						const float fx = float(xx) / float(w);
						const float d = 1.0f - std::hypot(fx / 0.75f, fy / 0.42f);
						if (d <= 0) break;
						c.Fill(x + xx, y + yy, std::min(st, w - xx), std::min(2, h - yy), kTileArtBg, 0.85f * std::pow(d, 0.8f) * keep);
					}
			}
			const Rgb holo{ 79, 214, 208 };
			const int step = std::max(8, int(24 * s * 0.75f));
			for (int gx = step; gx < w; gx += step) c.Fill(x + gx, y, 1, h, holo, 0.06f);
			for (int gy = step; gy < h; gy += step) c.Fill(x, y + gy, w, 1, holo, 0.06f);
			const int L = int(18 * s * 0.75f), t = std::max(1, int(2 * s * 0.75f)), m = int(8 * s * 0.75f);
			const int x0 = x + m, y0 = y + m, x1 = x + w - m, y1 = y + h - m;
			c.Fill(x0, y0, L, t, holo, 0.8f), c.Fill(x0, y0, t, L, holo, 0.8f);
			c.Fill(x1 - L, y0, L, t, holo, 0.8f), c.Fill(x1 - t, y0, t, L, holo, 0.8f);
			c.Fill(x0, y1 - t, L, t, holo, 0.8f), c.Fill(x0, y1 - L, t, L, holo, 0.8f);
			c.Fill(x1 - L, y1 - t, L, t, holo, 0.8f), c.Fill(x1 - t, y1 - L, t, L, holo, 0.8f);
		}

		void StackTile(Canvas& c, float s, const HomeScene& v, int i, int x, int y, int tw, int th, int ph, bool sel)
		{
			const Tile& t = v.tiles[std::size_t(i)];
			const Rgb   ink = t.enabled ? kInk : Rgb{ 90, 98, 110 };
			const float a = t.enabled ? 1.0f : 0.35f;
			const int   bar = std::max(2, int(3 * s)), pad = int(16 * s);
			c.Fill(x, y, tw, th, sel ? Rgb{ 26, 37, 50 } : kPanelBg, 0.92f);
			// the picture: the whole tile (map, board), the head of the fleet tile at the map's height
			const int pich = i == 1 ? ph : th - bar;
			c.Fill(x, y + bar, tw, pich, kTileArtBg);
			const bool art = i == 1 && !FleetArt().Empty();
			if (art) {
				c.Cover(FleetArt(), x, y + bar, tw, pich);
				ArtOverlay(c, s, x, y + bar, tw, pich);
			}
			c.Fill(x, y, tw, bar, t.enabled ? kBlueLine : Rgb{ 40, 60, 80 });
			const int tyy = y + bar + int(10 * s);
			const int tl = c.Text(x + pad, tyy, c.Fit(t.title, 22.0f * s, tw / 2), 22.0f * s, ink);
			if (i == 0) {
				// as large as the tile lets it: room above the plane for the stalks, beside it for the title and the counts
				const float side = 80 * s;
				float       ry = (float(pich) - 26 * s) / 2.45f;
				const float rx = std::min(ry / 0.4f, float(tw) / 2 - side);
				ry = std::min(ry, rx * 0.5f);
				const float cy = float(y + bar + pich) - 14 * s - ry;
				MiniMap(c, s, v, float(x) + float(tw) / 2, cy, rx, ry, a);
				if (t.enabled) Badges(c, s, t, x + tw - pad, tyy + int(5 * s));
				else c.Text(x + tw - pad - c.TextWidth(t.locked, 13.5f * s), tyy + int(6 * s), t.locked, 13.5f * s, kDim);
			} else if (i == 2) {
				if (!t.count.empty()) c.Text(x + pad + tl + int(8 * s), tyy + int(8 * s), t.count, 13.0f * s, kDim);
				// the facts at the top right, more at the bottom left
				int ly = tyy + int(2 * s);
				for (std::size_t k = 0; k < t.lines.size() && k < 2; ++k) {
					const Line& l = t.lines[k];
					const int   lw = c.TextWidth(l.text, 13.5f * s);
					c.Text(x + tw - pad - lw, ly, l.text, 13.5f * s, l.color);
					ly += int(19 * s);
				}
				const int more = int(t.lines.size()) - 2;
				const int by = y + th - int(12 * s) - std::max(0, more) * int(19 * s);
				MiniBoard(c, s, v, x + pad, y + bar + int(52 * s), tw - 2 * pad, by - (y + bar + int(52 * s)) - int(6 * s));
				for (int k = 0; k < more; ++k) c.Text(x + pad, by + k * int(19 * s), t.lines[std::size_t(k + 2)].text, 13.5f * s, t.lines[std::size_t(k + 2)].color);
			} else {
				if (!t.count.empty()) c.Text(x + pad + tl + int(8 * s), tyy + int(8 * s), t.count, 13.0f * s, kDim);
				auto ship = [&](float cx, float cy, float k, Rgb edge) {
					std::vector<std::pair<float, float>> p = { { cx - 50 * k, cy }, { cx - 28 * k, cy - 10 * k }, { cx + 10 * k, cy - 11 * k },
						{ cx + 38 * k, cy - 3 * k }, { cx + 46 * k, cy }, { cx + 38 * k, cy + 3 * k }, { cx + 10 * k, cy + 11 * k }, { cx - 28 * k, cy + 10 * k } };
					Poly(c, p, Rgb{ 44, 56, 70 });
					PolyLine(c, p, 1.4f, edge);
				};
				if (!art) {  // no picture: the drawn ships
					const float pcx = float(x) + float(tw) / 2, pcy = float(y + bar) + float(pich) * 0.58f;
					const float k = std::min(float(tw) / 180.0f, float(pich - 40 * s) / 110.0f);
					ship(pcx - 30 * k, pcy - 28 * k, k * 0.65f, Rgb{ 93, 122, 150 });
					ship(pcx + 4 * k, pcy + 2 * k, k, kGreen);
					ship(pcx + 34 * k, pcy + 30 * k, k * 0.6f, Rgb{ 93, 122, 150 });
				}
				const int ix = x + pad, iw = tw - 2 * pad;
				int       ty = y + bar + pich + int(14 * s);
				for (const auto& l : t.lines) {
					c.Text(ix, ty, c.Fit(l.text, 15.0f * s, iw), 15.0f * s, l.color);
					ty += int(23 * s);
				}
				for (const auto& sh : t.ships) {
					if (ty + int(44 * s) > y + th) break;
					const int nw = c.Text(ix, ty, c.Fit(sh.name, 14.5f * s, iw - int(20 * s)), 14.5f * s, sh.noPilot ? kYellow : kInk);
					if (sh.warn) WarnTriangle(c, float(ix + nw) + 10 * s, float(ty) + 8 * s, 6 * s, kYellow, Rgb{ 14, 19, 27 });
					ty += int(20 * s);
					Segments(c, ix, ty, iw, std::max(3, int(4 * s)), sh.hull, kGreenLine, 6);
					Segments(c, ix, ty + std::max(4, int(6 * s)), iw, std::max(3, int(4 * s)), sh.shield, kBlueLine, 6);
					ty += int(14 * s);
					if (!sh.directive.empty()) {
						Disc(c, float(ix) + 4 * s, float(ty) + 6 * s, 3.5f * s, sh.directiveColor);
						c.Text(ix + int(12 * s), ty, c.Fit(sh.directive, 11.5f * s, iw - int(12 * s)), 11.5f * s, sh.directiveColor);
						ty += int(18 * s);
					}
					ty += int(6 * s);
				}
			}
			if (sel) c.Frame(x - 3, y - 3, tw + 6, th + 6, std::max(2, int(3 * s)), kInk);
		}
	}

	// ---- start page ----
	Image DrawHome(const HomeScene& v, int W, int H)
	{
		Canvas c(W, H);
		Begin(c);
		const Geo g = G(W, H);
		const float s = g.s;
		Header(c, g, v.header, v.right, v.combat, v.combatLabel);
		const int n = std::max(1, int(v.tiles.size())), gap = int(14 * s);
		const int top = g.headerBottom + int(8 * s), bottom = g.promptTop - int(56 * s);
		const bool stack = g.wide && v.stacked && n == 3;
		const int  colW = (W - 2 * g.pad - gap * (n - 1)) / n;
		for (int i = 0; i < n; ++i) {
			const Tile& t = v.tiles[std::size_t(i)];
			bool        row = g.wide;
			int         tw = row ? colW : W - 2 * g.pad;
			int         th = row ? bottom - top : (bottom - top - gap * (n - 1)) / n;
			int         x = row ? g.pad + i * (tw + gap) : g.pad, y = row ? top : top + i * (th + gap);
			if (stack) {
				if (i == 1) x = g.pad + 2 * (colW + gap);  // the fleet: the third column, full height
				else {
					row = false;  // map (0) above the crew board (2), each two columns wide
					tw = 2 * colW + gap, th = (bottom - top - gap) / 2;
					x = g.pad, y = i == 0 ? top : top + th + gap;
				}
				StackTile(c, s, v, i, x, y, tw, th, (bottom - top - gap) / 2 - std::max(2, int(3 * s)), i == v.sel && !v.optionsSel);
				continue;
			}
			const bool  sel = i == v.sel && !v.optionsSel;
			c.Fill(x, y, tw, th, sel ? Rgb{ 26, 37, 50 } : kPanelBg, 0.92f);
			c.Fill(x, y, tw, std::max(2, int(3 * s)), t.enabled ? kBlueLine : Rgb{ 40, 60, 80 });
			// the preview fills the head of the tile
			const int ph = row ? int(float(th) * (stack ? 0.3f : 0.36f)) : stack ? th - std::max(2, int(3 * s)) : int(float(th) * 0.5f);
			const int pw = row ? tw : int(float(tw) * (stack ? 0.46f : 0.4f));
			const int px = x, py = y + std::max(2, int(3 * s));
			c.Fill(px, py, pw, ph, Rgb{ 12, 17, 23 });
			const float pcx = float(px) + float(pw) / 2, pcy = float(py) + float(ph) / 2;
			const float a = t.enabled ? 1.0f : 0.35f;
			auto        A = [&](Rgb col) { return Mix(kPanelBg, col, a); };
			if (t.preview == 0) {
				const float rx = float(pw) * 0.42f, ry = std::min(float(ph) * 0.3f, rx * 0.42f), cy = pcy + ry * 0.5f;
				FillEllipse(c, pcx, cy, rx, ry, kBlueLine, 0.07f * a);
				Ellipse(c, pcx, cy, rx, ry, 1.2f, A(kBlueLine));
				Ellipse(c, pcx, cy, rx * 0.5f, ry * 0.5f, 1.0f, A(kGreenLine), 0.8f, true);
				Arrow(c, pcx, cy - 4 * s, 8 * s, A(kGreen));
				Stroke(c, pcx + rx * 0.55f, cy - ry * 0.4f, pcx + rx * 0.55f, cy - ry * 1.3f, 1.3f, A(kGreen));
				Triangle(c, pcx + rx * 0.55f, cy - ry * 1.35f, 5 * s, A(kGreen), true);
				Stroke(c, pcx + rx * 0.75f, cy - ry * 0.6f, pcx + rx * 0.75f, cy - ry * 1.7f, 1.3f, A(kRed));
				Triangle(c, pcx + rx * 0.75f, cy - ry * 1.75f, 5 * s, A(kRed), true);
				Stroke(c, pcx - rx * 0.55f, cy - ry * 0.5f, pcx - rx * 0.55f, cy - ry * 1.9f, 1.3f, A(kRed));
				Triangle(c, pcx - rx * 0.55f, cy - ry * 1.95f, 5 * s, A(kRed), true);
				Square(c, pcx - rx * 0.75f, cy + ry * 0.5f, 4 * s, A(kBlueLine), false);
			} else if (t.preview == 1) {
				auto ship = [&](float cx, float cy, float k, Rgb edge) {
					std::vector<std::pair<float, float>> p = { { cx - 50 * k, cy }, { cx - 28 * k, cy - 10 * k }, { cx + 10 * k, cy - 11 * k },
						{ cx + 38 * k, cy - 3 * k }, { cx + 46 * k, cy }, { cx + 38 * k, cy + 3 * k }, { cx + 10 * k, cy + 11 * k }, { cx - 28 * k, cy + 10 * k } };
					Poly(c, p, Rgb{ 44, 56, 70 });
					PolyLine(c, p, 1.4f, edge);
				};
				const float k = std::min(float(pw) / 180.0f, float(ph) / 110.0f);
				ship(pcx - 30 * k, pcy - 28 * k, k * 0.65f, Rgb{ 93, 122, 150 });
				ship(pcx + 4 * k, pcy + 2 * k, k, kGreen);
				ship(pcx + 34 * k, pcy + 30 * k, k * 0.6f, Rgb{ 93, 122, 150 });
			} else {
				const int cols = 4, cw = (pw - int(30 * s)) / cols;
				const int oy = std::max(0, (ph - int(100 * s)) / 2);  // a tall preview: the board in its middle
				for (int col = 0; col < cols; ++col) {
					const int cx = px + int(12 * s) + col * (cw + int(2 * s));
					c.Fill(cx, py + oy + int(12 * s), cw - int(4 * s), std::max(2, int(3 * s)), col == 0 ? kYellow : kBlueLine);
					const int rowsN = col == 0 ? 2 : 4 - col % 2;
					for (int r = 0; r < rowsN; ++r) {
						const int ry = py + oy + int(22 * s) + r * int(18 * s);
						if (ry + int(14 * s) > py + ph) break;
						const bool pilot = r == 0 && col > 0;
						c.Fill(cx, ry, cw - int(4 * s), int(14 * s), pilot ? kPilotBg : kCard);
						if (pilot) c.Frame(cx, ry, cw - int(4 * s), int(14 * s), 1, kGreenLine);
					}
				}
			}
			// title and lines
			const int ix = row ? x + int(14 * s) : x + pw + int(14 * s), iw = row ? tw - int(28 * s) : tw - pw - int(28 * s);
			int       ty = row ? py + ph + int(10 * s) : y + int(12 * s);
			const Rgb ink = t.enabled ? kInk : Rgb{ 90, 98, 110 };
			const int tl = c.Text(ix, ty, c.Fit(t.title, 22.0f * s, iw), 22.0f * s, ink);
			if (!t.count.empty()) c.Text(ix + tl + int(8 * s), ty + int(8 * s), t.count, 13.0f * s, kDim);
			ty += int(32 * s);
			for (const auto& l : t.lines) {
				const int rw = l.right.empty() ? 0 : c.TextWidth(l.right, 13.0f * s);
				c.Text(ix, ty, c.Fit(l.text, 15.0f * s, iw - rw - int(6 * s)), 15.0f * s, t.enabled ? l.color : Rgb{ 90, 98, 110 });
				if (rw) c.Text(ix + iw - rw, ty + int(2 * s), l.right, 13.0f * s, kDim);
				ty += int(23 * s);
			}
			for (const auto& sh : t.ships) {
				if (ty + int(44 * s) > y + th) break;
				const int nw = c.Text(ix, ty, c.Fit(sh.name, 14.5f * s, iw - int(20 * s)), 14.5f * s, sh.noPilot ? kYellow : kInk);
				if (sh.warn) WarnTriangle(c, float(ix + nw) + 10 * s, float(ty) + 8 * s, 6 * s, kYellow, Rgb{ 14, 19, 27 });
				ty += int(20 * s);
				Segments(c, ix, ty, iw, std::max(3, int(4 * s)), sh.hull, kGreenLine, 6);
				Segments(c, ix, ty + std::max(4, int(6 * s)), iw, std::max(3, int(4 * s)), sh.shield, kBlueLine, 6);
				ty += int(14 * s);
				if (!sh.directive.empty()) {
					Disc(c, float(ix) + 4 * s, float(ty) + 6 * s, 3.5f * s, sh.directiveColor);
					c.Text(ix + int(12 * s), ty, c.Fit(sh.directive, 11.5f * s, iw - int(12 * s)), 11.5f * s, sh.directiveColor);
					ty += int(18 * s);
				}
				ty += int(6 * s);
			}
			if (!t.enabled && !t.locked.empty()) c.TextCentered(x + tw / 2, y + th - int(30 * s), c.Fit(t.locked, 13.5f * s, tw - 10), 13.5f * s, kDim);
			if (sel) c.Frame(x - 3, y - 3, tw + 6, th + 6, std::max(2, int(3 * s)), kInk);
		}
		// options under the tiles
		if (!v.optionsLabel.empty()) {
			const float f = 15.0f * s;
			const int   bw = c.TextWidth(v.optionsLabel, f) + int(28 * s), bh = int(34 * s), bx = g.pad, by = bottom + int(12 * s);
			c.Fill(bx, by, bw, bh, v.optionsSel ? Rgb{ 34, 47, 62 } : kButton);
			c.Frame(bx, by, bw, bh, v.optionsSel ? std::max(2, int(2.5f * s)) : 1, v.optionsSel ? kInk : kButtonLine);
			c.Text(bx + int(14 * s), by + int(8 * s), v.optionsLabel, f, kInk);
		}
		DrawPrompts(c, g, v.prompts);
		return c.Take();
	}

	// ---- the tactical map ----
	Image DrawRadar(const RadarScene& v, int W, int H)
	{
		Canvas c(W, H);
		Begin(c);
		const Geo   g = G(W, H);
		const float s = g.s;
		Header(c, g, v.header, v.right, v.combat, v.combatLabel);
		// legend: the shapes
		int ly = g.headerBottom - int(4 * s);
		{
			int         lx = g.pad;
			const float f = 12.5f * s;
			for (const auto& [gl, text] : v.legend) {
				const float cy = float(ly) + 8 * s;
				if (gl == Glyph::kShip) Triangle(c, float(lx) + 6 * s, cy, 6 * s, kDim, true);
				else if (gl == Glyph::kInventory) Diamond(c, float(lx) + 6 * s, cy, 5.5f * s, kDim, false);
				else Square(c, float(lx) + 6 * s, cy, 5 * s, kDim, true);
				lx += int(16 * s);
				lx += c.Text(lx, ly + int(1 * s), text, f, kDim) + int(16 * s);
			}
			if (!v.allNamesNote.empty()) c.Text(lx + int(4 * s), ly + int(1 * s), c.Fit(v.allNamesNote, f, W - g.pad - lx), f, Rgb{ 107, 116, 130 });
		}
		const int top = ly + int(26 * s), bottom = g.promptTop - int(8 * s);
		// landscape: the map over the whole width, the status bar under it
		const int statusH = g.wide ? int(205 * s) : 0;
		const int statusY = bottom - statusH;
		const int mapBottom = g.wide ? statusY - int(10 * s) : bottom;
		const int mapW = W - 2 * g.pad;
		MapGeo    m;
		m.cx = float(g.pad) + float(mapW) / 2;
		m.rx = float(mapW) * 0.47f;
		m.ry = std::min(m.rx * 0.55f, float(mapBottom - top) * 0.37f);
		m.cy = float(top + mapBottom) / 2 + m.ry * 0.04f;
		m.range = v.range;
		m.zScale = m.ry * 1.0f / v.range;
		// the plane: a hologram (teal, lit from within, brighter at the rim), a bearing scale on the rim,
		// two faint lines for the view ahead
		{
			const Rgb holo{ 79, 214, 208 };
			FillEllipse(c, m.cx, m.cy, m.rx, m.ry, holo, 0.045f);
			FillEllipse(c, m.cx, m.cy, m.rx * 0.62f, m.ry * 0.62f, holo, 0.03f);
			FillEllipse(c, m.cx, m.cy, m.rx * 0.3f, m.ry * 0.3f, holo, 0.035f);
			for (int i = 1; i <= 6; ++i) {  // inner glow at the rim
				const float f = 1.0f - 0.012f * float(i);
				Ellipse(c, m.cx, m.cy, m.rx * f, m.ry * f, 1.6f * s, holo, 0.11f - 0.016f * float(i));
			}
			for (int i = 1; i <= 3; ++i)  // outer glow
				Ellipse(c, m.cx, m.cy, m.rx + float(i) * 1.6f * s, m.ry + float(i) * 1.6f * s, 1.6f * s, holo, 0.12f / float(i));
			Ellipse(c, m.cx, m.cy, m.rx, m.ry, 1.6f * s, holo, 0.95f);
			Ellipse(c, m.cx, m.cy, m.rx * 0.97f, m.ry * 0.97f, 0.8f * s, holo, 0.45f);
			// the bearing scale: a mark every 5 degrees, a long one and the bearing every 45 (000 ahead, clockwise)
			for (int d = 0; d < 360; d += 5) {
				const float a = float(d) * 0.0174533f, sx = std::sin(a), sy = -std::cos(a);
				const bool  major = d % 45 == 0;
				const float r0 = 1.015f, r1 = r0 + (major ? 0.05f : 0.025f);
				Stroke(c, m.cx + sx * m.rx * r0, m.cy + sy * m.ry * r0, m.cx + sx * m.rx * r1, m.cy + sy * m.ry * (r0 + (r1 - r0) * 0.9f), major ? 1.4f * s : 1.0f * s, holo,
					major ? 0.9f : 0.5f);
				if (major) {
					char lab[8];
					std::snprintf(lab, sizeof(lab), "%03d", d);
					const float lr = r1 + 0.05f, fs = 10.0f * s;
					const int   tw = c.TextWidth(lab, fs);
					c.Text(int(m.cx + sx * m.rx * lr) - tw / 2, int(m.cy + sy * (m.ry * lr + 4 * s) - fs * 0.55f), lab, fs, holo, 0.85f);
				}
			}
			// the view ahead: two faint lines from our ship, 45 degrees to either side
			for (const float side : { -1.0f, 1.0f }) {
				const float a = side * 0.785398f, ex = m.cx + std::sin(a) * m.rx * 0.97f, ey = m.cy - std::cos(a) * m.ry * 0.97f;
				const int   n = 12;
				for (int i = 0; i < n; ++i) {  // fading out toward the rim
					const float t0 = float(i) / n, t1 = float(i + 1) / n;
					Stroke(c, m.cx + (ex - m.cx) * t0, m.cy + (ey - m.cy) * t0, m.cx + (ex - m.cx) * t1, m.cy + (ey - m.cy) * t1, 1.0f * s, holo, 0.32f * (1 - t0 * 0.7f));
				}
			}
			Ellipse(c, m.cx, m.cy, m.rx / 3, m.ry / 3, 1.0f * s, holo, 0.4f, true);
			Ellipse(c, m.cx, m.cy, m.rx * 2 / 3, m.ry * 2 / 3, 0.8f * s, holo, 0.25f, true);
			Stroke(c, m.cx - m.rx, m.cy, m.cx + m.rx, m.cy, 1.0f, holo, 0.22f);
			Stroke(c, m.cx, m.cy - m.ry, m.cx, m.cy + m.ry, 1.0f, holo, 0.22f);
		}
		const float rr = std::clamp(v.ring / v.range, 0.05f, 1.0f);
		Ellipse(c, m.cx, m.cy, m.rx * rr, m.ry * rr, 1.1f, kGreenLine, 0.6f, true);
		{
			char buf[32];
			std::snprintf(buf, sizeof(buf), "%d m", int(v.ring));
			c.Text(int(m.cx + m.rx * rr + 4 * s), int(m.cy - 14 * s), buf, 11.0f * s, kGreen, 0.85f);
			const std::string km = v.range >= 1000 ? std::to_string(int(v.range / 100) / 10) + "," + std::to_string(int(v.range / 100) % 10) + " km" : std::to_string(int(v.range)) + " m";
			c.Text(int(m.cx + m.rx - 34 * s), int(m.cy - 14 * s), km, 11.0f * s, Rgb{ 79, 214, 208 }, 0.85f);
		}
		auto color = [](const MapContact& k) {
			if (k.kind == Kind::kPlanet) return kPlanet;
			if (k.kind == Kind::kCargo) return kInk;
			switch (k.side) {
			case Side::kPlayer:
			case Side::kFleet: return Radar::kFriend;
			case Side::kEnemy: return Radar::kFoe;
			default: return Radar::kNeutral;
			}
		};
		struct P
		{
			const MapContact* k;
			float             fx, fy, ty;
		};
		std::vector<P> pts;
		for (const auto& k : v.contacts) {
			P p{ &k, 0, 0, 0 };
			if (k.kind == Kind::kPlanet) {
				// on the rim, in their direction (they are far beyond the range)
				const float d = std::max(1.0f, std::sqrt(k.x * k.x + k.y * k.y));
				p.fx = m.cx + k.x / d * (m.rx + 14 * s);
				p.fy = m.cy - k.y / d * (m.ry + 8 * s);
				p.ty = p.fy - std::clamp(k.z / std::max(1.0f, std::sqrt(k.x * k.x + k.y * k.y + k.z * k.z)) * m.ry, -m.ry, m.ry) * 0.3f;
			} else {
				m.Project(k.x, k.y, k.z, p.fx, p.fy, p.ty);
				// signal noise: far contacts and those on the rim jitter and drop out for a moment; near ones are clean
				if (k.side != Side::kPlayer) {
					const float r = std::sqrt(k.x * k.x + k.y * k.y) / std::max(1.0f, m.range);
					float       n = std::clamp((r - 0.55f) / 0.43f, 0.0f, 1.0f);
					if (k.id == v.sel) n *= 0.4f;  // the selected one stays readable
					if (n > 0.0f) {
						auto rnd = [&](uint32_t a_salt) {
							uint32_t h = k.id * 2654435761u ^ uint32_t(v.blink / 2) * 40503u ^ a_salt * 97u;
							h ^= h >> 15, h *= 2246822519u, h ^= h >> 13, h *= 3266489917u, h ^= h >> 16;
							return float(h & 0xFFFF) / 65535.0f;
						};
						if (k.id != v.sel && rnd(1) < 0.12f * n) continue;  // gone for a moment
						const float jx = (rnd(2) - 0.5f) * 5.0f * s * n, jy = (rnd(3) - 0.5f) * 3.0f * s * n;
						const float tear = rnd(4) < 0.07f * n ? (rnd(5) < 0.5f ? -7.0f : 7.0f) * s : 0.0f;  // a jump sideways
						p.fx += jx + tear, p.fy += jy, p.ty += jy;
					}
				}
			}
			pts.push_back(p);
		}
		std::sort(pts.begin(), pts.end(), [](const P& a, const P& b) { return a.fy < b.fy; });  // far ones first
		auto find = [&](uint32_t id) -> const P* {
			for (const auto& p : pts)
				if (p.k->id == id) return &p;
			return nullptr;
		};
		// stalks and feet
		for (const auto& p : pts) {
			if (p.k->kind == Kind::kPlanet || p.k->side == Side::kPlayer) continue;
			const Rgb col = color(*p.k);
			FillEllipse(c, p.fx, p.fy, 3 * s, 1.6f * s, col, 0.6f);
			if (std::fabs(p.ty - p.fy) > 3) Stroke(c, p.fx, p.fy, p.fx, p.ty, 1.3f * s, col, 0.8f, p.ty > p.fy ? 2.5f * s : 0);
		}
		// who attacks whom: dashed arrows (red from hostiles, green from the fleet)
		for (const auto& p : pts) {
			if (!p.k->target) continue;
			const P* t = find(p.k->target);
			if (!t) continue;
			const bool  ours = p.k->side == Side::kFleet || p.k->side == Side::kPlayer;
			if (p.k->side == Side::kPlayer) continue;
			const Rgb   col = ours ? Radar::kFriend : Radar::kFoe;
			const float dx = t->fx - p.fx, dy = t->ty - p.ty, d = std::max(1.0f, std::hypot(dx, dy));
			const float ux = dx / d, uy = dy / d;
			const float x0 = p.fx + ux * 8 * s, y0 = p.ty + uy * 8 * s, x1 = t->fx - ux * 11 * s, y1 = t->ty - uy * 11 * s;
			Stroke(c, x0, y0, x1, y1, 1.4f * s, col, 0.9f, ours ? 2.5f * s : 4 * s);
			Poly(c, { { x1 + ux * 6 * s, y1 + uy * 6 * s }, { x1 - uy * 3.5f * s, y1 + ux * 3.5f * s }, { x1 + uy * 3.5f * s, y1 - ux * 3.5f * s } }, col);
		}
		// symbols
		for (const auto& p : pts) {
			const MapContact& k = *p.k;
			const Rgb         col = color(k);
			const bool        above = k.z >= -20;
			if (Radar::kHalo > 0 && k.kind != Kind::kPlanet && k.side != Side::kPlayer) FillEllipse(c, p.fx, p.ty, 9 * s, 9 * s, Rgb{ 5, 8, 12 }, Radar::kHalo);
			switch (k.kind) {
			case Kind::kPlanet: Planet(c, p.fx, p.ty, 9 * s); break;
			case Kind::kStation: Square(c, p.fx, p.ty, 6 * s, col, above); break;
			case Kind::kCargo: Diamond(c, p.fx, p.ty, 5.5f * s, col, false); break;
			default:
				if (k.side == Side::kPlayer) Arrow(c, p.fx, p.ty, 10 * s, col);
				else Triangle(c, p.fx, p.ty, 7 * s, col, above);
			}
			if (k.warn && (v.blink / 5) % 2 == 0) WarnTriangle(c, p.fx + 15 * s, p.ty + 3 * s, 7 * s, kYellow, Rgb{ 14, 19, 27 });
		}
		// names: the selected one, or all
		for (const auto& p : pts) {
			const MapContact& k = *p.k;
			const bool        sel = k.id == v.sel;
			if (!sel && !v.allLabels) continue;
			if (k.name.empty()) continue;
			const Rgb   col = k.side == Side::kPlayer ? kInk : color(k);
			const float f = 11.5f * s;
			const int   tw = c.TextWidth(k.name, f);
			int         tx = int(p.fx) - tw / 2, ty = int(p.ty) - int(24 * s);
			if (k.kind == Kind::kPlanet || k.side == Side::kPlayer) ty = int(p.ty) + int(12 * s);
			tx = std::clamp(tx, 2, W - tw - 2);
			c.Text(tx, ty, k.name, f, col);
		}
		// the selection brackets
		if (const P* p = find(v.sel)) {
			const Rgb   col = p->k->side == Side::kEnemy ? Radar::kFoe : p->k->kind == Kind::kCargo ? kPlanet : kInk;
			const float r = 13 * s, l = 5 * s, w = 2 * s;
			const float x0 = p->fx - r, x1 = p->fx + r, y0 = p->ty - r, y1 = p->ty + r * 0.85f;
			for (auto [cx, cy, dx, dy] : { std::tuple{ x0, y0, 1.f, 1.f }, std::tuple{ x1, y0, -1.f, 1.f }, std::tuple{ x0, y1, 1.f, -1.f }, std::tuple{ x1, y1, -1.f, -1.f } }) {
				Stroke(c, cx, cy, cx + dx * l, cy, w, col);
				Stroke(c, cx, cy, cx, cy + dy * l, w, col);
			}
		}
		if (v.contacts.size() <= 1 && !v.empty.empty())
			c.TextCentered(int(m.cx), int(m.cy + m.ry + 14 * s), c.Fit(v.empty, 14.0f * s, mapW), 14.0f * s, kDim);
		// the panel
		if (statusH) DrawStatusBar(c, g, v.panel, g.pad, statusY, mapW, statusH);
		if (v.menu.open) {
			Shade(c, 0, g.headerBottom - int(6 * s), W, g.promptTop - g.headerBottom + int(6 * s));
			const int mw = std::min(W - 2 * g.pad, int(360 * s));
			DrawMenu(c, g, v.menu, (W - mw) / 2, top + int(30 * s), mw);
		}
		DrawPrompts(c, g, v.prompts, v.promptsLeft);
		return c.Take();
	}

	// ---- the fleet (ships) ----
	Image DrawFleet(const FleetScene& v, int W, int H)
	{
		Canvas c(W, H);
		Begin(c);
		const Geo   g = G(W, H);
		const float s = g.s;
		Header(c, g, v.header, v.right);
		const int top = g.headerBottom + int(6 * s), bottom = g.promptTop - int(8 * s);
		const int listW = g.wide ? int(float(W - 2 * g.pad) * 0.45f) : W - 2 * g.pad;
		const int rowH = int(56 * s), gap = int(6 * s);
		if (v.rows.empty() && !v.empty.empty()) {
			int y = top + int(14 * s);
			for (const auto& l : c.Wrap(v.empty, 15.0f * s, listW, 8)) {
				c.Text(g.pad, y, l, 15.0f * s, kDim);
				y += int(21 * s);
			}
		}
		const int visible = std::max(1, (bottom - top) / (rowH + gap));
		const int off = std::max(0, v.sel - visible + 1);
		for (int i = off; i < int(v.rows.size()) && i - off < visible; ++i) {
			const ShipRow& r = v.rows[std::size_t(i)];
			const int      y = top + (i - off) * (rowH + gap);
			const bool     sel = i == v.sel;
			if (r.piloted) {
				c.Fill(g.pad, y, listW, rowH, sel ? kSelBg : kPanelBg, 0.85f);
				c.Frame(g.pad, y, listW, rowH, std::max(1, int(2 * s)), kBlue);
			} else if (r.dashed) {
				for (int x = g.pad; x < g.pad + listW; x += 8) c.Fill(x, y, 4, 1, kGrey), c.Fill(x, y + rowH - 1, 4, 1, kGrey);
				for (int yy = y; yy < y + rowH; yy += 8) c.Fill(g.pad, yy, 1, 4, kGrey), c.Fill(g.pad + listW - 1, yy, 1, 4, kGrey);
			} else c.Fill(g.pad, y, listW, rowH, sel ? kSelBg : kPanelBg, 0.85f);
			if (!r.dashed) c.Fill(g.pad, y, std::max(3, int(5 * s)), rowH, r.bar);
			int right = g.pad + listW - int(10 * s);
			if (r.spin >= 0) {
				Spinner(c, float(right) - 9 * s, float(y + rowH / 2), 7 * s, r.spin, kBlue);
				right -= int(26 * s);
			} else if (!r.chip.empty()) right -= Chip(c, right, y + int(15 * s), r.chip, r.chipColor, r.chipColor, 12.0f * s) + int(8 * s);
			const int tx = g.pad + int(18 * s);
			const int nw = c.Text(tx, y + int(7 * s), c.Fit(r.name, 18.0f * s, right - tx - int(60 * s)), 18.0f * s, r.dashed && !r.piloted ? kDim : kInk);
			if (r.home) {
				const float hf = 9.5f * s;
				const int   hw = c.TextWidth("HOME", hf) + int(8 * s);
				c.Frame(tx + nw + int(8 * s), y + int(11 * s), hw, int(15 * s), 1, Rgb{ 61, 111, 156 });
				c.Text(tx + nw + int(12 * s), y + int(12 * s), "HOME", hf, Rgb{ 143, 196, 240 });
			}
			c.Text(tx, y + int(32 * s), c.Fit(r.sub, 13.0f * s, right - tx), 13.0f * s, kDim);
			if (sel && v.action < 0 && !v.menu.open) c.Frame(g.pad - 2, y - 2, listW + 4, rowH + 4, std::max(2, int(2.5f * s)), kInk);
		}
		if (g.wide) {
			const int px = g.pad + listW + int(16 * s), pw = W - g.pad - px;
			Panel     p = v.panel;
			DrawPanel(c, g, p, px, top, pw, bottom - top);
			// actions in a row at the bottom of the panel
			if (p.show && !v.actions.empty()) {
				const float f = 13.0f * s;
				int         x = px + int(18 * s), y = bottom - int(44 * s);
				for (int i = 0; i < int(v.actions.size()); ++i) {
					const Button& b = v.actions[std::size_t(i)];
					const int     bw = c.TextWidth(b.label, f) + int(16 * s), bh = int(30 * s);
					if (x + bw > W - g.pad - int(8 * s)) {
						x = px + int(18 * s);
						y -= bh + int(6 * s);
					}
					c.Fill(x, y, bw, bh, i == v.action ? Rgb{ 34, 47, 62 } : kButton);
					c.Frame(x, y, bw, bh, i == v.action ? std::max(2, int(2.5f * s)) : 1, i == v.action ? kInk : b.danger ? kRedLine : kButtonLine);
					c.Text(x + int(8 * s), y + int(7 * s), b.label, f, !b.enabled ? kGrey : b.danger ? kWarnInk : kInk);
					x += bw + int(6 * s);
				}
			}
		}
		if (v.menu.open) {
			Shade(c, 0, g.headerBottom, W, g.promptTop - g.headerBottom);
			DrawMenu(c, g, v.menu, g.pad + listW / 2, top + int(50 * s), std::min(W - 2 * g.pad, int(360 * s)));
		}
		if (v.picker.open) {
			Shade(c, 0, g.headerBottom, W, g.promptTop - g.headerBottom);
			const int bx = g.pad, bw = W - 2 * g.pad, by = top, bh = bottom - top;
			c.Fill(bx, by, bw, bh, Rgb{ 24, 32, 43 });
			c.Frame(bx, by, bw, bh, std::max(2, int(2 * s)), kInk);
			const int pad = int(14 * s);
			const int cw = c.TextWidth(v.picker.counter, 13.0f * s);
			c.Text(bx + pad, by + int(11 * s), c.Fit(v.picker.title, 12.0f * s, bw - 3 * pad - cw), 12.0f * s, kDim);
			c.Text(bx + bw - pad - cw, by + int(10 * s), v.picker.counter, 13.0f * s, kInk);
			const int ix = bx + pad, iy = by + int(36 * s), iw = bw - 2 * pad, ih = bh - int(36 * s) - pad;
			if (v.picker.large) {
				// one picture as large as the box allows, arrows at the sides
				const int arrowW = int(22 * s);
				if (!v.picker.photo.Empty()) {
					const float k = std::min(float(iw - 2 * arrowW) / float(v.picker.photo.w), float(ih) / float(v.picker.photo.h));
					const int   pw = std::max(1, int(float(v.picker.photo.w) * k)), ph = std::max(1, int(float(v.picker.photo.h) * k));
					c.Cover(v.picker.photo, ix + (iw - pw) / 2, iy + (ih - ph) / 2, pw, ph);
				} else {
					c.Frame(ix + arrowW, iy, iw - 2 * arrowW, ih, 1, kButtonLine);
					c.TextCentered(ix + iw / 2, iy + ih / 2 - int(9 * s), c.Fit(v.picker.empty, 15.0f * s, iw - 2 * arrowW - 10), 15.0f * s, kDim);
				}
				c.Text(ix, iy + ih / 2 - int(12 * s), "<", 22.0f * s, kInk);
				c.Text(ix + iw - c.TextWidth(">", 22.0f * s), iy + ih / 2 - int(12 * s), ">", 22.0f * s, kInk);
			} else {
				// the album: thumbnails in a grid
				const int cols = std::max(1, v.picker.cols), rows = std::max(1, v.picker.rows), gap = int(8 * s);
				int       tw = (iw - gap * (cols - 1)) / cols, th = tw * 9 / 16;
				if (th * rows + gap * (rows - 1) > ih) th = (ih - gap * (rows - 1)) / rows, tw = th * 16 / 9;
				const int gx = ix + (iw - (tw * cols + gap * (cols - 1))) / 2;
				if (!v.picker.empty.empty()) c.TextCentered(ix + iw / 2, iy + ih / 2 - int(9 * s), c.Fit(v.picker.empty, 15.0f * s, iw), 15.0f * s, kDim);
				for (int k = 0; k < int(v.picker.thumbs.size()) && k < cols * rows; ++k) {
					const auto& t = v.picker.thumbs[std::size_t(k)];
					const int   x = gx + (k % cols) * (tw + gap), y = iy + (k / cols) * (th + gap);
					c.Fill(x, y, tw, th, Rgb{ 14, 19, 27 });
					if (!t.image.Empty()) c.Cover(t.image, x, y, tw, th);
					else {
						c.Frame(x, y, tw, th, 1, kButtonLine);
						if (t.stop) {
							Stop(c, float(x + tw / 2), float(y + th / 2) - 9 * s, std::min(13 * s, float(th) * 0.22f), kDim);
							c.TextCentered(x + tw / 2, y + th / 2 + int(9 * s), c.Fit(t.label, 12.0f * s, tw - 6), 12.0f * s, kDim);
						} else
							c.TextCentered(x + tw / 2, y + th / 2 - int(7 * s), c.Fit(t.label, 12.0f * s, tw - 6), 12.0f * s, kDim);
					}
					if (k == v.picker.sel) c.Frame(x - 3, y - 3, tw + 6, th + 6, std::max(2, int(2.5f * s)), kInk);
				}
			}
		}
		DrawPrompts(c, g, v.prompts);
		return c.Take();
	}

	// ---- the crew board ----
	Image DrawBoard(const BoardScene& v, int W, int H)
	{
		Canvas c(W, H);
		Begin(c);
		const Geo   g = G(W, H);
		const float s = g.s;
		Header(c, g, v.header, v.right);
		const int top = g.headerBottom + int(4 * s), bottom = g.promptTop - int(8 * s);
		const int gap = int(8 * s);
		const int colW = std::max(int(130 * s), int(float(W - 2 * g.pad - gap * 3) / 3.5f));
		// the crew column, then the ships from v.first; the last one shown may be cut (more to the right)
		// while sliding (v.scroll) the ship columns move by a fraction of a column, under a fixed crew column
		const float      sc = v.scroll >= 0.0f ? v.scroll : float(v.first);
		const int        i0 = int(std::floor(sc));
		const int        shipX = g.pad + colW + gap, shipX0 = shipX - int((sc - float(i0)) * float(colW + gap));
		std::vector<int> order;
		if (!v.columns.empty()) order.push_back(0);
		for (int i = std::max(1, i0 + 1); i < int(v.columns.size()); ++i) order.push_back(i);
		int  x = g.pad;
		int  selX = -1, selY = -1, selW = 0, selH = 0;
		bool selShip = false;
		for (const int ci : order) {
			if (ci > 0 && ci == order[std::min<std::size_t>(1, order.size() - 1)]) {
				x = shipX0;
				c.ClipX(shipX, W);
			}
			if (x >= W - g.pad) break;
			const Column& col = v.columns[std::size_t(ci)];
			const int     w = std::min(colW, W - g.pad - x);
			const bool    cut = w < colW;
			c.Clip(top, bottom);
			c.Fill(x, top, w, bottom - top, col.crew ? Rgb{ 26, 26, 18 } : kPanelBg, cut ? 0.5f : 0.88f);
			c.Fill(x, top, w, std::max(2, int(3 * s)), col.top, cut ? 0.6f : 1.0f);
			const float hf = 17.0f * s;
			const int   cw = col.count.empty() ? 0 : c.TextWidth(col.count, 12.0f * s);
			c.Text(x + int(8 * s), top + int(10 * s), c.Fit(col.title, hf, w - cw - int(20 * s)), hf, cut ? kDim : kInk);
			if (cw && !cut) c.Text(x + w - cw - int(8 * s), top + int(14 * s), col.count, 12.0f * s, kDim);
			if (col.spin >= 0 && !cut) Spinner(c, float(x + w - cw) - 18 * s, float(top) + 21 * s, 5.5f * s, col.spin, kBlue);
			int y = top + int(36 * s);
			if (!col.chips.empty()) {
				const int n = int(col.chips.size()), chw = (w - int(16 * s) - (n - 1) * 2) / std::max(1, n);
				for (int k = 0; k < n; ++k) {
					const int cx = x + int(8 * s) + k * (chw + 2);
					c.Fill(cx, y, chw, int(16 * s), col.chips[std::size_t(k)].second, cut ? 0.5f : 1.0f);
					c.TextCentered(cx + chw / 2, y + int(2 * s), col.chips[std::size_t(k)].first, 10.0f * s, Rgb{ 14, 19, 27 });
				}
			}
			y += int(24 * s);
			// the selected column scrolls so its card stays in view; the title and chips stay
			const int listTop = y;
			if (ci == v.col) {
				int yy = y, k = 0, selBottom = 0;
				for (const auto& [heading, cards] : col.groups) {
					if (!heading.empty()) yy += int(15 * s);
					for (const Card& cd : cards) {
						const int ch = cd.add || cd.full || cd.need ? int(30 * s) : int(40 * s);
						if (k == v.card) selBottom = yy + ch;
						yy += ch + int(5 * s);
						++k;
					}
				}
				const int limit = bottom - int(8 * s);
				if (selBottom > limit) y -= selBottom - limit;
			}
			c.Clip(listTop, bottom);
			int idx = 0;
			for (const auto& [heading, cards] : col.groups) {
				if (!heading.empty()) {
					c.Text(x + int(8 * s), y, heading, 9.5f * s, Rgb{ 111, 122, 136 });
					y += int(15 * s);
				}
				for (const Card& cd : cards) {
					const int cx = x + int(8 * s), cwid = w - int(16 * s), ch = cd.add || cd.full || cd.need ? int(30 * s) : int(40 * s);
					const bool sel = ci == v.col && idx == v.card;
					if (cd.add || cd.full || cd.need) {
						const Rgb dc = cd.need ? kYellowLine : cd.add ? Rgb{ 61, 111, 156 } : kGrey;
						if (cd.add) c.Fill(cx, y, cwid, ch, kBlueLine, 0.12f);
						for (int xx = cx; xx < cx + cwid; xx += 6) c.Fill(xx, y, 3, 1, dc), c.Fill(xx, y + ch - 1, 3, 1, dc);
						for (int yy = y; yy < y + ch; yy += 6) c.Fill(cx, yy, 1, 3, dc), c.Fill(cx + cwid - 1, yy, 1, 3, dc);
						c.TextCentered(cx + cwid / 2, y + int(7 * s), c.Fit(cd.name, 13.0f * s, cwid - 8), 13.0f * s,
							cd.need ? kYellow : cd.add ? Rgb{ 143, 196, 240 } : kDim);
					} else {
						c.Fill(cx, y, cwid, ch, cd.pilot ? kPilotBg : kCard);
						c.Fill(cx, y, std::max(2, int(3 * s)), ch, cd.pilot ? kGreenLine : kGrey);
						int tx = cx + int(10 * s);
						if (cd.pilot) {
							Triangle(c, float(tx) + 5 * s, float(y) + 11 * s, 5 * s, kGreen, true);
							tx += int(14 * s);
						}
						c.Text(tx, y + int(5 * s), c.Fit(cd.name, 14.0f * s, cx + cwid - tx - 4), 14.0f * s, kInk);
						c.Text(cx + int(10 * s), y + int(23 * s), c.Fit(cd.sub, 11.0f * s, cwid - int(14 * s)), 11.0f * s, kDim);
						if (cd.spin >= 0) {
							c.Fill(cx + cwid - int(26 * s), y + 2, int(24 * s), ch - 4, cd.pilot ? kPilotBg : kCard);
							Spinner(c, float(cx + cwid) - 14 * s, float(y + ch / 2), 6 * s, cd.spin, kBlue);
						}
					}
					if (sel) selX = cx, selY = std::max(y, listTop), selW = cwid, selH = std::min(ch, y + ch - selY), selShip = ci > 0;
					y += ch + int(5 * s);
					++idx;
				}
			}
			c.NoClip();
			x += w + gap;
		}
		c.NoClipX();
		if (selX >= 0 && !v.menu.open && !v.skills.open) {
			if (selShip) c.ClipX(shipX - 3, W);
			c.Frame(selX - 2, selY - 2, selW + 4, selH + 4, std::max(2, int(2.5f * s)), kInk);
			c.NoClipX();
		}
		if (v.menu.open || v.skills.open) {
			Shade(c, 0, g.headerBottom, W, g.promptTop - g.headerBottom);
			if (selX >= 0) c.Frame(selX - 2, selY - 2, selW + 4, selH + 4, 2, kLine);
		}
		if (v.menu.open) {
			const int mw = std::min(W - 2 * g.pad, int(330 * s));
			DrawMenu(c, g, v.menu, std::clamp(selX + int(40 * s), g.pad, W - g.pad - mw), selY + int(40 * s), mw);
		}
		if (v.skills.open) {
			const int   mw = std::min(W - 2 * g.pad, int(400 * s)), mx = (W - mw) / 2;
			const float f = 15.0f * s, nf = 12.5f * s;
			const auto  note = c.Wrap(v.skills.note, nf, mw - int(28 * s), 3);
			const int   rowH = int(30 * s);
			const int   mh = int(40 * s) + rowH * std::max(1, int(v.skills.rows.size())) + int(note.size()) * int(nf * 1.45f) + int(24 * s);
			const int   my = std::max(g.headerBottom, (g.promptTop - mh) / 2 + int(20 * s));
			c.Fill(mx, my, mw, mh, Rgb{ 24, 32, 43 });
			c.Frame(mx, my, mw, mh, std::max(2, int(2 * s)), kInk);
			c.Text(mx + int(14 * s), my + int(12 * s), c.Fit(v.skills.title, 12.0f * s, mw - int(28 * s)), 12.0f * s, kDim);
			int y = my + int(38 * s);
			for (const auto& [name, rank] : v.skills.rows) {
				c.Text(mx + int(14 * s), y + int(5 * s), c.Fit(name, f, mw - int(120 * s)), f, kInk);
				for (int k = 0; k < 4; ++k) {
					const float sx = float(mx + mw) - 20 * s - float(3 - k) * 18 * s, sy = float(y) + 13 * s, r = 7 * s;
					std::vector<std::pair<float, float>> star;
					for (int q = 0; q < 10; ++q) {
						const float a = -1.5708f + float(q) * 0.6283185f, rad = q % 2 ? r * 0.45f : r;
						star.push_back({ sx + rad * std::cos(a), sy + rad * std::sin(a) });
					}
					// a star is not convex: two passes of triangles from the centre
					for (int q = 0; q < 10; ++q)
						Poly(c, { { sx, sy }, star[std::size_t(q)], star[std::size_t((q + 1) % 10)] }, k < rank ? kYellow : Rgb{ 58, 67, 80 });
				}
				y += rowH;
			}
			if (v.skills.rows.empty()) y += rowH;
			c.Fill(mx + int(14 * s), y + int(4 * s), mw - int(28 * s), 1, kLine);
			y += int(12 * s);
			for (const auto& l : note) {
				c.Text(mx + int(14 * s), y, l, nf, kDim);
				y += int(nf * 1.45f);
			}
		}
		DrawPrompts(c, g, v.prompts, v.promptsLeft);
		return c.Take();
	}

	// ---- options ----
	Image DrawOptions(const OptionsScene& v, int W, int H)
	{
		Canvas c(W, H);
		Begin(c);
		const Geo   g = G(W, H);
		const float s = g.s;
		Header(c, g, v.header, v.right);
		int       y = g.headerBottom + int(10 * s);
		const int rowH = int(62 * s), w = W - 2 * g.pad;
		for (int i = 0; i < int(v.rows.size()); ++i, y += rowH + int(8 * s)) {
			const OptionRow& r = v.rows[std::size_t(i)];
			if (y + rowH > g.promptTop) break;
			const bool sel = i == v.sel;
			c.Fill(g.pad, y, w, rowH, sel ? kSelBg : kPanelBg, 0.88f);
			int tx = g.pad + int(16 * s);
			if (r.warn) {
				WarnTriangle(c, float(tx) + 11 * s, float(y) + float(rowH) / 2 + 1 * s, 10 * s, r.toggle == 1 ? kYellow : Rgb{ 74, 82, 94 }, Rgb{ 14, 19, 27 });
				tx += int(32 * s);
			}
			// the value at the right
			int vw = 0;
			const float vf = 14.0f * s;
			if (r.toggle >= 0) {
				const int tw = int(38 * s), th = int(18 * s), txx = g.pad + w - int(16 * s) - c.TextWidth(r.value, vf) - int(10 * s) - tw, ty = y + (rowH - th) / 2;
				const Rgb on = r.danger ? kRedLine : kGreenLine;
				c.Fill(txx, ty, tw, th, r.toggle ? on : Rgb{ 42, 49, 60 });
				Disc(c, float(txx) + (r.toggle ? float(tw) - float(th) / 2 : float(th) / 2), float(ty) + float(th) / 2, float(th) / 2 - 2 * s,
					r.toggle ? kInk : Rgb{ 143, 150, 162 });
				const Rgb vc = r.toggle ? (r.danger ? kRed : kGreen) : kDim;
				c.Text(g.pad + w - int(16 * s) - c.TextWidth(r.value, vf), ty + int(1 * s), r.value, vf, vc);
				vw = g.pad + w - txx;
			} else {
				const std::string t = "< " + r.value + " >";
				vw = c.TextWidth(t, vf) + int(16 * s);
				c.Text(g.pad + w - vw, y + rowH / 2 - int(9 * s), t, vf, kDim);
			}
			const int lw = g.pad + w - vw - tx - int(10 * s);
			c.Text(tx, y + int(10 * s), c.Fit(r.label, 17.0f * s, lw), 17.0f * s, kInk);
			c.Text(tx, y + int(35 * s), c.Fit(r.desc, 12.0f * s, lw), 12.0f * s, kDim);
			if (sel) c.Frame(g.pad - 2, y - 2, w + 4, rowH + 4, std::max(2, int(2.5f * s)), kInk);
		}
		if (!v.warning.empty()) {
			const float f = 13.5f * s;
			const auto  lines = c.Wrap(v.warning, f, w - int(64 * s), 2);
			const int   bh = std::max(int(46 * s), int(float(lines.size()) * f * 1.45f) + int(18 * s));
			const int   by = g.promptTop - bh - int(10 * s);
			c.Fill(g.pad, by, w, bh, Rgb{ 42, 21, 23 }, 0.92f);
			c.Frame(g.pad, by, w, bh, std::max(1, int(1.5f * s)), kRedLine);
			WarnOutline(c, float(g.pad) + 26 * s, float(by) + float(bh) / 2, 12 * s, kRed);
			int ly = by + (bh - int(float(lines.size()) * f * 1.45f)) / 2;
			for (const auto& l : lines) {
				c.Text(g.pad + int(52 * s), ly, l, f, kRed);
				ly += int(f * 1.45f);
			}
		}
		DrawPrompts(c, g, v.prompts, v.promptsLeft, v.leftColor);
		return c.Take();
	}

	Image DrawMessage(const MessageScene& v, int W, int H)
	{
		Canvas c(W, H);
		Begin(c);
		const Geo   g = G(W, H);
		const float s = g.s;
		Header(c, g, v.header, "");
		int y = g.headerBottom + int(20 * s);
		c.Text(g.pad, y, c.Fit(v.title, 24.0f * s, W - 2 * g.pad), 24.0f * s, kInk);
		y += int(40 * s);
		for (const auto& l : c.Wrap(v.text, 16.0f * s, W - 2 * g.pad, 12)) {
			c.Text(g.pad, y, l, 16.0f * s, kDim);
			y += int(23 * s);
		}
		DrawPrompts(c, g, v.prompts);
		return c.Take();
	}
}
