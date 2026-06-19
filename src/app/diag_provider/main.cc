/*
 * \brief  Decoupled Sculpt diagnostic provider (no rendering)
 * \detail The retrieval+trigger half of qr_diag, split out for the decoupled
 *         deployment: it watches the runtime reports and, on a real (debounced)
 *         child failure, emits a ready-to-use qr_view *config* as a Report
 *         (text="mailto:..." + render attributes + a header).  A report_rom
 *         feeds that to a generic qr_view, which renders the QR.  On recovery it
 *         emits an empty <config/> so qr_view hides.  Text payloads only (binary
 *         mode stays internal to the fused qr_diag).  base-only (no libc).
 *
 *         Reuses diag_model for failure detection + the mailto: URL; pairs with
 *         the qr_gfx-based qr_view to demonstrate the module split as separate
 *         components.
 */

#include <base/component.h>
#include <base/attached_rom_dataspace.h>
#include <base/log.h>
#include <base/node.h>
#include <util/reconstructible.h>
#include <util/string.h>
#include <timer_session/connection.h>
#include <os/reporter.h>

#include <diag_model/model.h>   /* also pulls qr_gfx (Header, MAX_PAYLOAD) */

namespace Diag_provider { struct Main; using namespace Genode; }


struct Diag_provider::Main
{
	Env &_env;

	Attached_rom_dataspace _config { _env, "config" };

	struct Cfg {
		unsigned   version_cap = 25;
		unsigned   module_px   = 4;
		uint64_t   debounce_us = 750000;
		String<4>  ecc { "L" };
		String<64> mailto_to { };
	};

	Cfg _parse_config()
	{
		Cfg c { };
		Node const n = _config.node();
		c.version_cap = min(n.attribute_value("version_cap", c.version_cap),
		                    (unsigned)Qr_gfx::VERSION_CEIL);
		c.module_px   = n.attribute_value("module_px", c.module_px);
		c.debounce_us = n.attribute_value("debounce_ms",
		                    (uint64_t)(c.debounce_us/1000)) * 1000;
		c.ecc         = n.attribute_value("ecc", String<4>("L"));
		c.mailto_to   = n.attribute_value("mailto_to", String<64>());
		return c;
	}

	Cfg _cfg = _parse_config();

	Attached_rom_dataspace _state_rom { _env, "state"       };
	Attached_rom_dataspace _pci_rom   { _env, "pci"         };
	Attached_rom_dataspace _usb_rom   { _env, "usb_devices" };

	Timer::Connection _timer { _env };

	/* emits the qr_view config; a report_rom forwards it to qr_view's "config" */
	Expanding_reporter _out { _env, "config", "qr_view_config" };

	uint64_t _last_sig = 0;
	char     _url[Qr_gfx::MAX_PAYLOAD];

	Signal_handler<Main> _config_handler { _env.ep(), *this, &Main::_handle_config };
	Signal_handler<Main> _state_handler  { _env.ep(), *this, &Main::_handle_state  };
	Timer::One_shot_timeout<Main> _debounce { _timer, *this, &Main::_render_now };

	Main(Env &env) : _env(env)
	{
		log("diag_provider: started");
		_config.sigh(_config_handler);
		_handle_config();
		_emit_hidden();                 /* publish initial empty config */
		_state_rom.sigh(_state_handler);
		_handle_state();
	}

	void _handle_config() { _config.update(); _cfg = _parse_config(); }

	void _emit_hidden() { _out.generate([&] (Generator &) { }); }  /* <config/> */

	void _handle_state()
	{
		_state_rom.update(); _pci_rom.update(); _usb_rom.update();

		unsigned n = 0;
		Diag_model::for_each_failure(_state_rom.node(),
		                             [&] (Diag_model::Failure const &) { n++; });
		if (n == 0) {
			if (_last_sig) { _last_sig = 0; _emit_hidden();
			                 log("diag_provider: healthy"); }
			return;
		}
		uint64_t const sig = Diag_model::signature(_state_rom.node());
		if (sig == _last_sig) return;
		_last_sig = sig;
		_debounce.schedule(Microseconds { _cfg.debounce_us });
	}

	void _render_now(Duration)
	{
		unsigned n = 0;
		Diag_model::for_each_failure(_state_rom.node(),
		                             [&] (Diag_model::Failure const &) { n++; });
		if (n == 0) return;

		Node const st = _state_rom.node();
		Node const pc = _pci_rom.node();
		Node const us = _usb_rom.node();
		uint64_t const up = _timer.curr_time().trunc_to_plain_ms().value;
		String<48> const build { };
		String<512> const logtail { };
		Diag_model::Inputs const in { st, pc, us, up, build, logtail };

		size_t const len = Diag_model::build_mailto(_url, sizeof(_url),
		                                            _cfg.mailto_to, in);
		if (len == 0) {
			warning("diag_provider: mailto URL exceeds version-",
			        _cfg.version_cap, " QR -- raise version_cap or lower ecc");
			return;
		}

		String<Qr_gfx::MAX_PAYLOAD> const text { Cstring(_url, len) };
		_out.generate([&] (Generator &g) {
			g.attribute("version_cap", _cfg.version_cap);
			g.attribute("module_px",   _cfg.module_px);
			g.attribute("ecc",         _cfg.ecc);
			g.attribute("text",        text);
			g.node("header", [&] {
				g.attribute("text", String<48>("Error Occurred -- scan to report")); });
		});
		log("diag_provider: emitted qr_view config (mailto bytes=", len, ")");
	}
};


void Component::construct(Genode::Env &env) { static Diag_provider::Main main(env); }
