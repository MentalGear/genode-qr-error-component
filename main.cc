/*
 * \brief  Sculpt diagnostic-QR component
 * \detail Subscribes to existing Genode reports, packs a compact diagnostic
 *         bundle, deflates it (raw, preset dictionary), QR-encodes it, and
 *         renders the matrix to a GUI view. Fires only when a runtime child
 *         actually fails, debounced, so it needs no keyboard/mouse/network.
 *
 * Revision 2 -- applies the expert-review fixes:
 *   #1  fb re-construct guarded (destruct before construct; re-buffer only on
 *       area change)
 *   #2  optional ROMs are Constructible + tolerated-absent (no ctor throw)
 *   #3  no bogus capacity pre-check; encoder decides, with graceful fallback
 *   #4  version cap is low + configurable (default 12), not 40
 *   #5  render gated on a real failure + debounced; skipped if unchanged
 *   #6  Packer reserves before writing; sets a truncation flag; 255 cap
 *   #7  bundle carries {magic, format_ver, dict_ver} + uptime
 *   #8  PCI USB-controller match handles both report encodings (defensive)
 *   #10 DEF_MAX > RAW_MAX
 *   + config-driven tunables; multi-failure capture; human-readable log line
 *
 * M1 additions:
 *   - Gui view management (create_view / Geometry / To_front) so the window
 *     auto-raises without user input (NFR-1).
 *   - Report::Connection "dialog" publishes instruction text; menu_view in the
 *     run file renders it using Sculpt fonts (FR-10).
 */

#include <base/component.h>
#include <base/attached_rom_dataspace.h>
#include <base/attached_dataspace.h>
#include <base/signal.h>
#include <base/log.h>
#include <util/xml_node.h>
#include <util/reconstructible.h>
#include <util/string.h>
#include <gui_session/connection.h>
#include <timer_session/connection.h>
#include <os/pixel_rgb888.h>
#include <os/reporter.h>

/* libports */
#include <zlib.h>

/* vendor Nayuki's qrcodegen.{h,c} (MIT) next to this file; pin its version. */
extern "C" {
#include "qrcodegen.h"
}

namespace Qr_diag { struct Main; using namespace Genode; }


/* ------------------------------------------------------------------ *
 * Wire-format constants. Bump DICT_VER whenever `dict` changes and    *
 * FORMAT_VER whenever the field layout changes. The decoder keys off  *
 * these; without them a dict/schema edit silently corrupts old        *
 * decoders (review #7).                                               *
 * ------------------------------------------------------------------ */
enum { QR_MAGIC = 0x51 /*'Q'*/, FORMAT_VER = 1, DICT_VER = 1 };

enum {                       /* field tags */
	TAG_BUILD   = 0x01,      /* build/version string                  */
	TAG_UPTIME  = 0x02,      /* uptime ms (u32) -- log correlation     */
	TAG_FAIL    = 0x03,      /* failed child: name + exit value (u16)  */
	TAG_PCI_USB = 0x04,      /* USB host controller: vendor,device     */
	TAG_USBDEV  = 0x05,      /* USB device: vendor,product,class       */
	TAG_TRUNC   = 0xfe,      /* bundle was truncated to fit            */
	TAG_END     = 0xff,
};

/* Preset deflate dictionary -- residual tokens after binary packing.
 * Re-derive from real packed samples (zstd --train) and bump DICT_VER. */
static unsigned char const dict[] =
	"runtimedriverusb_hidusb_hostplatformpciehciuhcixhci"
	"bcm5974wellspringincompletebinaryexited";
