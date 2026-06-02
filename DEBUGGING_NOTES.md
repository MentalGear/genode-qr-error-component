# qr_diag — Debugging Notes & Genode 26.05 References

This document captures the root causes found while bringing `qr_diag` up on
Genode 26.05, the canonical source references that explain them, and the
reusable debugging methodology. Keep it next to the code so the next person
(or the next migration) does not have to rediscover these.

## The three root causes (in the order the boot actually blocked)

### 1. dynamic_rom infinite re-emit loop → starved all later ROM sessions
- **Symptom:** Boot reached `qr_diag: D3 before pci_rom` and stopped; with
  `verbose="yes"` on dynamic_rom the log showed `pci: change` repeating
  endlessly.
- **Cause:** A `<rom>` whose step list is pure `<inline>` (no trailing
  `<sleep>`) loops forever. `_execute_steps_until_sleep()` advances with
  `idx = (idx + 1) % num_sub_nodes` and only parks on an `EXEC_BLOCK`, which is
  produced **only** by a `<sleep>` step. The spinning loop pinned dynamic_rom's
  entrypoint, so every later ROM-session request (pci, usb_devices, build_info)
  blocked indefinitely.
- **Canonical ref:** `repos/os/src/server/dynamic_rom/main.cc:120-146`.
- **Fix:** terminate every static `<rom>` sequence with a long `<sleep>`.

### 2. `Attached_rom_dataspace::xml()` returns `<empty/>` on the 26.05 default ROM format
- **Symptom:** `state valid=1 size=4096 xml.type=empty`, first bytes `state\n…`
  (no `<`). `_handle_state` saw `n=0` failures → never rendered.
- **Cause:** Genode 26.05 introduced a syntax-agnostic `Node` layer with two
  back-ends: XML and the new "HID" textual format. `Generator::generate()`
  selects the format from a global flag `generate_xml`, which defaults to
  **false** in normal components (so producers like dynamic_rom emit HID) and is
  **true** only in core. `xml()` parses XML text and silently degrades to
  `<empty/>` on HID content; `node()` auto-detects.
- **Canonical refs:**
  - `repos/base/src/lib/base/node.cc:151-161` — `Node` ctor peeks first
    non-whitespace byte: `<` → XML, else → HID.
  - `repos/base/src/lib/ldso/include/config.h:36` — `generate_xml` default
    `false`.
  - `repos/base/src/core/main.cc` — `_generate_xml()` hard-coded `true` (core
    only).
  - Adoption: `.node()` used ~256× vs `.xml()` ~12× across 26.05; e.g.
    `repos/os/src/init/main.cc:49`, `repos/gems/src/app/sculpt_manager/main.cc:94`.
- **Fix:** use `node()`/`Node` everywhere. `Node` is a strict superset of
  `Xml_node` and reads both formats — safe and future-proof.

### 3. "Optional" build_info ROM via try/catch was dead code → latent sleep_forever()
- **Symptom:** `Error: stop because parent denied ROM-session:
  label="build_info"`, then the component stopped (constructor never finished).
- **Cause:** In 26.05 a denied session is **terminal and non-throwing** — the
  framework logs an error and calls `sleep_forever()` *inside* `Connection`
  construction. A `try/catch` around `Attached_rom_dataspace` can therefore
  never catch it; the "optional — absent is fine" comment was a lie that would
  hang any deployment lacking the route.
- **Canonical refs:**
  - `repos/base/src/lib/base/component.cc:200-202` —
    `case Session_error::DENIED: error(...); sleep_forever();`.
  - Correct optional-ROM idiom: config-gated `Constructible::conditional(...)`,
    e.g. `repos/os/src/driver/ps2/x86/main.cc`.
  - Sculpt treats build_info as **mandatory/always-routed**:
    `repos/gems/src/app/sculpt_manager/main.cc:93` (unconditional construct),
    `repos/gems/src/app/sculpt_manager/model/runtime_config.h:321-323`
    (registered `Parent_service`).
- **Fix:** default-off `report_build_info` config opt-in; the session is opened
  only when an integrator opts in and owns the route. Default-off is hang-proof.

## Canonical Genode 26.05 idioms (durable lessons)

