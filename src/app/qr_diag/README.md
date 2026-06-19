# qr_diag — Sculpt offline diagnostic QR (fused component)

Watches the runtime reports and, on a real (debounced) child failure, renders a
QR over the screen so a user can photograph it to submit the diagnostic — **no
keyboard, pointer, network, or storage** needed on the failing machine. It is
glue around two reusable units: [`diag_model`](../../../include/diag_model)
(parse `state`/`pci`/`usb`/`log` → payload) and [`qr_gfx`](../../lib/qr_gfx)
(encode + on-screen overlay). Kept as **one base-only process** for fail-time
robustness — it only needs nitpicker to render, even if the wm/leitzentrale is
down. `LIBS = base qr_gfx`.

The top-level [README](../../../README.md) covers the always-on Sculpt
deployment (`apply_qr_diag_overlay.sh`), the `mailto:` encoding, the
above-the-leitzentrale placement, and the modal-focus Esc dismiss.

## Screenshots (Sculpt image, QEMU)
On a real runtime-child failure, the QR appears **above the leitzentrale** as a
`mailto:` code with a red `[x]` dismiss button (also closable with Esc):

![qr_diag triggering on the Sculpt desktop](../../../docs/qr_diag_sculpt_triggered.png)

After dismissing, the Sculpt desktop returns — note the `qr diag` node now
present in the component graph:

![Sculpt desktop after dismissing the QR](../../../docs/qr_diag_dismissed.png)
