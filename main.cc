/*
 * \brief  Sculpt diagnostic-QR component
 * \detail Subscribes to existing Genode reports, packs a compact diagnostic
 *         bundle, QR-encodes it, and renders the matrix to a GUI view.
 *         Fires only when a runtime child actually fails, debounced, so it
 *         needs no keyboard/mouse/network.
 *
 * Revision 2 -- applies the expert-review fixes:
 *   #1  fb re-construct guarded (destruct before construct; re-buffer only on
 *       area change)
 *   #2  optional build_info ROM is opened only on explicit config opt-in
 *       (report_build_info). A denied session is terminal in Genode 26.05
 *       (framework calls sleep_forever(), it does not throw), so a try/catch
 *       cannot make a ROM optional -- see DEBUGGING_NOTES.md.
 *   #3  no bogus capacity pre-check; encoder decides, with graceful fallback
 *   #4  version cap is low + configurable (default 12), not 40
 *   #5  render gated on a real failure + debounced; skipped if unchanged
 *   #6  Packer reserves before writing; sets a truncation flag; 255 cap
 *   #7  bundle carries {magic, format_ver} + uptime
 *   #8  PCI USB-controller match handles both report encodings (defensive)
 *   + config-driven tunables; multi-failure capture; human-readable log line
 *
 * M1 additions:
 *   - Sculpt-native display: single Gui::Top_level_view through Sculpt WM;
 *     instruction text rendered via Tff_font+Text_painter directly into the
 *     framebuffer (no separate menu_view needed). Raises without user input
 *     (NFR-1, FR-10).
 *   - No zlib: bundle is encoded raw; typical payload ~50-80 bytes, well
 *     within a version-10 QR (ECC-Q 8-bit byte capacity is 151 bytes).
 */

#include <base/component.h>
#include <base/attached_rom_dataspace.h>
#include <base/attached_dataspace.h>
#include <base/signal.h>
#include <base/log.h>
#include <base/node.h>
#include <util/reconstructible.h>
#include <util/string.h>
#include <gui_session/connection.h>
#include <timer_session/connection.h>
#include <os/pixel_rgb888.h>
#include <os/surface.h>
#include <util/color.h>
#include <util/utf8.h>
#include <nitpicker_gfx/tff_font.h>
#include <nitpicker_gfx/text_painter.h>

extern char _binary_default_tff_start[];

/* vendor Nayuki's qrcodegen.{h,c} (MIT) next to this file; pin its version. */
extern "C" {
#include "qrcodegen.h"
}

namespace Qr_diag { struct Main; using namespace Genode; }


/* Wire-format versioning: bump FORMAT_VER whenever field layout changes. */
enum { QR_MAGIC = 0x51 /*'Q'*/, FORMAT_VER = 2 };

enum {                       /* field tags */
	TAG_BUILD   = 0x01,      /* build/version string                  */
	TAG_UPTIME  = 0x02,      /* uptime ms (u32) -- log correlation     */
	TAG_FAIL    = 0x03,      /* failed child: name + exit value (u16)  */
	TAG_PCI_USB = 0x04,      /* USB host controller: vendor,device     */
	TAG_USBDEV  = 0x05,      /* USB device: vendor,product,class       */
	TAG_TRUNC   = 0xfe,      /* bundle was truncated to fit            */
	TAG_END     = 0xff,
};


/* Bounds-checked, reservation-based binary writer (review #6). */
struct Packer
{
	unsigned char *buf; Genode::size_t cap, len = 0; bool truncated = false;

	Packer(unsigned char *b, Genode::size_t c) : buf(b), cap(c) { }

	bool reserve(Genode::size_t n) {
		if (len + n > cap) { truncated = true; return false; }
		return true;
	}
	void u8 (unsigned char v)     { if (reserve(1)) buf[len++] = v; }
	void u16(Genode::uint16_t v)  { if (reserve(2)) { buf[len++]=(uint8_t)(v&0xff); buf[len++]=(uint8_t)(v>>8); } }
	void u32(Genode::uint32_t v)  { if (reserve(4)) { for (int i=0;i<4;i++) buf[len++]=(v>>(8*i))&0xff; } }

	/* length-prefixed string; never desyncs -- reserves the whole field
	 * up front and clamps to 255. */
	void str(char const *s, Genode::size_t n) {
		if (n > 255) n = 255;
		if (!reserve(n + 1)) return;       /* atomic: all-or-nothing */
		buf[len++] = (unsigned char)n;
		for (Genode::size_t i = 0; i < n; i++) buf[len++] = s[i];
	}
	void tag(unsigned char t) { u8(t); }
};


struct Qr_diag::Main
{
	Env &_env;

