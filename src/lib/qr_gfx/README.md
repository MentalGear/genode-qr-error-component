# qr_gfx — reusable QR encode + on-screen overlay (library)

Generic, **base-only** (no libc) library: given a byte payload it encodes a QR
(Nayuki `qrcodegen`, binary mode) and paints it — with an instruction header and
a red `[x]` dismiss button — into a single nitpicker view. It also handles the
`[x]`/Esc dismiss and the modal-focus report. It knows nothing about
diagnostics, so it is reusable for any "show this QR on screen" need (pairing
codes, config/Wi-Fi URLs, …).

There is **no other QR renderer** in the Genode tree, depot, or ports — `qr_gfx`
fills that gap.

## Contents
- `../../../include/qr_gfx/overlay.h` — public API: `Qr_gfx::Overlay`
  (`show()`/`hide()`), `Qr_gfx::Config`, `Qr_gfx::Dismiss_handler`, `Header`
- `overlay.cc` — encode + sizing/centring + paint + input + focus report
- `qrcodegen.{c,h}` + `default.tff` — vendored encoder (MIT, pinned) + font

## API sketch
```cpp
Qr_gfx::Overlay overlay { env, "my_label", cfg, dismiss_handler,
                          /*emit_focus=*/true, /*use_panorama=*/false };
int modules = overlay.show(payload, len, header);   // encode + paint; 0 = too big
overlay.hide();                                     // remove view + release focus
```

## Output
Both QRs below are produced by `qr_gfx` — via the generic
[`qr_view`](../../app/qr_view) and the decoupled
[`diag_provider`](../../app/diag_provider) → `qr_view` path:

| `qr_view` (generic) | decoupled diagnostic |
|---|---|
| ![qr_view output](../../../docs/qr_view_render.png) | ![decoupled output](../../../docs/qr_split_render.png) |

Consumers: [`qr_diag`](../../app/qr_diag) (fused diagnostic),
[`qr_view`](../../app/qr_view), [`diag_provider`](../../app/diag_provider).
