/*
 * \brief  Reusable on-screen QR overlay (encode + render + dismiss + focus)
 * \detail Generic: given a byte payload, encodes a QR (Nayuki qrcodegen, binary
 *         mode) and paints it -- with an instruction header and a red [x] button
 *         -- into a single nitpicker view.  Handles the [x]/Esc dismiss and the
 *         modal-focus report.  Knows nothing about diagnostics, so it is reusable
 *         for any "show this QR on screen" need (pairing codes, config/Wi-Fi
 *         URLs, ...).  base-only (no libc).
 *
 *         The screen-size logic prefers a nitpicker "panorama" report, falling
 *         back to the Gui session info(); when neither yields a size the QR is
 *         drawn at a conservative fixed scale at the origin (see overlay.cc).
 */

#ifndef _INCLUDE__QR_GFX__OVERLAY_H_
#define _INCLUDE__QR_GFX__OVERLAY_H_

#include <base/env.h>
#include <base/signal.h>
#include <base/node.h>
#include <base/attached_dataspace.h>
#include <base/attached_rom_dataspace.h>
#include <util/string.h>
#include <util/reconstructible.h>
#include <util/interface.h>
#include <gui_session/connection.h>
#include <os/reporter.h>
#include <nitpicker_gfx/tff_font.h>

namespace Qr_gfx {

	using namespace Genode;

	enum Ecc { ECC_LOW, ECC_MEDIUM, ECC_QUARTILE, ECC_HIGH };

	/*
	 * Version ceiling that sizes the qrcodegen buffers, and the corresponding
	 * buffer length.  Kept as plain constants so this public header does not
	 * pull in qrcodegen.h; overlay.cc static_asserts that they stay in sync.
	 *   BUF == qrcodegen_BUFFER_LEN_FOR_VERSION(25) == 1713
	 */
	enum { VERSION_CEIL = 25, BUF = 1713 };

	/* largest payload (bytes) that Overlay::show() can encode */
	static constexpr size_t MAX_PAYLOAD = BUF;

	struct Header;
	struct Config;
	struct Dismiss_handler;
	class  Overlay;
}


/* instruction lines drawn above the QR (also reusable as a mailto body, etc.) */
struct Qr_gfx::Header
{
	static constexpr unsigned MAX = 16;
	String<96> l[MAX];
	unsigned   n = 0;
	void add(String<96> const &s) { if (n < MAX) l[n++] = s; }
};


struct Qr_gfx::Config
{
	unsigned version_cap = 12;   /* clamped to VERSION_CEIL by the caller     */
	unsigned module_px   = 6;    /* px/module fallback when screen size unknown*/
	unsigned quiet       = 4;    /* quiet zone (modules)                       */
	unsigned scale_max   = 16;   /* cap on px/module when sizing to the screen */
	Ecc      ecc         = ECC_QUARTILE;
};


struct Qr_gfx::Dismiss_handler : Interface
{
	/* invoked when the user clicks the [x] button or presses Esc; the overlay
	 * has already hidden itself by the time this is called */
	virtual void dismiss() = 0;
};


class Qr_gfx::Overlay
{
	private:

		Env             &_env;
		Dismiss_handler &_handler;
		Config           _cfg;

		Gui::Connection  _gui;

		Tff_font::Static_glyph_buffer<8192> _font_buf { };
		Tff_font         _font;

		Constructible<Gui::Top_level_view> _view { };
		Constructible<Attached_dataspace>  _fb   { };
		int _last_px = 0;                       /* re-buffer only on area change */

		Signal_handler<Overlay> _input_handler {
			_env.ep(), *this, &Overlay::_handle_input };
		Gui::Point _ptr         { 0, 0 };       /* last pointer pos (screen)     */
		Gui::Rect  _close_rect  { { 0, 0 }, { 0, 0 } };  /* [x] hit box (screen)  */
		Gui::Point _view_origin { 0, 0 };

		/* optional modal-focus report ("<name> active=yes|no") */
		Constructible<Expanding_reporter> _focus_reporter { };
		bool _focus_active = false;

		/* optional physical-screen-size source */
		Constructible<Attached_rom_dataspace> _panorama_rom { };

		unsigned char _qr [BUF];
		unsigned char _tmp[BUF];

		struct Screen { int w = 0, h = 0; bool valid = false; };

		static Screen _screen_of(Node const &n);
		Screen _screen();

		int  _text_w(char const *s) const;
		void _report_focus(bool active);
		void _handle_input();
		void _render(int modules, Header const &header);

	public:

		/*
		 * \param name          GUI-session label; also the modal-focus report
		 *                       node type ("<name> active=.../>", label "focus")
		 * \param emit_focus    publish the modal-focus report (so a gui_focus
		 *                       policy can focus this client while shown)
		 * \param use_panorama  open a "panorama" ROM for the real screen size
		 */
		Overlay(Env &env, char const *name, Config const &cfg,
		        Dismiss_handler &handler, bool emit_focus, bool use_panorama);

		void configure(Config const &cfg) { _cfg = cfg; }

		/* encode 'payload' and paint it; returns the QR module count, or 0 if
		 * the payload exceeds version_cap */
		int show(unsigned char const *payload, size_t len, Header const &header);

		/* hide the QR and release keyboard focus */
		void hide();

		bool shown() const { return _view.constructed(); }
};

#endif /* _INCLUDE__QR_GFX__OVERLAY_H_ */