| Concern | Pre-26.05 / wrong | 26.05 canonical |
|---|---|---|
| Read ROM/config | `rom.xml()`, `Xml_node` | `rom.node()`, `Node` (auto-detects XML vs HID) |
| Optional ROM | `try { construct } catch(...)` | config-gated `Constructible::conditional()`; integrator owns routing |
| Session denial | assumed to throw | **terminal**: `error()` + `sleep_forever()`, never throws |
| Member-init blocking | — | a session-opening member initializer blocks *before* the constructor body's first `log()` runs |
| Optional sub-node | manual presence checks | `node.with_optional_sub_node("tag", fn)` |
| Non-interactive render | menu_view dialog | direct `Gui::Connection` + `Top_level_view` + `Tff_font`/`Text_painter` (cf. `repos/gems/src/app/osci/main.cc`) |
| Styled/interactive UI | — | `Dialog::Distant_runtime` + menu_view (Sculpt's own panels) |

## Debugging methodology that worked (reusable)

- **Member-init canaries:** when a component hangs before its first log line,
  insert `bool _dN { (log("DN …"), true) };` between member declarations.
  Members initialize in declaration order, so the last "DN" printed pinpoints
  the exact blocking member initializer.
- **Capture serial directly, not via the run tool:** `run_genode_until forever`
  uses Tcl `interact` and does not relay to a redirected file. Run QEMU directly:
  `timeout N qemu-system-x86_64 -display none -m 512 -machine q35 -serial stdio
  -cdrom var/run/qr_diag.iso -cpu Skylake-Client …`.
- **Build requires `KERNEL=hw BOARD=pc`** (the run script's targets — `core`,
  etc. — do not resolve without it).
- **Verify research/sub-agent claims against source.** "try/catch handles
  missing routes" was directly contradicted by `component.cc:200`; reading the
  source caught the conflation of VFS try/catch (really throws) with ROM-session
  denial (hangs).

## Running the tests

Three levels, fastest first. All require `KERNEL=hw BOARD=pc`.

**1. Compile/link only** (catches type and API breakage in seconds):

```
make -C build/x86_64 app/qr_diag KERNEL=hw BOARD=pc
```

**2. Acceptance tests** (dedicated run scripts that boot under QEMU and exit
the moment the success line matches — the canonical Genode integration-test
idiom described in the Foundations 26.05 §"System integration and automated
testing"):

```
make -C build/x86_64 run/qr_diag_ac1 KERNEL=hw BOARD=pc   # healthy → no QR
make -C build/x86_64 run/qr_diag_ac4 KERNEL=hw BOARD=pc   # version_cap=1 graceful
make -C build/x86_64 run/qr_diag_ac5 KERNEL=hw BOARD=pc   # 10-cycle inject/recover
make -C build/x86_64 run/qr_diag_ac6 KERNEL=hw BOARD=pc   # log_buf → log tail in QR (fmt v3)
```

Each script uses a bounded `run_genode_until {pattern} timeout` and exits with
`0` on success or a non-zero code on timeout, making them directly usable with
the `autopilot` tool:

```
# from the genode tree root:
tool/autopilot -t x86_64-pc-hw -r qr_diag_ac1 -r qr_diag_ac4 -r qr_diag_ac5 -r qr_diag_ac6
# logs: /tmp/autopilot.<user>/x86_64/x86_64.pc.hw.qr_diag_ac<N>.log
```

The committed `qr_diag.run` keeps `run_genode_until forever` for interactive
demoing only. Do **not** use it as a test — `forever` never returns and Tcl
`interact` mode does not relay serial to a redirected file.

**3. Visual verification (screenshot).** The log line only proves the payload
*encoded*; it does not prove pixels reached the framebuffer. To capture the
actual screen, boot the ISO directly under QEMU (note `-cpu Skylake-Client` —
base-hw stalls right after Bender without it) and grab a framebuffer dump over
the QMP monitor once the success line appears:

```
make -C build/x86_64 run/qr_diag KERNEL=hw BOARD=pc \
     RUN_OPT="--include boot_dir/hw --include image/iso"   # build ISO only
qemu-system-x86_64 -cpu Skylake-Client -machine q35 -m 512 \
  -device qemu-xhci -device usb-tablet -cdrom var/run/qr_diag.iso \
  -display none -serial file:/tmp/serial.log \
  -qmp unix:/tmp/qmp.sock,server,nowait -no-reboot
# then over QMP: { "execute": "screendump",
#                  "arguments": { "filename": "shot.png", "format": "png" } }
```

(`/tmp/shot.py` in the session history automates the launch → wait-for-ready →
screendump → teardown sequence.)

> **Display caveat (found via screenshot, not the log).** Routed through `wm`,
> the QR window does **not** appear in the test scenario: Genode's window
> manager needs a **decorator** to composite client windows, and the run script
> includes none. The log says `diag QR ready` regardless, because encoding
> succeeds before the view is shown. Verified visually only when qr_diag's `Gui`
> session is routed **directly to nitpicker** (or, in real Sculpt, when a
> decorator is present in the wm stack). Always screenshot after touching the
> display path — the log line is necessary but not sufficient.

## Verification evidence

- Opt-in + routed: `diag QR ready: failures=2 raw=54 modules=37 (fmt v2)`.
- Default-off + unrouted (the former hang condition): no denial, no hang —
  `failures=2 raw=42 modules=33` (12-byte version field gracefully omitted:
  `TAG_BUILD` + len + `"test-26.05"`).
- Visual: instruction text + 37×37 ECC-Q QR confirmed on the 1280×800
  framebuffer via QMP screendump (direct-nitpicker route).