static Genode::size_t const dict_len = sizeof(dict) - 1;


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
	void u16(Genode::uint16_t v)  { if (reserve(2)) { buf[len++]=v&0xff; buf[len++]=v>>8; } }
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
	} _cfg { };

	/* Compile-time ceiling that sizes the qrcodegen buffers; runtime
	 * version_cap must stay <= this. */
	static constexpr int VERSION_CEIL = 15;

	/* ---- mandatory reports ---- */
	Attached_rom_dataspace _state_rom { _env, "state"       };
	Attached_rom_dataspace _pci_rom   { _env, "pci"         };
	Attached_rom_dataspace _usb_rom   { _env, "usb_devices" };

	/* ---- optional reports: tolerate an unresolved route (review #2) ---- */
	Constructible<Attached_rom_dataspace> _ver_rom { };

	Timer::Connection    _timer         { _env };
	Gui::Connection      _gui           { _env, "qr_diag" };
	Expanding_reporter   _dialog_report { _env, "dialog", "dialog" };

	Gui::View_handle _view       { };    /* default-constructed = invalid */
	bool             _view_valid { false };

	Constructible<Attached_dataspace> _fb { };
	int _last_px = 0;                            /* re-buffer only on change */
	Genode::uint64_t _last_sig = 0;              /* skip identical renders */

	/* scratch */
	static constexpr Genode::size_t RAW_MAX = 1024;
	static constexpr Genode::size_t DEF_MAX = RAW_MAX + RAW_MAX/1000 + 64; /* #10 */
	unsigned char _raw[RAW_MAX];
	unsigned char _def[DEF_MAX];

	static constexpr Genode::size_t QR_BUF = qrcodegen_BUFFER_LEN_FOR_VERSION(VERSION_CEIL);
	unsigned char _qr [QR_BUF];
	unsigned char _tmp[QR_BUF];

	Signal_handler<Main> _state_handler { _env.ep(), *this, &Main::_handle_state };
	Signal_handler<Main> _timer_handler { _env.ep(), *this, &Main::_render_now    };

	Main(Env &env) : _env(env)
	{
		_load_config();
		try { _ver_rom.construct(_env, "build_info"); }
		catch (...) { /* optional -- absent is fine */ }

		_state_rom.sigh(_state_handler);
		_timer.sigh(_timer_handler);
		_handle_state();   /* evaluate current state at startup */
	}

	void _load_config()
	{
		Xml_node const c = _config.xml();
		_cfg.version_cap = min(c.attribute_value("version_cap", _cfg.version_cap),
		                       (unsigned)VERSION_CEIL);
		_cfg.scale       = c.attribute_value("module_px",  _cfg.scale);
		_cfg.quiet       = c.attribute_value("quiet",      _cfg.quiet);
		_cfg.debounce_us = c.attribute_value("debounce_ms",
		                       (Genode::uint64_t)(_cfg.debounce_us/1000)) * 1000;
		String<4> const e = c.attribute_value("ecc", String<4>("Q"));
		if      (e == "L") _cfg.ecc = qrcodegen_Ecc_LOW;
		else if (e == "M") _cfg.ecc = qrcodegen_Ecc_MEDIUM;
		else if (e == "H") _cfg.ecc = qrcodegen_Ecc_HIGH;
		else               _cfg.ecc = qrcodegen_Ecc_QUARTILE;
	}

	/* ---- collect ALL failed/stuck children (review #6 cascade) ---- */
	struct Failure { String<64> name; long code; };

	template <typename FN>
	unsigned _for_each_failure(Xml_node const &state, FN const &fn)
	{
		unsigned n = 0;
		state.for_each_sub_node("child", [&] (Xml_node const &child) {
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

	/* ---- pack the bundle. minimal=true drops the device list so the
	 *      payload still fits a low-version QR (graceful fallback, #3). ---- */
	Genode::size_t _pack(bool minimal, unsigned &n_failures)
	{
		Packer p(_raw, RAW_MAX);

		p.u8(QR_MAGIC); p.u8(FORMAT_VER); p.u8(DICT_VER);

		Genode::uint64_t const up_ms = _timer.curr_time().trunc_to_plain_ms().value;
		p.tag(TAG_UPTIME); p.u32((Genode::uint32_t)up_ms);

		if (_ver_rom.constructed()) {
			String<48> v = _ver_rom->xml().attribute_value("version", String<48>());
			if (v.length() > 1) { p.tag(TAG_BUILD); p.str(v.string(), v.length()-1); }
		}

		n_failures = _for_each_failure(_state_rom.xml(), [&] (Failure const &f) {
			if (p.len > RAW_MAX - 80) return;          /* cap to ~8-10 entries */
			p.tag(TAG_FAIL);
			p.str(f.name.string(), f.name.length()-1);
			p.u16((Genode::uint16_t)f.code);
		});

		if (!minimal) {
			/* USB host controllers (PCI class 0x0C / subclass 0x03). The
			 * platform report may expose this as separate class/subclass
			 * attrs or a packed 24-bit class code -- handle both (#8). */
			_pci_rom.xml().for_each_sub_node("device", [&] (Xml_node const &d) {
				bool usb = false;
				d.for_each_sub_node("pci-config", [&] (Xml_node const &c) {
					unsigned const cls  = c.attribute_value("class",    0U);
					unsigned const sub  = c.attribute_value("subclass", 0U);
					if (sub) { if (cls == 0x0c && sub == 0x03) usb = true; }
					else     { if ((cls >> 8) == 0x0c03) usb = true; }  /* packed */
				});
				if (usb && p.reserve(5)) {
					p.tag(TAG_PCI_USB);
					p.u16(d.attribute_value("vendor_id", 0U));
					p.u16(d.attribute_value("device_id", 0U));
				}
			});

			_usb_rom.xml().for_each_sub_node("device", [&] (Xml_node const &d) {
				if (!p.reserve(6)) return;
				p.tag(TAG_USBDEV);
				p.u16(d.attribute_value("vendor_id",  0U));
				p.u16(d.attribute_value("product_id", 0U));
				p.u8 ((unsigned char)d.attribute_value("class", 0U));
			});
		}

		if (p.truncated) p.tag(TAG_TRUNC);
		p.tag(TAG_END);
		return p.len;
	}

	Genode::size_t _deflate(Genode::size_t raw_len)
	{
		z_stream zs { };
		if (deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, -15, 9,
		                 Z_DEFAULT_STRATEGY) != Z_OK) return 0;
		deflateSetDictionary(&zs, dict, (uInt)dict_len);
		zs.next_in  = _raw; zs.avail_in  = (uInt)raw_len;
		zs.next_out = _def; zs.avail_out = (uInt)DEF_MAX;
		Genode::size_t out = (deflate(&zs, Z_FINISH) == Z_STREAM_END)
		                   ? DEF_MAX - zs.avail_out : 0;
		deflateEnd(&zs);
		return out;
	}

	/* try to QR-encode `def_len` bytes within the version cap; returns true
	 * on success (modules written to _qr). The encoder is the authority on
	 * capacity -- no hand-rolled size guess (#3). */
	bool _encode(Genode::size_t def_len)
	{
		if (def_len == 0 || def_len > QR_BUF) return false;
		Genode::memcpy(_tmp, _def, def_len);
		return qrcodegen_encodeBinary(_tmp, def_len, _qr, _cfg.ecc,
		                              qrcodegen_VERSION_MIN, (int)_cfg.version_cap,
		                              qrcodegen_Mask_AUTO, true);
	}

	/* ---- debounced trigger: only on a real, changed failure (#5) ---- */
	void _handle_state()
	{
		_state_rom.update(); _pci_rom.update(); _usb_rom.update();
		if (_ver_rom.constructed()) _ver_rom->update();

		unsigned n = 0;
		_for_each_failure(_state_rom.xml(), [&] (Failure const &) { n++; });
		if (n == 0) return;                         /* healthy -> no QR */

		/* cheap signature so a cascade of identical states renders once */
		Genode::uint64_t sig = 0;
		_for_each_failure(_state_rom.xml(), [&] (Failure const &f) {
			for (Genode::size_t i=0;i<f.name.length();i++)
				sig = sig*131 + (unsigned char)f.name.string()[i];
			sig = sig*131 + (Genode::uint64_t)f.code;
		});
		if (sig == _last_sig) return;
		_last_sig = sig;

		_timer.trigger_once(_cfg.debounce_us);      /* settle, then _render_now */
	}

	void _render_now()
	{
		unsigned n = 0;
		Genode::size_t raw_len = _pack(false, n);
		if (n == 0) return;                         /* recovered during debounce */

		Genode::size_t def_len = _deflate(raw_len);
		bool ok = _encode(def_len);

		if (!ok) {                                  /* graceful degradation (#3) */
			raw_len = _pack(true, n);               /* drop device list */
			def_len = _deflate(raw_len);
			ok = _encode(def_len);
		}
		if (!ok) {
			warning("diagnostic payload exceeds version-", _cfg.version_cap,
			        " QR even when minimal -- needs structured-append/animated");
			return;
		}

		_render(qrcodegen_getSize(_qr));

		/* Instruction text (FR-10) rendered via menu_view reading the
		 * "dialog" report published by _publish_dialog() inside _render(). */
		log("diag QR ready: failures=", n, " raw=", raw_len,
		    " deflated=", def_len, " modules=", qrcodegen_getSize(_qr),
		    " (fmt v", (int)FORMAT_VER, " dict v", (int)DICT_VER, ")");
	}

	/* =====================================================================
	 * GUI RENDER -- Sculpt/wm-aware: view is created once and raised via
	 * the command queue; the framebuffer dataspace is re-mapped only when
	 * the pixel area changes (NFR-2 guard).
	 * ===================================================================== */
	void _render(int modules)
	{
		int const s  = (int)_cfg.scale, q = (int)_cfg.quiet;
		int const px = (modules + 2*q) * s;

		if (px != _last_px) {
			/* Destroy existing view before re-buffering (prevents stale handle). */
			if (_view_valid) {
				_gui.destroy_view(_view);
				_view_valid = false;
			}
			_gui.buffer({ .area = Gui::Area(px, px), .alpha = false });
			if (_fb.constructed()) _fb.destruct();          /* #1 */
			_fb.construct(_env.rm(), _gui.framebuffer.dataspace());
			_last_px = px;
		}

		/* Create a WM-managed top-level view on first render or after re-buffer. */
		if (!_view_valid) {
			_view = _gui.create_view();
			_view_valid = true;
		}

		/* Position view to cover the entire buffer and raise it to front. */
		using Cmd = Gui::Session::Command;
		_gui.enqueue<Cmd::Geometry>(_view,
		    Gui::Rect(Gui::Point(0, 0), Gui::Area(px, px)));
		_gui.enqueue<Cmd::To_front>(_view, Gui::View_handle());
		_gui.execute();

		Pixel_rgb888 *pixels = _fb->local_addr<Pixel_rgb888>();
		Pixel_rgb888 const white(255,255,255), black(0,0,0);
		for (int y = 0; y < px; y++)
			for (int x = 0; x < px; x++) {
				int const mx = x/s - q, my = y/s - q;
				bool const dark = (mx>=0 && my>=0 && mx<modules && my<modules)
				               && qrcodegen_getModule(_qr, mx, my);
				pixels[y*px + x] = dark ? black : white;
			}

		_gui.framebuffer.refresh(0, 0, px, px);
		_publish_dialog(true);
	}

	/* Publish instruction text as a "dialog" report consumed by menu_view (FR-10). */
	void _publish_dialog(bool active)
	{
		if (!active) return;
		_dialog_report.generate([&] (Xml_generator &xml) {
			xml.node("vbox", [&] () {
				xml.node("label", [&] () {
					xml.attribute("text",
					    "An error occurred. Scan this code so it can be "
					    "forwarded to and resolved by the team.");
				});
			});
		});
	}
};


void Component::construct(Genode::Env &env) { static Qr_diag::Main main(env); }