	/* ---- config-driven tunables (review #8 maintainer lens) ---- */
	Attached_rom_dataspace _config { _env, "config" };

	struct Cfg {
		unsigned       version_cap = 12;        /* keep symbol screen-scannable */
		unsigned       scale       = 6;         /* px per module */
		unsigned       quiet       = 4;         /* quiet zone in modules */
		Genode::uint64_t debounce_us = 750000;  /* settle a failure cascade */
		qrcodegen_Ecc  ecc         = qrcodegen_Ecc_QUARTILE;
		bool report_build_info = false;         /* opt-in: see build_info note */
	} _cfg { };

	/* Compile-time ceiling that sizes the qrcodegen buffers; runtime
	 * version_cap must stay <= this. */
	static constexpr int VERSION_CEIL = 15;

	/* ---- mandatory reports ---- */
	Attached_rom_dataspace _state_rom { _env, "state"       };
	Attached_rom_dataspace _pci_rom   { _env, "pci"         };
	Attached_rom_dataspace _usb_rom   { _env, "usb_devices" };

	/* ---- optional build_info ROM: opened only on config opt-in (#2) ---- */
	Constructible<Attached_rom_dataspace> _ver_rom { };

	Timer::Connection  _timer { _env };
	Gui::Connection    _gui   { _env, "qr_diag" };

	Tff_font::Static_glyph_buffer<8192> _font_buf { };
	Tff_font _font { _binary_default_tff_start, _font_buf };

	Constructible<Gui::Top_level_view> _view { };

	Constructible<Attached_dataspace> _fb { };
	int _last_px = 0;                            /* re-buffer only on change */
	Genode::uint64_t _last_sig = 0;              /* skip identical renders */

	/* scratch */
	static constexpr Genode::size_t RAW_MAX = 512;   /* raw bundle; fits any v<=15 QR */
	/* headroom kept free while packing the failure list so the trailing
	 * fields (device lists, TAG_TRUNC, TAG_END) always fit afterwards */
	static constexpr Genode::size_t FAIL_CAP_HEADROOM = 80;
	unsigned char _raw[RAW_MAX];

	static constexpr Genode::size_t QR_BUF = qrcodegen_BUFFER_LEN_FOR_VERSION(VERSION_CEIL);
	unsigned char _qr [QR_BUF];
	unsigned char _tmp[QR_BUF];

	Signal_handler<Main> _config_handler { _env.ep(), *this, &Main::_handle_config };
	Signal_handler<Main> _state_handler  { _env.ep(), *this, &Main::_handle_state  };

	/* One_shot_timeout is the canonical non-blocking debounce idiom in 26.05;
	 * it switches _timer to TIMEOUT_FRAMEWORK mode (more accurate curr_time,
	 * safe rescheduling via schedule() without an explicit discard). */
	Timer::One_shot_timeout<Main> _debounce { _timer, *this, &Main::_render_now };

	Main(Env &env) : _env(env)
	{
		log("qr_diag: started (Genode 26.05, Sculpt-native display)");

		_config.sigh(_config_handler);
		_handle_config();   /* load tunables and resolve build_info opt-in */

		_state_rom.sigh(_state_handler);
		_handle_state();    /* evaluate current state at startup */
	}

	/* Re-read tunables on config change and (de)activate the optional
	 * build_info ROM accordingly. */
	void _handle_config()
	{
		_config.update();
		_load_config();

		/*
		 * build_info is an optional enrichment of the QR payload (a short
		 * version string). It must NOT be opened speculatively: in Genode
		 * 26.05 a denied session is terminal -- the framework logs an error
		 * and calls sleep_forever(); it does not throw (see
		 * base/src/lib/base/component.cc, Session_error::DENIED). A
		 * try/catch around the construction is therefore dead code and
		 * cannot make the ROM optional. We instead gate the session on an
		 * explicit opt-in: an integrator that routes a build_info ROM sets
		 * 'report_build_info="yes"' and thereby owns the dependency, exactly
		 * as Sculpt provides build_info as a parent service to its runtime
		 * children. 'conditional' opens the session when opted in and drops
		 * it when opted out; absent the opt-in we never open it, so the QR
		 * is simply emitted without the version field.
		 */
		_ver_rom.conditional(_cfg.report_build_info, _env, "build_info");
	}

