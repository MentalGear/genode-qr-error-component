/*
 * \brief  Sculpt diagnostic-QR component (fused, base-only)
 * \detail Glue around two reusable units:
 *           - diag_model (header): parse runtime reports → QR payload
 *           - qr_gfx     (lib):    encode + on-screen overlay (+ [x]/Esc, focus)
 *         This component owns the ROM sessions, the debounce timer, and the
 *         trigger/dismiss state machine; it fires only on a real, changed
 *         runtime-child failure, debounced, so it needs no keyboard/mouse/
 *         network/storage.  Kept as one process for fail-time robustness (it
 *         only needs nitpicker to render, even if the wm/leitzentrale is down).
 */

#include <base/component.h>
#include <base/attached_rom_dataspace.h>
#include <base/log.h>
#include <base/node.h>
#include <util/reconstructible.h>
#include <util/string.h>
#include <timer_session/connection.h>

#include <qr_gfx/overlay.h>
#include <diag_model/model.h>

namespace Qr_diag { struct Main; using namespace Genode; }


struct Qr_diag::Main : Qr_gfx::Dismiss_handler
{
	Env &_env;

	Attached_rom_dataspace _config { _env, "config" };

	struct Cfg {
		unsigned    version_cap = 12;       /* keep symbol screen-scannable     */
		unsigned    module_px   = 6;        /* px/module fallback               */
		unsigned    quiet       = 4;        /* quiet zone (modules)             */
		unsigned    scale_max   = 16;       /* cap when sizing to the screen    */
		uint64_t    debounce_us = 750000;   /* settle a failure cascade         */
		Qr_gfx::Ecc ecc         = Qr_gfx::ECC_QUARTILE;
		bool        report_build_info = false;
		bool        report_log  = false;
		bool        use_panorama = false;   /* size from "panorama" ROM         */
		bool        mailto_mode = false;    /* encode_mode="mailto"             */
		String<64>  mailto_to { };
	};

	Cfg _parse_config()
	{
		Cfg c { };
		Node const n = _config.node();
		c.version_cap = min(n.attribute_value("version_cap", c.version_cap),
		                    (unsigned)Qr_gfx::VERSION_CEIL);
		c.module_px   = n.attribute_value("module_px",   c.module_px);
		c.quiet       = n.attribute_value("quiet",       c.quiet);
		c.debounce_us = n.attribute_value("debounce_ms",
		                    (uint64_t)(c.debounce_us/1000)) * 1000;
		c.report_build_info = n.attribute_value("report_build_info", false);
		c.report_log  = n.attribute_value("report_log", false);
		c.use_panorama = n.attribute_value("screen", String<12>()) == "panorama";
		c.mailto_mode = n.attribute_value("encode_mode", String<8>("binary")) == "mailto";
		c.mailto_to   = n.attribute_value("mailto_to", String<64>());
		String<4> const e = n.attribute_value("ecc", String<4>("Q"));
		if      (e == "L") c.ecc = Qr_gfx::ECC_LOW;
		else if (e == "M") c.ecc = Qr_gfx::ECC_MEDIUM;
		else if (e == "H") c.ecc = Qr_gfx::ECC_HIGH;
		else               c.ecc = Qr_gfx::ECC_QUARTILE;
		return c;
	}

	Qr_gfx::Config _gfx_cfg() const {
		return { _cfg.version_cap, _cfg.module_px, _cfg.quiet, _cfg.scale_max, _cfg.ecc }; }

	Cfg _cfg = _parse_config();   /* parsed at construction (before _overlay) */

	/* ---- mandatory reports ---- */
	Attached_rom_dataspace _state_rom { _env, "state"       };
	Attached_rom_dataspace _pci_rom   { _env, "pci"         };
	Attached_rom_dataspace _usb_rom   { _env, "usb_devices" };

	/* ---- optional ROMs, opened only on config opt-in (denied = terminal) ---- */
	Constructible<Attached_rom_dataspace> _ver_rom { };
	Constructible<Attached_rom_dataspace> _log_rom { };

	Timer::Connection _timer { _env };

	/* the reusable renderer; emits the modal-focus report so Esc can dismiss */
	Qr_gfx::Overlay _overlay {
		_env, "qr_diag", _gfx_cfg(), *this, true /*emit_focus*/, _cfg.use_panorama };

	uint64_t _last_sig = 0;       /* skip identical renders                     */
	uint64_t _dismissed_sig = 0;  /* failure signature the user cleared via [x] */

	unsigned char _raw[512];               /* binary bundle scratch */
	char          _url[Qr_gfx::MAX_PAYLOAD];/* mailto URL scratch    */

