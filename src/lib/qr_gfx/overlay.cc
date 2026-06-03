/*
 * \brief  Implementation of the reusable QR overlay
 */

#include <qr_gfx/overlay.h>
#include <base/log.h>
#include <os/pixel_rgb888.h>
#include <os/surface.h>
#include <util/color.h>
#include <util/utf8.h>
#include <input/event.h>
#include <input/keycodes.h>
#include <nitpicker_gfx/text_painter.h>

/* vendored Nayuki qrcodegen (MIT), pinned -- see src/lib/qr_gfx/qrcodegen.h */
extern "C" {
#include "qrcodegen.h"
}

/* font blob embedded by the library (SRC_BIN = default.tff) */
extern char _binary_default_tff_start[];

using namespace Genode;

/* keep the public header's BUF in sync with the encoder's requirement */
static_assert((int)Qr_gfx::BUF ==
              qrcodegen_BUFFER_LEN_FOR_VERSION(Qr_gfx::VERSION_CEIL),
              "Qr_gfx::BUF must equal qrcodegen_BUFFER_LEN_FOR_VERSION(VERSION_CEIL)");


static qrcodegen_Ecc _qr_ecc(Qr_gfx::Ecc e)
{
	switch (e) {
	case Qr_gfx::ECC_LOW:    return qrcodegen_Ecc_LOW;
	case Qr_gfx::ECC_MEDIUM: return qrcodegen_Ecc_MEDIUM;
	case Qr_gfx::ECC_HIGH:   return qrcodegen_Ecc_HIGH;
	default:                 return qrcodegen_Ecc_QUARTILE;
	}
}


Qr_gfx::Overlay::Overlay(Env &env, char const *name, Config const &cfg,
                         Dismiss_handler &handler, bool emit_focus,
                         bool use_panorama)
:
	_env(env), _handler(handler), _cfg(cfg),
	_gui(env, name),
	_font(_binary_default_tff_start, _font_buf)
{
	_gui.input.sigh(_input_handler);

	if (emit_focus) {
		_focus_reporter.construct(env, name, "focus");
		_focus_reporter->generate([&] (Generator &g) {
			g.attribute("active", "no"); });
	}

	if (use_panorama)
		_panorama_rom.construct(env, "panorama");
}


/* A <panorama> node carries the screen geometry either as top-level
 * width/height or, when composed of capture regions, in <capture> sub-nodes --
 * take the bounding box of whichever is present. */
Qr_gfx::Overlay::Screen Qr_gfx::Overlay::_screen_of(Node const &n)
{
	int w = (int)n.attribute_value("width",  0U);
	int h = (int)n.attribute_value("height", 0U);
	if (w <= 0 || h <= 0) {
		int x1 = 0, y1 = 0;
		n.for_each_sub_node("capture", [&] (Node const &c) {
			x1 = max(x1, (int)c.attribute_value("xpos",  0U)
			           + (int)c.attribute_value("width", 0U));
			y1 = max(y1, (int)c.attribute_value("ypos",  0U)
			           + (int)c.attribute_value("height",0U)); });
		w = x1; h = y1;
	}
	return (w > 0 && h > 0) ? Screen { w, h, true } : Screen { };
}


/* Prefer the panorama report (valid even before a view exists); fall back to the
 * Gui session info().  Sculpt's runtime gui may report an empty panorama to its
 * clients, in which case neither yields a size (Screen.valid stays false). */
Qr_gfx::Overlay::Screen Qr_gfx::Overlay::_screen()
{
	if (_panorama_rom.constructed()) {
		_panorama_rom->update();
		Screen const s = _screen_of(_panorama_rom->node());
		if (s.valid) return s;
	}
	Screen s { };
	_gui.with_info_node([&] (Node const &info) { s = _screen_of(info); });
	return s;
}


void Qr_gfx::Overlay::_report_focus(bool active)
{
	if (!_focus_reporter.constructed()) return;
	if (active == _focus_active) return;
	_focus_active = active;
	_focus_reporter->generate([&] (Generator &g) {
		g.attribute("active", active ? "yes" : "no"); });
}


void Qr_gfx::Overlay::_handle_input()
{
	bool dismiss = false;
	_gui.input.for_each_event([&] (Input::Event const &ev) {
		ev.handle_absolute_motion([&] (int x, int y) {
			_ptr = Gui::Point { x, y }; });
		ev.handle_press([&] (Input::Keycode key, Codepoint) {
			if (!_view.constructed()) return;
			if (key == Input::KEY_ESC) dismiss = true;
			if (key == Input::BTN_LEFT && _close_rect.contains(_ptr))
				dismiss = true; });
	});
	if (dismiss) { hide(); _handler.dismiss(); }
}


int Qr_gfx::Overlay::_text_w(char const *s) const
{
	return (int)(_font.string_width(Utf8_ptr(s)).value >> 8);
}