	void _load_config()
	{
		Node const c = _config.node();
		_cfg.version_cap = min(c.attribute_value("version_cap", _cfg.version_cap),
		                       (unsigned)VERSION_CEIL);
		_cfg.scale       = c.attribute_value("module_px",  _cfg.scale);
		_cfg.quiet       = c.attribute_value("quiet",      _cfg.quiet);
		_cfg.debounce_us = c.attribute_value("debounce_ms",
		                       (Genode::uint64_t)(_cfg.debounce_us/1000)) * 1000;
		_cfg.report_build_info = c.attribute_value("report_build_info", false);
		String<4> const e = c.attribute_value("ecc", String<4>("Q"));
		if      (e == "L") _cfg.ecc = qrcodegen_Ecc_LOW;
		else if (e == "M") _cfg.ecc = qrcodegen_Ecc_MEDIUM;
		else if (e == "H") _cfg.ecc = qrcodegen_Ecc_HIGH;
		else               _cfg.ecc = qrcodegen_Ecc_QUARTILE;
	}

	/* ---- collect ALL failed/stuck children (review #6 cascade) ---- */
	struct Failure { String<64> name; long code; };

	template <typename FN>
	unsigned _for_each_failure(Node const &state, FN const &fn)
	{
		unsigned n = 0;
		state.for_each_sub_node("child", [&] (Node const &child) {
			bool const stuck  = child.attribute_value("state", String<16>()) == "incomplete";
			bool const exited = child.has_attribute("exited");
			long const ev     = child.attribute_value("exited", 0L);
			if (stuck || (exited && ev != 0)) {
				fn(Failure { child.attribute_value("binary", String<64>("?")),
				             exited ? ev : -1 });
				n++;
			}
		});
		return n;
	}

	/* Pack the bundle. minimal=true drops the device list so the
	 * payload fits a lower-version QR (graceful fallback, #3). */
	Genode::size_t _pack(bool minimal, unsigned &n_failures)
	{
		Packer p(_raw, RAW_MAX);

		p.u8(QR_MAGIC); p.u8(FORMAT_VER);

		Genode::uint64_t const up_ms = _timer.curr_time().trunc_to_plain_ms().value;
		p.tag(TAG_UPTIME); p.u32((Genode::uint32_t)up_ms);

		if (_ver_rom.constructed()) {
			String<48> v = _ver_rom->node().attribute_value("version", String<48>());
			if (v.length() > 1) { p.tag(TAG_BUILD); p.str(v.string(), v.length()-1); }
		}

		n_failures = _for_each_failure(_state_rom.node(), [&] (Failure const &f) {
			/* Stop packing once we near the buffer end, but flag the
			 * truncation so the receiver knows entries were dropped -- the
			 * explicit cap bypasses Packer::reserve, which would otherwise
			 * set it. n_failures still reflects the true total for the log. */
			if (p.len > RAW_MAX - FAIL_CAP_HEADROOM) { p.truncated = true; return; }
			p.tag(TAG_FAIL);
			p.str(f.name.string(), f.name.length()-1);
			p.u16((Genode::uint16_t)f.code);
		});

		if (!minimal) {
			/* USB host controllers (PCI class 0x0C / subclass 0x03). The
			 * platform report may expose this as separate class/subclass
			 * attrs or a packed 24-bit class code -- handle both (#8). */
			_pci_rom.node().for_each_sub_node("device", [&] (Node const &d) {
				bool usb = false;
				d.for_each_sub_node("pci-config", [&] (Node const &c) {
					unsigned const cls  = c.attribute_value("class",    0U);
					unsigned const sub  = c.attribute_value("subclass", 0U);
					if (sub) { if (cls == 0x0c && sub == 0x03) usb = true; }
					else     { if ((cls >> 8) == 0x0c03) usb = true; }  /* packed */
				});
				if (usb && p.reserve(5)) {
					p.tag(TAG_PCI_USB);
					p.u16((Genode::uint16_t)d.attribute_value("vendor_id", 0U));
					p.u16((Genode::uint16_t)d.attribute_value("device_id", 0U));
				}
			});

			_usb_rom.node().for_each_sub_node("device", [&] (Node const &d) {
				if (!p.reserve(6)) return;
				p.tag(TAG_USBDEV);
				p.u16((Genode::uint16_t)d.attribute_value("vendor_id",  0U));
				p.u16((Genode::uint16_t)d.attribute_value("product_id", 0U));
				p.u8 ((unsigned char)d.attribute_value("class", 0U));
			});
		}

		if (p.truncated) p.tag(TAG_TRUNC);
		p.tag(TAG_END);
		return p.len;
	}

	/* QR-encode raw_len bytes from _raw within the version cap; returns true
	 * on success (modules written to _qr). The encoder is the authority on
	 * capacity -- no hand-rolled size guess (#3). */
	bool _encode(Genode::size_t raw_len)
	{
		if (raw_len == 0 || raw_len > QR_BUF) return false;
		Genode::memcpy(_tmp, _raw, raw_len);
		return qrcodegen_encodeBinary(_tmp, raw_len, _qr, _cfg.ecc,
		                              qrcodegen_VERSION_MIN, (int)_cfg.version_cap,
		                              qrcodegen_Mask_AUTO, true);
	}