	Signal_handler<Main> _config_handler { _env.ep(), *this, &Main::_handle_config };
	Signal_handler<Main> _state_handler  { _env.ep(), *this, &Main::_handle_state  };
	Timer::One_shot_timeout<Main> _debounce { _timer, *this, &Main::_render_now };

	Main(Env &env) : _env(env)
	{
		log("qr_diag: started (Genode 26.05, Sculpt-native display)");
		_config.sigh(_config_handler);
		_handle_config();              /* apply optional-ROM opt-ins + gfx cfg */
		_state_rom.sigh(_state_handler);
		_handle_state();               /* evaluate current state at startup    */
	}

	/* Qr_gfx::Dismiss_handler: overlay already hid itself + released focus */
	void dismiss() override
	{
		_dismissed_sig = _last_sig;    /* keep this failure set hidden */
		log("qr_diag: dismissed by user (failures persist; "
		    "QR returns on a different failure)");
	}

	void _handle_config()
	{
		_config.update();
		_cfg = _parse_config();
		_ver_rom.conditional(_cfg.report_build_info, _env, "build_info");
		_log_rom.conditional(_cfg.report_log,        _env, "log");
		_overlay.configure(_gfx_cfg());
		/* note: 'screen="panorama"' is honored at construction only */
	}

	/* debounced trigger: only on a real, changed failure */
	void _handle_state()
	{
		_state_rom.update(); _pci_rom.update(); _usb_rom.update();
		if (_ver_rom.constructed()) _ver_rom->update();
		if (_log_rom.constructed()) _log_rom->update();

		unsigned n = 0;
		Diag_model::for_each_failure(_state_rom.node(),
		                             [&] (Diag_model::Failure const &) { n++; });

		if (n == 0) {
			_last_sig = 0;
			_dismissed_sig = 0;        /* a cleared failure may legitimately recur */
			_overlay.hide();
			log("qr_diag: healthy, no failure detected");
			return;
		}

		uint64_t const sig = Diag_model::signature(_state_rom.node());
		if (sig == _dismissed_sig) { _last_sig = sig; return; }   /* user cleared */
		if (sig == _last_sig && _overlay.shown()) return;         /* unchanged    */
		_last_sig = sig;

		_debounce.schedule(Microseconds { _cfg.debounce_us });
	}

	void _render_now(Duration)
	{
		/* recovered during debounce? */
		unsigned n = 0;
		Diag_model::for_each_failure(_state_rom.node(),
		                             [&] (Diag_model::Failure const &) { n++; });
		if (n == 0) return;

		/* assemble the diagnostic inputs from the (live) ROM nodes */
		String<48> build { };
		if (_ver_rom.constructed())
			build = _ver_rom->node().attribute_value("version", String<48>());
		String<512> logtail { };
		if (_log_rom.constructed())
			logtail = _log_rom->xml().decoded_content<String<512>>();

		Node const st = _state_rom.node();
		Node const pc = _pci_rom.node();
		Node const us = _usb_rom.node();
		uint64_t const up = _timer.curr_time().trunc_to_plain_ms().value;
		Diag_model::Inputs const in { st, pc, us, up, build, logtail };

		Qr_gfx::Header header;
		header.add("Error Occurred");
		header.add("Please scan this QR Code with your mobile phone");
		header.add("to submit the error so we can fix it.");

		size_t len = 0;
		int    modules = 0;

		if (_cfg.mailto_mode) {
			len = Diag_model::build_mailto(_url, sizeof(_url), _cfg.mailto_to, in);
			if (len == 0) {
				warning("mailto URL exceeds version-", _cfg.version_cap,
				        " QR -- raise version_cap or lower ecc");
				return;
			}
			modules = _overlay.show((unsigned char const *)_url, len, header);
		} else {
			unsigned nf = 0;
			len = Diag_model::pack_binary(_raw, sizeof(_raw), in, false, nf);
			if (nf == 0) return;
			modules = _overlay.show(_raw, len, header);
			if (modules == 0) {                       /* graceful degradation */
				len = Diag_model::pack_binary(_raw, sizeof(_raw), in, true, nf);
				modules = _overlay.show(_raw, len, header);
			}
		}

		if (modules == 0) {
			warning("diagnostic payload exceeds version-", _cfg.version_cap,
			        " QR even when minimal -- increase version_cap");
			return;
		}

		log("diag QR ready: ", _cfg.mailto_mode ? "mailto" : "binary",
		    " bytes=", len, " modules=", modules,
		    " (fmt v", (int)Diag_model::FORMAT_VER, ")");
	}
};


void Component::construct(Genode::Env &env) { static Qr_diag::Main main(env); }
