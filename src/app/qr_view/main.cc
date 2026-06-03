/*
 * \brief  Generic on-screen QR component
 * \detail Renders the text from its configuration as a QR overlay, using the
 *         reusable qr_gfx library.  Knows nothing about diagnostics, so it
 *         serves any "show this QR on screen" need (pairing codes, config/Wi-Fi
 *         URLs, ...).  The payload is the config's "text" attribute (empty hides
 *         the QR).  The config ROM is the idiomatic (re)configuration channel --
 *         back it with a dynamic_rom or report_rom for content that changes at
 *         runtime.  The user can dismiss the QR with the [x] button or Esc.
 *         base-only (no libc).
 *
 *   <config version_cap="20" ecc="L" module_px="4" screen="panorama"
 *           text="https://example.com/...">
 *     <header text="Scan this with your phone"/>
 *   </config>
 */

#include <base/component.h>
#include <base/attached_rom_dataspace.h>
#include <base/log.h>
#include <base/node.h>
#include <util/string.h>
#include <qr_gfx/overlay.h>

namespace Qr_view { struct Main; using namespace Genode; }


struct Qr_view::Main : Qr_gfx::Dismiss_handler
{
	Env &_env;

	Attached_rom_dataspace _config { _env, "config" };

	struct Cfg { Qr_gfx::Config gfx { }; bool use_panorama = false; };

	Cfg _parse_config()
	{
		Cfg c { };
		Node const n = _config.node();
		c.gfx.version_cap = min(n.attribute_value("version_cap", 12u),
		                        (unsigned)Qr_gfx::VERSION_CEIL);
		c.gfx.module_px = n.attribute_value("module_px", 6u);
		c.gfx.quiet     = n.attribute_value("quiet",     4u);
		c.gfx.scale_max = n.attribute_value("scale_max", 16u);
		c.use_panorama  = n.attribute_value("screen", String<12>()) == "panorama";
		String<4> const e = n.attribute_value("ecc", String<4>("Q"));
		if      (e == "L") c.gfx.ecc = Qr_gfx::ECC_LOW;
		else if (e == "M") c.gfx.ecc = Qr_gfx::ECC_MEDIUM;
		else if (e == "H") c.gfx.ecc = Qr_gfx::ECC_HIGH;
		else               c.gfx.ecc = Qr_gfx::ECC_QUARTILE;
		return c;
	}

	Cfg _cfg = _parse_config();

	Qr_gfx::Overlay _overlay {
		_env, "qr_view", _cfg.gfx, *this, true /*emit_focus*/, _cfg.use_panorama };

	String<512> _payload { };

	Signal_handler<Main> _config_handler { _env.ep(), *this, &Main::_handle_config };

	Main(Env &env) : _env(env)
	{
		log("qr_view: started");
		_config.sigh(_config_handler);
		_handle_config();
	}

	void dismiss() override { log("qr_view: dismissed by user"); }

	Qr_gfx::Header _header(Node const &n) const
	{
		Qr_gfx::Header h { };
		n.for_each_sub_node("header", [&] (Node const &l) {
			h.add(l.attribute_value("text", String<96>())); });
		return h;
	}

	void _handle_config()
	{
		_config.update();
		_cfg = _parse_config();
		_overlay.configure(_cfg.gfx);

		Node const n = _config.node();
		_payload = n.attribute_value("text", String<512>());

		size_t const len = _payload.length() > 1 ? _payload.length() - 1 : 0;
		if (len == 0) { _overlay.hide(); return; }

		int const modules = _overlay.show((unsigned char const *)_payload.string(),
		                                  len, _header(n));
		if (modules == 0)
			warning("qr_view: content exceeds version-", _cfg.gfx.version_cap, " QR");
		else
			log("qr_view: QR ready: bytes=", len, " modules=", modules);
	}
};


void Component::construct(Genode::Env &env) { static Qr_view::Main main(env); }
