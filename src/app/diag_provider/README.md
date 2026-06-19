# diag_provider — decoupled diagnostic provider (no rendering)

The retrieval + trigger half of [`qr_diag`](../qr_diag), split out for the
decoupled deployment. On a real (debounced) runtime-child failure it emits a
ready-to-use [`qr_view`](../qr_view) *config* as a Report
(`text="mailto:…"` + render attributes + a header) **instead of rendering**; a
`report_rom` forwards it to a generic `qr_view`, which draws the QR. On recovery
it emits an empty `<config/>` so `qr_view` hides.

Text payloads only (binary mode stays internal to the fused `qr_diag`). Reuses
[`diag_model`](../../../include/diag_model). **base-only** (no libc).

## Wiring
```
dynamic_rom (state) → diag_provider → report_rom → qr_view → nitpicker
```
See [`run/qr_split_ac1.run`](../../../run/qr_split_ac1.run).

## Screenshot
With a `usb_hid exit=1` failure injected, `diag_provider` builds the mailto URL
and `qr_view` renders it; the on-screen QR `zbarimg`-decodes to
`mailto:…&body=…FAIL+usb_hid+(exit 1)`:

![decoupled diag_provider → qr_view](../../../docs/qr_split_render.png)
