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
#include <input/event.h>
#include <input/keycodes.h>
#include <os/reporter.h>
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
enum { QR_MAGIC = 0x51 /*'Q'*/, FORMAT_VER = 3 };

enum {                       /* field tags */
	TAG_BUILD   = 0x01,      /* build/version string                  */
	TAG_UPTIME  = 0x02,      /* uptime ms (u32) -- log correlation     */
	TAG_FAIL    = 0x03,      /* failed child: name + exit value (u16)  */
	TAG_PCI_USB = 0x04,      /* USB host controller: vendor,device     */
	TAG_USBDEV  = 0x05,      /* USB device: vendor,product,class       */
	TAG_LOG     = 0x06,      /* recent log tail (u8-len-prefixed, ≤255)*/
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
		bool report_log = false;                /* opt-in: route log_buf ROM as "log" */
		bool use_panorama = false;              /* opt-in: size from "panorama" ROM */
		bool mailto_mode = false;               /* test mode: encode_mode="mailto" */
		/* Recipient address for mailto: mode. iOS Camera requires a recipient
		 * to open Mail; without one it shows "Add to Contact" instead. */
		String<64> mailto_to { };
	} _cfg { };

	/* Compile-time ceiling that sizes the qrcodegen buffers; runtime
	 * version_cap must stay <= this. */
	/* Binary mode works well at v12-15. URL mode (mailto: body ~200 bytes)
	 * needs v20+ at ECC-L, so the ceiling is raised to 25. The extra buffer
	 * space (~5 KB in BSS) is negligible for an 8 MB component. */
	static constexpr int VERSION_CEIL = 25;

	/* ---- mandatory reports ---- */
	Attached_rom_dataspace _state_rom { _env, "state"       };
	Attached_rom_dataspace _pci_rom   { _env, "pci"         };
	Attached_rom_dataspace _usb_rom   { _env, "usb_devices" };

	/* ---- optional build_info ROM: opened only on config opt-in (#2) ---- */
	Constructible<Attached_rom_dataspace> _ver_rom { };

	/* ---- optional log ROM: opened only on config opt-in ---- */
	/* Provided by the log_buf server; label "log".  The producer always emits
	 * XML (Expanding_reporter → Xml_generator), so xml() is safe to use here.
	 * Default-off for the same reason as build_info: a denied session is
	 * terminal in Genode 26.05. */
	Constructible<Attached_rom_dataspace> _log_rom { };

	/* ---- optional panorama ROM: real physical screen geometry ----
	 * Gui::Connection::info() reports only THIS session's view bounding box
	 * (0x0 before a view exists), so it cannot size a first-shown fullscreen
	 * overlay.  A nitpicker with 'report panorama="yes"' (Sculpt's gui) publishes
	 * a "panorama" report whose top-level node carries the screen width/height --
	 * the idiomatic way to learn the screen size (the sculpt manager reads
	 * "report -> gui/panorama" the same way).  Opened only on config opt-in
	 * (screen="panorama") because a denied session is terminal; the standalone
	 * demo omits it and falls back to info(). */
	Constructible<Attached_rom_dataspace> _panorama_rom { };

	Timer::Connection  _timer { _env };
	Gui::Connection    _gui   { _env, "qr_diag" };

	Tff_font::Static_glyph_buffer<8192> _font_buf { };
	Tff_font _font { _binary_default_tff_start, _font_buf };

	Constructible<Gui::Top_level_view> _view { };

	Constructible<Attached_dataspace> _fb { };
	int _last_px = 0;                            /* re-buffer only on change */
	Genode::uint64_t _last_sig = 0;              /* skip identical renders */

	/* ---- dismiss button -------------------------------------------------
	 * The QR is a raw, robust overlay (no window manager, so it still shows
	 * when a failure stops the leitzentrale/wm from coming up).  To let the
	 * user clear a *minor* error and keep working, qr_diag draws its own small
	 * "[x]" button and handles the click via its GUI input session.  Once
	 * dismissed, the same failure set stays hidden; a *different* failure (or
	 * the failure clearing and recurring) shows the QR again. */
	Signal_handler<Main> _input_handler { _env.ep(), *this, &Main::_handle_input };
	Gui::Point _ptr         { 0, 0 };   /* last pointer pos (screen coords)   */
	Gui::Rect  _close_rect  { { 0, 0 }, { 0, 0 } }; /* button hit box (screen) */
	Gui::Point _view_origin { 0, 0 };   /* current view origin (screen)       */
	Genode::uint64_t _dismissed_sig = 0;/* failure signature the user cleared */

	/* While the QR is shown qr_diag asks to be the focused client so the Esc
	 * key reaches it (a raw overlay otherwise never gets keyboard focus under
	 * Sculpt's external focus policy).  The report is read by the 'gui_focus'
	 * rom_filter, which focuses qr_diag while active="yes" and restores the
	 * normal focus when it returns to "no" -- so apps keep Esc when no QR is up. */
	Genode::Expanding_reporter _focus_reporter { _env, "qr_diag", "focus" };
	bool _focus_active = false;

	void _report_focus(bool active)
	{
		if (active == _focus_active) return;
		_focus_active = active;
		_focus_reporter.generate([&] (Genode::Generator &g) {
			g.attribute("active", active ? "yes" : "no"); });
	}

	/* scratch */
	static constexpr Genode::size_t RAW_MAX = 512;   /* raw bundle; fits any v<=15 QR */
	/* headroom kept free while packing the failure list so the trailing
	 * fields (device lists, TAG_TRUNC, TAG_END) always fit afterwards */
	static constexpr Genode::size_t FAIL_CAP_HEADROOM = 80;
	unsigned char _raw[RAW_MAX];

	static constexpr Genode::size_t QR_BUF = qrcodegen_BUFFER_LEN_FOR_VERSION(VERSION_CEIL);
	unsigned char _qr [QR_BUF];
	unsigned char _tmp[QR_BUF];

	/* url-mode scratch: a NUL-terminated 'data:text/html;base64,...' string and
	 * the human-readable summary it is built from. Must stay < QR_BUF so
	 * qrcodegen_encodeText can stage it in _tmp. */
	static constexpr Genode::size_t URL_MAX = QR_BUF - 1;
	char _url[URL_MAX + 1];
	struct Lines { static constexpr unsigned MAX = 16; String<80> l[MAX]; unsigned n = 0;
	               void add(String<80> const &s) { if (n < MAX) l[n++] = s; } };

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

		_gui.input.sigh(_input_handler);  /* clicks on the dismiss button */

		/* publish the initial (not-focused) state so gui_focus has the ROM */
		_focus_reporter.generate([&] (Genode::Generator &g) {
			g.attribute("active", "no"); });

		_state_rom.sigh(_state_handler);
		_handle_state();    /* evaluate current state at startup */
	}

	/* Track the pointer and dismiss when the user clicks the [x] button (or
	 * presses Esc).  Only meaningful while a QR view is shown. */
	void _handle_input()
	{
		bool dismiss = false;
		_gui.input.for_each_event([&] (Input::Event const &ev) {
			ev.handle_absolute_motion([&] (int x, int y) {
				_ptr = Gui::Point { x, y }; });
			ev.handle_press([&] (Input::Keycode key, Genode::Codepoint) {
				if (!_view.constructed()) return;
				if (key == Input::KEY_ESC) dismiss = true;
				if (key == Input::BTN_LEFT && _close_rect.contains(_ptr))
					dismiss = true; });
		});
		if (dismiss) _dismiss();
	}

	void _dismiss()
	{
		if (!_view.constructed()) return;
		_dismissed_sig = _last_sig;   /* keep this failure set hidden */
		_view.destruct();
		_report_focus(false);         /* release keyboard back to the system */
		log("qr_diag: dismissed by user (failures persist; "
		    "QR returns on a different failure)");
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
		_log_rom.conditional(_cfg.report_log,        _env, "log");
		_panorama_rom.conditional(_cfg.use_panorama, _env, "panorama");
	}

	/* Yield the physical screen (sw, sh) to 'fn', if it can be determined.
	 *
	 * A <panorama> node carries the screen geometry either as top-level
	 * width/height or, when composed of capture regions, in <capture> sub-nodes
	 * -- we take the bounding box of whichever is present.  We try the panorama
	 * report first (the idiomatic source; the sculpt manager reads it too) and
	 * fall back to the Gui session info().  Sculpt's *runtime* gui is a managed
	 * capture and may report an empty panorama to its clients; then neither
	 * source yields a size and 'fn' is not called, so the caller keeps its
	 * configured scale (set large via module_px) and renders at the origin.  On
	 * a framebuffer-owning nitpicker (the standalone demo, and typically real
	 * hardware) the size is available and the QR is centred. */
	static void _screen_of(Node const &n, auto const &fn)
	{
		int w = (int)n.attribute_value("width",  0U);
		int h = (int)n.attribute_value("height", 0U);
		if (w <= 0 || h <= 0) {          /* derive from capture sub-nodes */
			int x1 = 0, y1 = 0;
			n.for_each_sub_node("capture", [&] (Node const &c) {
				x1 = max(x1, (int)c.attribute_value("xpos",  0U)
				           + (int)c.attribute_value("width", 0U));
				y1 = max(y1, (int)c.attribute_value("ypos",  0U)
				           + (int)c.attribute_value("height",0U)); });
			w = x1; h = y1;
		}
		if (w > 0 && h > 0) fn(w, h);
	}

	void _with_screen(auto const &fn)
	{
		bool got = false;
		auto once = [&] (int w, int h) { if (!got) { got = true; fn(w, h); } };
		if (_panorama_rom.constructed()) {
			_panorama_rom->update();
			_screen_of(_panorama_rom->node(), once);
		}
		if (!got)
			_gui.with_info_node([&] (Node const &info) { _screen_of(info, once); });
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
		_cfg.report_log  = c.attribute_value("report_log",        false);
		_cfg.use_panorama = c.attribute_value("screen", String<12>()) == "panorama";
		_cfg.mailto_mode = c.attribute_value("encode_mode", String<8>("binary")) == "mailto";
		_cfg.mailto_to   = c.attribute_value("mailto_to", String<64>());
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
			/* USB host controllers (PCI class 0x0C / subclass 0x03).
			 * The real platform driver (device.cc) puts vendor_id, device_id,
			 * and a packed 24-bit class code all on the <pci-config> sub-node.
			 * We also accept the legacy separate class/subclass form for
			 * resilience across Genode releases. */
			_pci_rom.node().for_each_sub_node("device", [&] (Node const &d) {
				bool usb = false;
				Genode::uint16_t vid = 0, did = 0;
				d.with_optional_sub_node("pci-config", [&] (Node const &c) {
					unsigned const cls = c.attribute_value("class",    0U);
					unsigned const sub = c.attribute_value("subclass", 0U);
					if (sub) { if (cls == 0x0c && sub == 0x03) usb = true; }
					else     { if ((cls >> 8) == 0x0c03)       usb = true; } /* packed */
					if (usb) {
						vid = (Genode::uint16_t)c.attribute_value("vendor_id", 0U);
						did = (Genode::uint16_t)c.attribute_value("device_id", 0U);
					}
				});
				if (usb && p.reserve(5)) {
					p.tag(TAG_PCI_USB); p.u16(vid); p.u16(did);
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

		/* Log tail: include recent output from the optional log_buf ROM.
		 * xml() is intentional: log_buf always emits XML via Expanding_reporter. */
		if (!minimal && _log_rom.constructed()) {
			String<256> const log = _log_rom->xml().decoded_content<String<256>>();
			Genode::size_t const n = log.length() > 1 ? log.length() - 1 : 0;
			if (n > 0) { p.tag(TAG_LOG); p.str(log.string(), n); }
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

	/* =====================================================================
	 * MAILTO TEST MODE (encode_mode="mailto")
	 *
	 * Encodes a mailto: URL with the diagnostic summary in the body (RFC
	 * 6068). Scanning opens the phone's mail app pre-filled with the report
	 * -- no server, no app. The mailto_to attribute MUST be set to a
	 * recipient address: iOS Camera shows "Add to Contact" instead of
	 * opening Mail when there is no recipient in the URL.
	 * Needs higher version_cap than binary mode (~200 bytes vs ~54):
	 * set version_cap="25" ecc="L".
	 * ===================================================================== */

	/* Human-readable summary lines; reused for the mailto: body and the
	 * on-screen text header. */
	void _build_summary(Lines &L)
	{
		L.add("qr_diag diagnostic report");
		if (_ver_rom.constructed()) {
			String<48> const v = _ver_rom->node().attribute_value("version", String<48>());
			if (v.length() > 1) L.add(String<80>("build: ", v));
		}
		Genode::uint64_t const up = _timer.curr_time().trunc_to_plain_ms().value;
		L.add(String<80>("uptime: ", up, " ms"));
		_for_each_failure(_state_rom.node(), [&] (Failure const &f) {
			L.add(String<80>("FAIL ", f.name, " (exit ", f.code, ")")); });
		_pci_rom.node().for_each_sub_node("device", [&] (Node const &d) {
			bool usb = false;
			unsigned vid = 0, did = 0;
			d.with_optional_sub_node("pci-config", [&] (Node const &c) {
				unsigned const cls = c.attribute_value("class",    0U);
				unsigned const sub = c.attribute_value("subclass", 0U);
				if (sub) { if (cls == 0x0c && sub == 0x03) usb = true; }
				else     { if ((cls >> 8) == 0x0c03)       usb = true; }
				if (usb) {
					vid = c.attribute_value("vendor_id", 0U);
					did = c.attribute_value("device_id", 0U);
				} });
			if (usb) L.add(String<80>("pci-usb ", Hex(vid), ":", Hex(did))); });
		_usb_rom.node().for_each_sub_node("device", [&] (Node const &d) {
			L.add(String<80>("usb ", Hex(d.attribute_value("vendor_id", 0U)),
			                 ":", Hex(d.attribute_value("product_id", 0U)),
			                 " cls ", Hex(d.attribute_value("class", 0U)))); });

		if (_log_rom.constructed()) {
			String<512> const log = _log_rom->xml().decoded_content<String<512>>();
			char const *p = log.string();
			bool first = true;
			while (*p && L.n < Lines::MAX) {
				char const *end = p;
				while (*end && *end != '\n') ++end;
				size_t const n = (size_t)(end - p);
				if (n > 0) {
					if (first) { L.add(String<80>("log> ", Genode::Cstring(p, n))); first = false; }
					else         L.add(String<80>("  | ", Genode::Cstring(p, n)));
				}
				p = (*end == '\n') ? end + 1 : end;
			}
		}
	}

	/* Build 'mailto:<to>?subject=...&body=<percent-encoded lines>' into _url.
	 * Uses + for space and %0A for newlines (RFC 6068 §2).
	 * Returns the URL length, or 0 on overflow. */
	Genode::size_t _build_mailto()
	{
		static char const H[] = "0123456789ABCDEF";
		Lines L; _build_summary(L);
		Genode::size_t o = 0;

		auto put = [&] (char const *s) {
			while (*s && o < URL_MAX) _url[o++] = *s++; };
		auto pct = [&] (char const *s) {
			while (*s && o + 3 <= URL_MAX) {
				unsigned char c = (unsigned char)*s++;
				if ((c>='A'&&c<='Z')||(c>='a'&&c<='z')||
				    (c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~')
					{ _url[o++] = (char)c; }
				else if (c == ' ') { _url[o++] = '+'; }
				else { _url[o++]='%'; _url[o++]=H[c>>4]; _url[o++]=H[c&0xf]; }
			}
		};

		put("mailto:"); put(_cfg.mailto_to.string());
		put("?subject=Genode+diagnostic+report&body=");
		for (unsigned i = 0; i < L.n; i++) {
			if (i > 0) put("%0A");
			pct(L.l[i].string());
		}
		if (o >= URL_MAX) return 0;
		_url[o] = '\0';
		return o;
	}

	Genode::size_t _mailto_len = 0;

	/* encodeBinary (not encodeText) avoids a libc strlen dependency in the
	 * libc-free build; byte-mode QR is equally scannable for URL content.
	 * encodeBinary overwrites _url as scratch, so length is saved first. */
	bool _encode_mailto()
	{
		_mailto_len = _build_mailto();
		if (_mailto_len == 0 || _mailto_len > QR_BUF) return false;
		return qrcodegen_encodeBinary((unsigned char *)_url, _mailto_len, _qr, _cfg.ecc,
		                              qrcodegen_VERSION_MIN, (int)_cfg.version_cap,
		                              qrcodegen_Mask_AUTO, true);
	}

	/* ---- debounced trigger: only on a real, changed failure (#5) ---- */
	void _handle_state()
	{
		_state_rom.update(); _pci_rom.update(); _usb_rom.update();
		if (_ver_rom.constructed()) _ver_rom->update();
		if (_log_rom.constructed()) _log_rom->update();

		/* single pass: count failures and fold a cheap signature so a
		 * cascade of identical states renders only once (#5) */
		Genode::uint64_t sig = 0;
		unsigned const n = _for_each_failure(_state_rom.node(), [&] (Failure const &f) {
			for (Genode::size_t i = 0; i < f.name.length(); i++)
				sig = sig*131 + (unsigned char)f.name.string()[i];
			sig = sig*131 + (Genode::uint64_t)f.code;
		});

		if (n == 0) {
			_last_sig = 0;       /* reset: failed→healthy→failed must re-render */
			_dismissed_sig = 0;  /* a cleared failure may legitimately recur    */
			if (_view.constructed()) _view.destruct();
			_report_focus(false);
			log("qr_diag: healthy, no failure detected");
			return;
		}
		if (sig == _dismissed_sig) {                /* user cleared this set   */
			_last_sig = sig; return; }
		if (sig == _last_sig && _view.constructed())/* unchanged, already shown */
			return;
		_last_sig = sig;

		_debounce.schedule(Genode::Microseconds { _cfg.debounce_us }); /* settle, then _render_now */
	}

	void _render_now(Genode::Duration)
	{
		/* recovered during debounce? (cheap re-check before doing work) */
		{ unsigned n = 0; (void)_for_each_failure(_state_rom.node(),
			[&] (Failure const &) { n++; }); if (n == 0) return; }

		Lines header;
		unsigned n = 0;
		Genode::size_t raw_len = 0;
		bool ok;

		if (_cfg.mailto_mode) {
			ok = _encode_mailto();
			if (!ok) {
				warning("mailto URL exceeds version-", _cfg.version_cap,
				        " QR -- raise version_cap or lower ecc");
				return;
			}
			raw_len = _mailto_len;              /* _url was overwritten by encodeBinary */
		} else {
			raw_len = _pack(false, n);
			if (n == 0) return;
			ok = _encode(raw_len);
			if (!ok) {                          /* graceful degradation (#3) */
				raw_len = _pack(true, n);       /* drop device list */
				ok = _encode(raw_len);
			}
			if (!ok) {
				warning("diagnostic payload exceeds version-", _cfg.version_cap,
				        " QR even when minimal -- increase version_cap");
				return;
			}
		}
		header.add("Error Occurred");
		header.add("Please scan this QR Code with your mobile phone");
		header.add("to submit the error so we can fix it.");

		_render(qrcodegen_getSize(_qr), header);

		log("diag QR ready: ", _cfg.mailto_mode ? "mailto" : "binary",
		    " bytes=", raw_len, " modules=", qrcodegen_getSize(_qr),
		    " (fmt v3)");
	}

	/* =====================================================================
	 * GUI RENDER -- single Sculpt-native window: instruction text drawn
	 * via Tff_font+Text_painter above the QR matrix; both in the same
	 * framebuffer so no separate menu_view is needed (FR-10, NFR-1).
	 * ===================================================================== */
	int _text_w(char const *s) const {
		return (int)(_font.string_width(Genode::Utf8_ptr(s)).value >> 8); }

	void _render(int modules, Lines const &header)
	{
		int const q      = (int)_cfg.quiet;
		int const font_h = (int)_font.height();
		int const pad    = 8;

		/* text dimensions are scale-independent */
		int text_w = 0;
		for (unsigned i = 0; i < header.n; i++)
			text_w = max(text_w, _text_w(header.l[i].string()));
		int const text_h = pad + (int)header.n * font_h + pad;

		/* Pick the module scale and origin.
		 *
		 * Priority: the QR must never be too large for the screen.  When a
		 * screen size is available we size the QR to ~70% of the smaller usable
		 * dimension (so it always fits, with margin) capped at SCALE_MAX px per
		 * module (so it is not absurd on a huge display), then centre it.  When
		 * the size is NOT available (Sculpt's runtime gui usually reports an
		 * empty panorama to clients), we fall back to the configured 'module_px'
		 * -- kept conservative in the deployment so it fits even a small screen
		 * -- and render at the origin. */
		int const SCALE_MAX = 16;
		int s = max(1, (int)_cfg.scale);   /* conservative fallback */
		int origin_x = 0, origin_y = 0;
		_with_screen([&](int sw, int sh) {
			int const usable = min(sw, max(1, sh - text_h));
			int const fit_s  = (usable * 7 / 10) / (modules + 2*q);
			s = max(1, min(fit_s, SCALE_MAX));
			int const qw = max((modules + 2*q) * s, text_w + 2*pad);
			int const qh = text_h + (modules + 2*q) * s;
			origin_x = max(0, (sw - qw) / 2);
			origin_y = max(0, (sh - qh) / 2);
		});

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

		/* fill window white */
		for (int i = 0; i < w * h; i++) pixels[i] = white;

		/* header text lines, each horizontally centered */
		{
			Genode::Surface<Pixel_rgb888> surface(pixels, Gui::Area(w, h));
			for (unsigned i = 0; i < header.n; i++) {
				char const *line = header.l[i].string();
				Text_painter::paint(surface,
				    Text_painter::Position((w - _text_w(line)) / 2,
				                           pad + (int)i * font_h),
				    _font, Genode::Color::black(), line);
			}
		}

		Pixel_rgb888 const black(0, 0, 0);

		/* QR matrix, centered horizontally, below the text */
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

		/* dismiss button: a red [x] in the top-right corner.  Clicking it (or
		 * pressing Esc) hides the QR -- see _handle_input/_dismiss.  Drawn last
		 * so it sits above the header. */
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
			Genode::Surface<Pixel_rgb888> surface(pixels, Gui::Area(w, h));
			Text_painter::paint(surface,
			    Text_painter::Position(cb_x0 + (cb - _text_w("x")) / 2,
			                           cb_y0 + (cb - font_h) / 2),
			    _font, Genode::Color::rgb(255, 255, 255), "x");
			_close_rect = Gui::Rect(Gui::Point(_view_origin.x + cb_x0,
			                                   _view_origin.y + cb_y0),
			                        Gui::Area((unsigned)cb, (unsigned)cb));
		}

		_gui.framebuffer.refresh({ { 0, 0 }, Gui::Area { (unsigned)w, (unsigned)h } });
	}
};


void Component::construct(Genode::Env &env) { static Qr_diag::Main main(env); }