	/* ---- debounced trigger: only on a real, changed failure (#5) ---- */
	void _handle_state()
	{
		_state_rom.update(); _pci_rom.update(); _usb_rom.update();
		if (_ver_rom.constructed()) _ver_rom->update();

		/* single pass: count failures and fold a cheap signature so a
		 * cascade of identical states renders only once (#5) */
		Genode::uint64_t sig = 0;
		unsigned const n = _for_each_failure(_state_rom.node(), [&] (Failure const &f) {
			for (Genode::size_t i = 0; i < f.name.length(); i++)
				sig = sig*131 + (unsigned char)f.name.string()[i];
			sig = sig*131 + (Genode::uint64_t)f.code;
		});

		if (n == 0)           return;               /* healthy -> no QR */
		if (sig == _last_sig) return;               /* unchanged -> skip */
		_last_sig = sig;

		_debounce.schedule(Genode::Microseconds { _cfg.debounce_us }); /* settle, then _render_now */
	}

	void _render_now(Genode::Duration)
	{
		unsigned n = 0;
		Genode::size_t raw_len = _pack(false, n);
		if (n == 0) return;                         /* recovered during debounce */

		bool ok = _encode(raw_len);

		if (!ok) {                                  /* graceful degradation (#3) */
			raw_len = _pack(true, n);               /* drop device list */
			ok = _encode(raw_len);
		}
		if (!ok) {
			warning("diagnostic payload exceeds version-", _cfg.version_cap,
			        " QR even when minimal -- increase version_cap");
			return;
		}

		_render(qrcodegen_getSize(_qr));

		log("diag QR ready: failures=", n, " raw=", raw_len,
		    " modules=", qrcodegen_getSize(_qr),
		    " (fmt v", (int)FORMAT_VER, ")");
	}

	/* =====================================================================
	 * GUI RENDER -- single Sculpt-native window: instruction text drawn
	 * via Tff_font+Text_painter above the QR matrix; both in the same
	 * framebuffer so no separate menu_view is needed (FR-10, NFR-1).
	 * ===================================================================== */
	void _render(int modules)
	{
		static char const *const msg =
		    "An error occurred - scan QR code to report";

		int const s     = (int)_cfg.scale;
		int const q     = (int)_cfg.quiet;
		int const qr_px = (modules + 2*q) * s;

		int const font_h = (int)_font.height();
		int const pad    = 8;
		int const msg_w  = (int)(
		    _font.string_width(Genode::Utf8_ptr(msg)).value >> 8);
		int const w = max(qr_px, msg_w + 2*pad);
		int const h = pad + font_h + pad + qr_px;

		if (qr_px != _last_px) {
			_view.destruct();
			_gui.buffer({ .area = Gui::Area(w, h), .alpha = false });
			if (_fb.constructed()) _fb.destruct();
			_fb.construct(_env.rm(), _gui.framebuffer.dataspace());
			_last_px = qr_px;
		}

		if (!_view.constructed())
			_view.construct(_gui,
			    Gui::Rect(Gui::Point(0, 0), Gui::Area(w, h)));
		else
			_view->front();

		Pixel_rgb888 *const pixels = _fb->local_addr<Pixel_rgb888>();
		Pixel_rgb888  const white(255, 255, 255);
		Pixel_rgb888  const black(0,   0,   0  );

		/* fill window white */
		for (int i = 0; i < w * h; i++) pixels[i] = white;

		/* instruction text, horizontally centered */
		{
			Genode::Surface<Pixel_rgb888> surface(pixels, Gui::Area(w, h));
			Text_painter::paint(surface,
			    Text_painter::Position((w - msg_w) / 2, pad),
			    _font, Genode::Color::black(), msg);
		}

		/* QR matrix, centered horizontally, below the text */
		int const qr_x0 = (w - qr_px) / 2;
		int const qr_y0 = pad + font_h + pad;
		for (int y = 0; y < qr_px; y++)
			for (int x = 0; x < qr_px; x++) {
				int const mx = x/s - q, my = y/s - q;
				bool const dark = (mx>=0 && my>=0 && mx<modules && my<modules)
				               && qrcodegen_getModule(_qr, mx, my);
				if (dark)
					pixels[(qr_y0 + y) * w + (qr_x0 + x)] = black;
			}

		_gui.framebuffer.refresh({ { 0, 0 }, Gui::Area { (unsigned)w, (unsigned)h } });
	}
};


void Component::construct(Genode::Env &env) { static Qr_diag::Main main(env); }
