# qr_diag refactor — reusable Genode modules

Status: steps 1–3 done (verified). Goal: single-source the QR renderer so it is
reusable (and depot-publishable — no QR renderer exists anywhere in the Genode
tree, depot, or ports), **without** weakening the fail-time robustness of the
diagnostic.

Verification: `app/qr_diag` + `app/qr_view` + `lib qr_gfx` + `server/log_buf`
compile; AC tests `qr_diag_ac1/ac5/ac6` pass; the Sculpt usb_hid image (built via
`build_sculpt_iso.sh --usb-hid`) triggers, the QR decodes to the expected
`mailto:` URL, Esc/`[x]` dismiss works, and a clean boot is healthy with no
false QR — i.e. behavior is identical to before the split.

## Decision
- Keep **`qr_diag`** as the default, fused, base-only deployable (one process,
  only needs nitpicker — survives a broken wm/leitzentrale).
- Factor the reusable halves into **library units** that `qr_diag` links:
  - **`qr_gfx`** (static lib): QR *encode + on-screen overlay* — sizing/centring,
    the `[x]` button, GUI input, the modal-focus report. Generic; knows nothing
    about diagnostics.
  - **`diag_model`** (header-only): Sculpt *diagnostic parsing + formatting* —
    failure detection, dedup signature, summary, binary bundle, `mailto:` URL.
- Add a thin generic **`qr_view`** component that wraps `qr_gfx` (content ROM →
  QR overlay) for general reuse and depot publishing.
- Everything stays **base-only** (no libc).

## Layout (`repos/world/`, mirrored from this repo's `src/`, `include/`, `lib/`)
```
include/qr_gfx/overlay.h        public API of the render lib
include/diag_model/model.h      header-only diag parsing/formatting
lib/mk/qr_gfx.mk                builds the qr_gfx static lib
src/lib/qr_gfx/{overlay.cc,qr_encoder.h,qrcodegen.{c,h},*stubs*,default.tff}
src/app/qr_diag/main.cc         FUSED component (LIBS = base qr_gfx)
src/app/qr_view/main.cc         GENERIC component (LIBS = base qr_gfx)
src/server/log_buf/             unchanged
```

## Module APIs
- `Qr_gfx::Overlay(Env&, Label name, Config const&, Dismiss_handler&)`
  - `show(payload, len, Header const&)` — encode (qrcodegen binary mode, which the
    URL path also uses) + render; grabs focus.
  - `hide()` — destruct view, release focus.
  - `configure(Config const&)` — update render params on config change.
  - owns: `Gui::Connection`, font, view, fb, input handler, focus `Expanding_reporter`
    (if `emit_focus`), optional `panorama` ROM (if `use_panorama`), qr buffers.
- `Diag_model` (free functions over `Genode::Node`): `for_each_failure`,
  `signature`, `build_summary`, `pack_binary`, `build_mailto`.

## Trigger ownership (stays in `qr_diag`)
`qr_diag` owns the ROM sessions (`state`/`pci`/`usb_devices`/`build_info`/`log`),
the debounce `Timer`, and the trigger/dismiss state machine (`_last_sig`,
`_dismissed_sig`). On a real failure it asks `diag_model` for the payload and
calls `Overlay::show`; `Overlay` calls back `dismiss()` on `[x]`/Esc.

## Decoupled deployment (future, optional, behind a flag — not default)
`diag_provider` (emits text `content` Report) + `qr_view` (renders it, emits
`dismissed`/`focus`) joined by a `report_rom`. Text payloads only (mailto/URL);
binary mode stays internal to the fused `qr_diag`.

## Migration steps (each verified: compile + AC tests + Sculpt boot)
1. [done] Extract `qr_gfx` lib; `qr_diag` uses it — identical behavior.
2. [done] Extract `diag_model.h`; `qr_diag` uses it.
3. [done] Add `qr_view` component (compiles, deployable, wraps `qr_gfx`).
4. [done] `qr_view` AC test (`run/qr_view_ac1.run`): config `text="..."` → QR;
   asserts "qr_view: QR ready" (also wired into the build-and-test CI).
5. [done] decoupled deployment: `app/diag_provider` (retrieval+trigger half;
   emits the qr_view config as a Report, no rendering) + `run/qr_split_ac1.run`
   wiring `diag_provider -> report_rom -> qr_view`.  Verified: passes
   ("diag_provider: emitted qr_view config" -> "qr_view: QR ready"); wired into
   CI.  The decoupled model is thus proven as separate components; packaging it
   into the Sculpt runtime behind a `build_sculpt_iso.sh --split` flag is the
   only remaining sub-item (pure packaging of the same, now-verified wiring) and
   is left out since the fused `qr_diag` is the recommended default.
6. [done] depot recipes: `recipes/api/qr_gfx`, `recipes/api/diag_model`,
   `recipes/src/qr_diag`, `recipes/src/qr_view` (content.mk + used_apis + hash).
   Verified with `tool/depot/create genodelabs/src/{qr_diag,qr_view}
   UPDATE_VERSIONS=1` -- archives extract with the expected content and resolve
   the base/os/qr_gfx/diag_model apis.

Remaining: step 5 only.  It needs a `diag_provider` component (qr_diag's
retrieval+trigger half emitting the payload as a Report instead of rendering),
a `report_rom`-glued runtime sub-tree (diag_provider -> content -> qr_view, with
qr_view's focus report wired to gui_focus), and a `build_sculpt_iso.sh --split`
flag -- text payloads only (binary mode stays internal to the fused qr_diag).
It is purely demonstrative: the fused `qr_diag` is the recommended default and
`qr_view` already proves the renderer is reusable as a standalone component.

Note discovered during step 4: in this Genode `Attached_rom_dataspace::xml()`
returned `<empty/>` for the config/content ROMs; the `.node()` API works.  Use
`.node()` (+ attributes) in new code -- `qr_view` reads its payload from a
`text` attribute accordingly.

## Invariants preserved
Default Sculpt image = fused `qr_diag`; `apply_qr_diag_overlay.sh` wiring, mailto
config, overlay-domain placement, and modal-focus ESC unchanged — only the
*internal* code moves into libs.
