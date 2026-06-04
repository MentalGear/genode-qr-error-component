# qr_view — generic on-screen QR component

Renders the text from its configuration as a QR overlay, using the reusable
[`qr_gfx`](../../lib/qr_gfx) library. It knows nothing about diagnostics, so it
serves any "show this QR on screen" need (pairing codes, config/Wi-Fi URLs, …).

The payload is the config's `text` attribute (an empty payload hides the QR). The
config ROM is the idiomatic (re)configuration channel — back it with a
`dynamic_rom` or `report_rom` for content that changes at runtime. The user can
dismiss the QR with the `[x]` button or Esc. **base-only** (no libc).

## Config
```xml
<config version_cap="20" ecc="L" module_px="4" screen="panorama"
        text="https://example.com/...">
  <header text="Scan this with your phone"/>
</config>
```
`LIBS = base qr_gfx`.

## Screenshot
Booting [`run/qr_view_ac1.run`](../../../run/qr_view_ac1.run) with
`text="https://genode.org/qr_view-test"` renders the QR below; `zbarimg` decodes
it to exactly that URL:

![qr_view rendering its config text as a QR](../../../docs/qr_view_render.png)