int Qr_gfx::Overlay::show(unsigned char const *payload, size_t len,
                          Header const &header)
{
	if (len == 0 || len > sizeof(_tmp)) return 0;
	memcpy(_tmp, payload, len);            /* encodeBinary uses _tmp as scratch */
	if (!qrcodegen_encodeBinary(_tmp, len, _qr, _qr_ecc(_cfg.ecc),
	                            qrcodegen_VERSION_MIN, (int)_cfg.version_cap,
	                            qrcodegen_Mask_AUTO, true))
		return 0;
	int const modules = qrcodegen_getSize(_qr);
	_render(modules, header);
	return modules;
}


void Qr_gfx::Overlay::hide()
{
	if (_view.constructed()) _view.destruct();
	_report_focus(false);
}


void Qr_gfx::Overlay::_render(int modules, Header const &header)
{
	int const q      = (int)_cfg.quiet;
	int const font_h = (int)_font.height();
	int const pad    = 8;

	int text_w = 0;
	for (unsigned i = 0; i < header.n; i++)
		text_w = max(text_w, _text_w(header.l[i].string()));
	int const text_h = pad + (int)header.n * font_h + pad;

	/* Never too large: when a screen size is available, size the QR to ~70% of
	 * the smaller usable dimension (capped at scale_max px/module) and centre it;
	 * otherwise fall back to the configured module_px at the origin. */
	int const SCALE_MAX = max(1, (int)_cfg.scale_max);
	int s = max(1, (int)_cfg.module_px);
	int origin_x = 0, origin_y = 0;
	Screen const scr = _screen();
	if (scr.valid) {
		int const usable = min(scr.w, max(1, scr.h - text_h));
		int const fit_s  = (usable * 7 / 10) / (modules + 2*q);
		s = max(1, min(fit_s, SCALE_MAX));
		int const qw = max((modules + 2*q) * s, text_w + 2*pad);
		int const qh = text_h + (modules + 2*q) * s;
		origin_x = max(0, (scr.w - qw) / 2);
		origin_y = max(0, (scr.h - qh) / 2);
	}

	int const qr_px = (modules + 2*q) * s;
	int const w = max(qr_px, text_w + 2*pad);
	int const h = text_h + qr_px;

	if (qr_px != _last_px) {
		_view.destruct();
		_gui.buffer({ .area = Gui::Area(w, h), .alpha = false });
		if (_fb.constructed()) _fb.destruct();
		_fb.construct(_env.rm(), _gui.framebuffer.dataspace());
		_last_px = qr_px;
	}

	if (!_view.constructed())
		_view.construct(_gui,
		    Gui::Rect(Gui::Point(origin_x, origin_y), Gui::Area(w, h)));
	else
		_view->front();
	_view_origin = Gui::Point(origin_x, origin_y);
	_report_focus(true);   /* grab keyboard so Esc can dismiss the QR */

	Pixel_rgb888 *const pixels = _fb->local_addr<Pixel_rgb888>();
	Pixel_rgb888  const white(255, 255, 255);

	for (int i = 0; i < w * h; i++) pixels[i] = white;

	{
		Surface<Pixel_rgb888> surface(pixels, Gui::Area(w, h));
		for (unsigned i = 0; i < header.n; i++) {
			char const *line = header.l[i].string();
			Text_painter::paint(surface,
			    Text_painter::Position((w - _text_w(line)) / 2,
			                           pad + (int)i * font_h),
			    _font, Color::black(), line);
		}
	}

	Pixel_rgb888 const black(0, 0, 0);

	int const qr_x0 = (w - qr_px) / 2;
	int const qr_y0 = text_h;
	for (int y = 0; y < qr_px; y++)
		for (int x = 0; x < qr_px; x++) {
			int const mx = x/s - q, my = y/s - q;
			bool const dark = (mx>=0 && my>=0 && mx<modules && my<modules)
			               && qrcodegen_getModule(_qr, mx, my);
			if (dark)
				pixels[(qr_y0 + y) * w + (qr_x0 + x)] = black;
		}

	/* dismiss button: red [x] in the top-right corner */
	{
		int const cb    = max(font_h + 6, 18);
		int const cb_x0 = max(0, w - cb - 4);
		int const cb_y0 = 4;
		Pixel_rgb888 const red(210, 50, 50);
		for (int y = 0; y < cb; y++)
			for (int x = 0; x < cb; x++) {
				int const px = cb_x0 + x, py = cb_y0 + y;
				if (px >= 0 && py >= 0 && px < w && py < h)
					pixels[py * w + px] = red;
			}
		Surface<Pixel_rgb888> surface(pixels, Gui::Area(w, h));
		Text_painter::paint(surface,
		    Text_painter::Position(cb_x0 + (cb - _text_w("x")) / 2,
		                           cb_y0 + (cb - font_h) / 2),
		    _font, Color::rgb(255, 255, 255), "x");
		_close_rect = Gui::Rect(Gui::Point(_view_origin.x + cb_x0,
		                                   _view_origin.y + cb_y0),
		                        Gui::Area((unsigned)cb, (unsigned)cb));
	}

	_gui.framebuffer.refresh({ { 0, 0 }, Gui::Area { (unsigned)w, (unsigned)h } });
}
