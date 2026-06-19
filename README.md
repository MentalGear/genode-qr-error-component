# qr_diag — Sculpt Offline Diagnostic QR

`qr_diag` is a Genode 26.05 component that displays a QR code on screen when
a runtime child fails. A user photographs it with a phone to submit diagnostic
data — no keyboard, pointer, or network required on the failing machine.

It reads only reports that Sculpt already publishes (init state, PCI topology,
USB devices, log tail), packs them into a compact binary bundle, and renders
the QR via a direct `Gui::Connection` (no menu_view, no zlib).

## Repository layout

```
include/
  qr_gfx/overlay.h      public API of the reusable QR-overlay library
  diag_model/model.h    header-only Sculpt diagnostic parsing/formatting
lib/mk/
  qr_gfx.mk             builds the qr_gfx static library
src/
  lib/qr_gfx/           reusable QR encode + on-screen overlay (base-only, no libc)
    overlay.cc          encode + layout/paint + [x]/Esc input + modal-focus report
    qrcodegen.{c,h}     Nayuki's MIT-licensed QR encoder (vendored, pinned)
    default.tff         bitmap font linked as a binary blob
    assert.h / stdlib.h / string.h   libc-stub headers for qrcodegen.c
  app/qr_diag/          fused diagnostic component (LIBS = base qr_gfx)
    main.cc             owns ROMs + timer + trigger/dismiss; uses qr_gfx + diag_model
    target.mk
  app/qr_view/          generic QR component: config text="..." → qr_gfx overlay
  app/diag_provider/    decoupled: emits qr_view config Report (no rendering)
    main.cc
    target.mk
  server/log_buf/       companion LOG server; buffers recent output as a Report/ROM
    main.cc
    target.mk
sculpt/
  qr_diag-pc.sculpt     Sculpt 26 PC ingredient file (extends default-pc.sculpt)
run/
  sculpt_qr.run         Full Sculpt 26 OS image with qr_diag auto-loaded (→ CI ISO, manually triggered)
  qr_diag_demo.run      Standalone demo: motif WM + 3 canned failures + mailto QR (→ CI ISO)
  qr_diag.run           interactive demo (run_genode_until forever)
  qr_diag_screenshot.run  mailto mode + log_buf; good for visual screenshots
  qr_diag_hw.run        hardware ISO: real ACPI → pci_decode → qr_diag
  qr_diag_ac1.run       AC-1: healthy state → no QR rendered
  qr_diag_ac4.run       AC-4: version_cap=1 → graceful warning, no crash
  qr_diag_ac5.run       AC-5: 10 inject/recover cycles → all render correctly
  qr_diag_ac6.run       AC-6: log_buf feeds log tail into QR (fmt v3)
  qr_view_ac1.run       generic qr_view renders config text="..." as a QR
  qr_split_ac1.run      decoupled diag_provider → report_rom → qr_view renders QR
DEBUGGING_NOTES.md      Root causes found during 26.05 bring-up + reusable idioms
PRD.md                  Full product requirements and wire-format specification
REFACTOR_PLAN.md        Module split (qr_gfx lib + diag_model header + qr_view)
recipes/                Depot recipes: api/{qr_gfx,diag_model}, src/{qr_diag,qr_view,diag_provider}
build.Dockerfile        Reproduces the CI build environment
build_sculpt_iso.sh     Local Sculpt-image builder (--usb-hid for the sticky-usb_hid variant)
apply_usb_hid_overlay.sh   Patches a Genode tree for sticky usb_hid (one main.cc edit)
apply_qr_diag_overlay.sh   Deploys qr_diag always-on/storage-free (patches option/sculpt)
rebuild_sculpt_manager_depot.sh  Rebuilds the patched sculpt_manager depot binary
qemu_smoke_test.sh      Headless QEMU functional smoke (asserts usb_hid binds a HID device)
```

## Components

The renderer is factored into a reusable library + thin components (see
[`REFACTOR_PLAN.md`](REFACTOR_PLAN.md)); each has its own README with a
screenshot:

| Component | Role | Docs |
|---|---|---|
| **qr_gfx** (lib) | generic QR encode + on-screen overlay (`[x]`/Esc, modal focus) | [src/lib/qr_gfx](src/lib/qr_gfx/README.md) |
| **qr_diag** (app) | fused Sculpt diagnostic: watch reports → trigger → render | [src/app/qr_diag](src/app/qr_diag/README.md) |
| **qr_view** (app) | generic: render config `text="…"` as a QR | [src/app/qr_view](src/app/qr_view/README.md) |
| **diag_provider** (app) | decoupled: emit the `qr_view` config as a Report (no rendering) | [src/app/diag_provider](src/app/diag_provider/README.md) |
| **diag_model** (header) | parse Sculpt reports → payload (failures, `mailto:`, binary bundle) | [include/diag_model/model.h](include/diag_model/model.h) |

## Prerequisites

| Requirement | Version |
|---|---|
| Genode sources | 26.05 (`git clone --branch 26.05 https://codeberg.org/genodelabs/genode.git`) |
| Genode toolchain | 25.05 (download from `https://genode.org/files/toolchain-25.05.tar.xz`, extract to `/usr/local`) |
| QEMU | 8.x (`qemu-system-x86_64`) |
| Build host | Linux x86\_64 |

The component targets `KERNEL=hw BOARD=pc` (base-hw on x86\_64 PC). The
toolchain and Genode sources are the only non-distro dependencies; everything
else is in-tree.

## Install into a Genode world repo

```sh
# clone this repo next to a checked-out Genode 26.05 tree
git clone <this-repo> qr_diag

cp -r qr_diag/src/app    ~/genode/repos/world/src/
cp -r qr_diag/src/server ~/genode/repos/world/src/
cp -r qr_diag/src/lib    ~/genode/repos/world/src/   # qr_gfx library
cp -r qr_diag/include/.  ~/genode/repos/world/include/
cp    qr_diag/lib/mk/*.mk ~/genode/repos/world/lib/mk/
cp    qr_diag/run/*.run  ~/genode/repos/world/run/
```

Then enable `repos/world` in your build config (if not already):

```
# build/x86_64/etc/build.conf
REPOSITORIES += $(GENODE_DIR)/repos/world
```

## Build

```sh
# compile only (fastest feedback on API breakage)
make -C build/x86_64 app/qr_diag server/log_buf KERNEL=hw BOARD=pc
```

## Run the acceptance tests

Each AC script boots under QEMU and exits 0 on the expected log line,
non-zero on timeout — compatible with `tool/autopilot`.

```sh
make -C build/x86_64 run/qr_diag_ac1 KERNEL=hw BOARD=pc   # healthy → no QR
make -C build/x86_64 run/qr_diag_ac4 KERNEL=hw BOARD=pc   # version_cap=1 → graceful warning
make -C build/x86_64 run/qr_diag_ac5 KERNEL=hw BOARD=pc   # 10 inject/recover cycles
make -C build/x86_64 run/qr_diag_ac6 KERNEL=hw BOARD=pc   # log_buf → log tail in QR
```

Run all four via autopilot:

```sh
tool/autopilot -t x86_64-pc-hw \
  -r qr_diag_ac1 -r qr_diag_ac4 -r qr_diag_ac5 -r qr_diag_ac6
```

## CI pipelines

The split is by cost: the **cheap correctness gate runs on every push**; the
**expensive full-OS image builds are on demand only** (they download ~300 MB of
Sculpt depot packages and take ~60–90 min, so running them per-push would be
wasteful).

| Pipeline / job | Trigger | What it builds | Artifact |
|---|---|---|---|
| **build-and-test** (job 1) | **Every push** to `main` / `claude/**`, every PR | Compile (lib + 3 apps + server) + the QEMU AC tests — `qr_diag` ×4 (`ac1/ac4/ac5/ac6`), `qr_view`, decoupled `qr_split` — + the standalone demo ISO | `qr_diag_demo-iso` (30 days) |
| **build-and-test → sculpt-image** (job 2) | **On demand** (`workflow_dispatch`, input `build_sculpt_image=true`) | Full Sculpt 26 OS ISO with `qr_diag` auto-loaded | `sculpt-qr-iso` (30 days) |
| **sculpt-usb-hid** | **On demand** (`workflow_dispatch`) | Sculpt 26 OS ISO with **sticky `usb_hid`** (Apple Magic Keyboard/Trackpad keep working across unplug/replug), then a functional QEMU smoke test | `sculpt-usbhid-iso` (30 days) |

Rationale: compiles + headless QEMU AC tests are a few minutes total and gate
correctness, so they run on every push. The two full-Sculpt builds are heavy and
produce flashable ISOs you only need occasionally, so they are triggered from the
**Actions → Run workflow** button (the `sculpt-usb-hid` push trigger was removed).

### Triggering the standalone demo ISO (automatic)

Every push to `main` or a `claude/**` branch runs **build-and-test** automatically.
After it finishes:

1. Go to **Actions → Build and test qr_diag → latest run**.
2. Scroll to **Artifacts** at the bottom.
3. Download **qr_diag_demo-iso**.

### Triggering the full Sculpt OS image (manual)

The Sculpt image build is intentionally not run on every push (it downloads
~300 MB of depot packages and takes ~60–90 min).

1. Go to **Actions → Build and test qr_diag**.
2. Click **Run workflow** (top-right of the workflow list).
3. Set **Build Sculpt OS image** to **true**.
4. Click **Run workflow**.
5. Once finished, download **sculpt-qr-iso** from the Artifacts section.

`run/sculpt_qr.run` builds a real **Sculpt 26.05** system image for x86-64 PC
with `qr_diag` deployed **always-on and storage-free**. When any runtime child
exits non-zero or becomes `state="incomplete"`, `qr_diag` renders the QR over the
desktop — no keyboard, pointer, network, **or storage** required at that point.

> **Always-on deployment (`apply_qr_diag_overlay.sh`).** `qr_diag`'s purpose is an
> *offline* diagnostic, so it must run even on a machine with no storage. The
> stock `option: qr_diag` did **not** achieve that: options run through Sculpt's
> depot-deploy subsystem, which only activates once a writable file system
> (`default_fs_rw`) is configured. On a disk-less boot that subsystem stalls
> (Leitzentrale *Diagnostics*: `depot requires default_fs_rw`), so `qr_diag` —
> like every deploy option — never started, and the QR never appeared (verified
> in QEMU). The overlay instead adds `qr_diag` as a child of the **base runtime**
> (`repos/gems/sculpt/option/sculpt`), beside the always-on `gui` and `report`
> children, so it starts at boot, reads the runtime `state` report
> (`report -> state`) and device reports directly from the `report` child, and
> draws through the `gui` child. Its binary comes from the boot image
> (`build: app/qr_diag`) via `+ rom qr_diag | + parent`. (We patch the `gems`
> file directly because the run tool resolves `gems` before `world`, so a
> world-repo override would not take precedence.)

### Proof: the QR triggers

**Standalone demo** — `qr_diag_demo.iso` (canned failures at 5 s, no disk/NIC)
renders the QR; serial: `diag QR ready: mailto bytes=304 modules=61 (fmt v3)`:

![qr_diag rendering the diagnostic QR in QEMU](docs/qr_diag_demo_qr.png)

**On the always-on Sculpt image** — booted disk-less in QEMU, `qr_diag` starts at
boot and stays healthy while everything is fine (no false QR). When a runtime
child genuinely fails (here a child forced to fail), `qr_diag` detects it from
the runtime `state` report and renders the QR **above the leitzentrale**, with a
red **`[x]` dismiss button** (serial: `diag QR ready: mailto bytes=142 …`):

![qr_diag triggering above the leitzentrale, with a dismiss button](docs/qr_diag_sculpt_triggered.png)

The Sculpt deployment encodes the QR as a **`mailto:` link** (`encode_mode=
"mailto"`), so scanning it opens a pre-filled email — no app or server needed.
Decoding the QR above with `zbarimg` yields a valid mailto URL:

```
mailto:support@example.com?subject=Genode+diagnostic+report&body=qr_diag+diagnostic+report%0Auptime%3A+2520+ms%0AFAIL+report_rom+%28exit+-1%29
```

i.e. recipient + subject + a percent-encoded body (*"qr_diag diagnostic report /
uptime: 2520 ms / FAIL report_rom (exit -1)"*). **Change the placeholder
`mailto_to="support@example.com"` in `apply_qr_diag_overlay.sh` to your real
error-collection address.**

Design of the on-screen frame (all in `apply_qr_diag_overlay.sh` + the qr_diag
GUI code):

* **Above the leitzentrale** — a nitpicker policy places qr_diag's GUI session
  in the top-most `overlay` domain (layer 0), so the QR overlays everything,
  including the management UI. It is a *raw* nitpicker overlay (no window
  manager), deliberately: a fail-time diagnostic must still render even if the
  failure stopped the `wm`/leitzentrale from coming up — it only needs nitpicker.
* **Never too large** — fit takes priority over centring. When a screen size is
  available, the QR is sized to ~70% of the smaller usable dimension (capped at
  16 px/module) and centred, so it always fits with margin and is never absurd
  on a big display. Sculpt's *runtime* gui is a `managed: yes` capture that often
  reports an empty panorama to its clients, so when no size is available qr_diag
  falls back to a conservative fixed `module_px` (8) that fits even a small
  screen. (A framebuffer-owning nitpicker — the demo, and typically real
  hardware — does report a size, so there it sizes-to-fit and centres.)
* **Dismissible (`[x]` button or Esc)** — qr_diag draws its own `[x]` button and
  handles the click via its GUI input session. Esc also closes it: while the QR
  is shown qr_diag reports `active="yes"`, and the `gui_focus` policy focuses it
  (below the lock screen, above the leitzentrale) so the key reaches it; when it
  closes it reports `active="no"` and the normal focus is restored, so other apps
  keep Esc when no QR is up. Dismissing keeps that failure set hidden; a
  *different* failure (or the failure clearing and recurring) shows it again.
  After dismissing, the Sculpt desktop returns — note the **`qr diag`** node now
  present in the component graph:

![Sculpt desktop after dismissing the QR; qr_diag runs as a runtime child](docs/qr_diag_dismissed.png)

### Download a pre-built Sculpt+qr_diag ISO

Go to **Actions → Build and test qr_diag** on this repository, click
**Run workflow**, set **Build Sculpt OS image** to `true`, and run. Once
the job finishes, download the **sculpt-qr-iso** artifact (retained 30 days).

### Build the Sculpt image yourself

Requires internet access (downloads ~300 MB of Sculpt depot packages from
`https://depot.genode.org` on the first run; subsequent runs use the cache).

```sh
# one-time depot setup — copies pubkey + download URL into the local depot
mkdir -p ~/genode/depot/genodelabs
cp ~/genode/repos/gems/sculpt/depot/genodelabs/pubkey  ~/genode/depot/genodelabs/
cp ~/genode/repos/gems/sculpt/depot/genodelabs/download ~/genode/depot/genodelabs/

# install sculpt overlay into world repo
cp -r sculpt/. ~/genode/repos/world/sculpt/

# build
make -C build/x86_64 run/sculpt_qr KERNEL=hw BOARD=pc \
     RUN_OPT="--include boot_dir/hw --include image/iso"
# ISO: build/x86_64/var/run/sculpt_qr.iso
```

Boot the ISO — see [Running an ISO in QEMU or UTM](#running-an-iso-in-qemu-or-utm) for full instructions.

```sh
# quick QEMU launch (boots the Sculpt desktop; qr_diag stays dormant until
# storage is configured — see the deployment note above)
qemu-system-x86_64 -m 512 -cdrom build/x86_64/var/run/sculpt_qr.iso \
  -machine q35 -cpu Skylake-Client -serial stdio -no-reboot
```

### Sculpt image with sticky `usb_hid` (iMac 2019 + wired Apple HID)

**Target:** an iMac 2019 with a **wired** Apple Magic Keyboard and/or Magic
Trackpad. Both are standard USB-HID **class-3** devices handled by `hid-apple`
and `hid-magicmouse`, which are already compiled into Sculpt's `usb_hid`. The
only gap in stock Sculpt is lifecycle: it starts `usb_hid` on demand and
**stops it again** when the last HID device disappears.

The **sculpt-usb-hid** pipeline makes `usb_hid` *sticky*: once it has been
started for a HID device it is never stopped again, so the keyboard/trackpad
keep working across unplug/replug. On a machine that boots with a keyboard
attached (every iMac), `usb_hid` comes up within ~1 s of boot and stays up.

Trigger it from **Actions → Build Sculpt OS (sticky usb_hid) → Run workflow**,
or build locally:

```sh
# from a host with internet access (first run downloads toolchain + depot)
./build_sculpt_iso.sh --usb-hid --smoke --out sculpt_usbhid.iso
# ISO: sculpt_usbhid.iso ; --smoke boots it headlessly in QEMU with a USB
# keyboard + pointer and asserts usb_hid binds them.
```

The whole change is **one edit**, applied by `apply_usb_hid_overlay.sh`; the
patched `sculpt_manager` binary is then rebuilt at the version `pkg/sculpt`
pins (overriding the prebuilt depot archive) by `rebuild_sculpt_manager_depot.sh`:

| File | Change | Effect |
|---|---|---|
| `repos/gems/src/app/sculpt_manager/main.cc` (`_handle_usb_devices`) | rewrite the board option to *only enable* `usb_hid` (act on a HID device appearing, never on its removal) | the manager never stops `usb_hid` once started |

> **Why not `board-pc enabled: yes`?** Forcing `usb_hid` to start at boot was
> tried and rejected: it then races ahead of the `usb` host driver, its
> Usb-session is denied, and it stops — and because the board option is already
> `yes`, the manager's natural `no`→`yes` transition never fires to restart it.
> Verified in QEMU (serial): with `enabled: yes`, `usb_hid` is permanently dead
> even with a keyboard attached. The sticky edit avoids the race because
> enablement still happens *after* the bus driver is up.

> The original investigation also proposed a static `label_prefix: usb_hid`
> class-3 policy in `repos/gems/sculpt/usb/default`. Not applied: `sculpt_manager`
> already generates that policy unconditionally and the USB config is
> `managed: yes`, so a static one would be overwritten at runtime.

Two build-environment notes the pipeline encodes (both cost real time to
rediscover): the `tcl` package is required (`tool/check_abi` runs via
`#!/usr/bin/tclsh`), and a headless QEMU boot of base-hw on PC needs
`-cpu Skylake-Client` with a single CPU (the run tool's `board/pc/qemu_args`);
`-cpu qemu64` or `-smp >1` triple-faults the kernel before it prints. The image
is built with `LOG=core` so the smoke test can read `usb_hid` activity from
serial (Sculpt disables serial core-logging by default).

The functional smoke test boots with a USB keyboard + pointer and passes only
when `usb_hid` actually binds a HID input device, e.g. the serial log shows:

```
[init -> runtime -> usb_hid] input: ... USB HID v1.11 Keyboard ...
[init -> runtime -> usb_hid] Connected device: input0 ...
```

![Sculpt OS booted in QEMU with sticky usb_hid](docs/sculpt_usbhid_boot.png)

#### Interactive input verification (QEMU)

Binding is necessary but not sufficient, so the input path was also exercised
*end to end* by injecting real HID events over QEMU's QMP socket (they travel
through the emulated USB device → `usb_hid` → `event_filter` → the Leitzentrale
GUI) and screenshotting the result.

**Mouse — motion and click both drive the GUI.** Moving the USB mouse relocates
the on-screen pointer, and clicking the "Files" tab switches the Leitzentrale
from the component graph to the file-system browser:

| 1. Components view, pointer centred | 2. Pointer moved (top-left) | 3. After clicking "Files" |
|---|---|---|
| ![](docs/input_1_components.png) | ![](docs/input_2_cursor_moved.png) | ![](docs/input_3_files_clicked.png) |

**Keyboard.** The USB keyboard enumerates and binds in `usb_hid` on the same
session as the mouse (serial: `Connected device: ... USB Keyboard`,
`hid-generic ...: input: USB HID v1.11 Keyboard`). Sculpt's bare shell has no
text field that echoes characters, so the keystroke echo is demonstrated with a
small self-contained scenario, [`run/kbd_echo.run`](run/kbd_echo.run), built
into its own ISO: `pc_usb_host` → `usb_hid` → `event_filter` → `nitpicker` →
`terminal` → `test-terminal_echo`. To make the path unambiguous, the `ps2`
driver was removed from the drivers config, so `usb_hid` is the **only** input
source. Typing on the QEMU USB keyboard echoes the characters on screen:

![Keyboard echoed through usb_hid only](docs/input_4_keyboard_echo.png)

```
[init -> drivers -> usb_hid] Connected device: input0 (QEMU QEMU USB Keyboard ...)
[init -> drivers -> usb_hid] hid-generic ...: input: USB HID v1.11 Keyboard ...
[init -> test-terminal_echo] got 1 byte(s)        # one per keystroke
```

(The on-screen `usbhid` is missing its underscore only because the test
chargen's shift mapping wasn't exercised — cosmetic.) This `kbd_echo.run`
scenario is built the same way as the Sculpt image (depot archives + the
toolchain); it isn't part of the shipped Sculpt ISO, it's a focused harness that
proves the `usb_hid` keyboard path end-to-end.

#### Out of scope: the 2011 MacBook internal trackpad (`bcm5974`)

The internal trackpad of a 2011 MacBook uses a proprietary protocol driven by
`drivers/input/mouse/bcm5974.c`, under `CONFIG_MOUSE_BCM5974` → `INPUT_MOUSE`,
which Sculpt disables. This is **not needed for the iMac 2019** (its wired
Magic Trackpad is a HID multitouch device, already handled by `hid-magicmouse`)
and is **not** included here. An earlier attempt compiled `bcm5974.c` in, but a
Kconfig + `source.list` change alone is insufficient: the driver's `module_init`
is never executed (`Initcall __initcall_bcm5974_driver_init6 unknown in initcall
database`). Completing it requires regenerating the dde_linux dependency and
initcall-order metadata against a reference Linux build
(`tool/dde_linux/{list_dependencies,extract_initcall_order}`, the latter needing
`LINUX_KERNEL_DIR`) and validation on real 2011 MacBook hardware (it cannot be
exercised in QEMU). Left as documented future work.

### How qr_diag is wired into Sculpt

`sculpt/option/qr_diag` adds `qr_diag` as a static runtime child. It reads
from Sculpt's existing reports — no new report infrastructure required:

| ROM label requested | Source |
|---|---|
| `state` | runtime monitor → outer `report_rom` (`runtime -> state`) |
| `pci` | `child report` label `platform/devices` (platform driver) |
| `usb_devices` | `child report` label `usb/devices` (USB host driver) |
| Gui | `child gui` (nitpicker) — direct client, cannot be hidden by WM |

---

## CI smoke-test ISO (`iso/qr_diag_demo.iso`)

> **Note**: this ISO has canned failures hard-coded in. The QR always appears
> ~5 s after boot regardless of the hardware or VM configuration. It exists
> to verify that qr_diag renders correctly in CI. It is **not** the hardware
> demo — for that, see [Full Sculpt OS image with qr_diag](#full-sculpt-os-image-with-qr_diag) above.

`iso/qr_diag_demo.iso` is committed to the repo and boots a Sculpt-style
environment — motif WM, three hard-coded failures (USB driver exited, NIC
driver exited, audio driver stuck), two canned PCI USB host controllers, and
two USB devices. The QR window appears centered on screen ~5 s after the
wallpaper loads. Scanning opens a pre-filled `mailto:` draft.

```sh
git clone https://github.com/mentalgear/genode-qr-error-component
cd genode-qr-error-component
# see "Running an ISO in QEMU or UTM" below for full boot instructions
qemu-system-x86_64 -m 512 -cdrom iso/qr_diag_demo.iso -machine q35 -serial stdio -no-reboot
```

**Build the demo ISO yourself:**

```sh
make -C build/x86_64 run/qr_diag_demo KERNEL=hw BOARD=pc \
     RUN_OPT="--include boot_dir/hw --include image/iso"
# ISO lands at: build/x86_64/var/run/qr_diag_demo.iso
```

## Running an ISO in QEMU or UTM

Both ISOs (`qr_diag_demo.iso` and `sculpt_qr.iso`) are plain x86-64 hybrid
ISOs with a GRUB bootloader. Any x86-64 VM will boot them.

### QEMU (Linux, macOS, Windows)

```sh
# Linux / macOS with Homebrew qemu
qemu-system-x86_64 \
  -m 512 \
  -cdrom path/to/qr_diag_demo.iso \
  -machine q35 \
  -serial stdio \
  -no-reboot
```

The QR window appears in the QEMU display after ~5 s for the **demo ISO**
(`qr_diag_demo.iso`), which injects canned failures and needs no NIC, disk, or
other configuration — this is the reliable way to see the QR under QEMU/UTM:

```sh
qemu-system-x86_64 -m 512 -cdrom qr_diag_demo.iso \
  -machine q35 -cpu Skylake-Client -vga std -serial stdio -no-reboot
# QR appears after ~5 s; serial prints: "diag QR ready: mailto bytes=... (fmt v3)"
```

> **On the full Sculpt ISO**, `qr_diag` runs **always-on and storage-free**
> (deployed into the base runtime by `apply_qr_diag_overlay.sh`; see the
> deployment note above), so it starts at boot with no disk attached. It shows
> the QR only when a runtime child actually fails. Note that a `virtio-net-pci`
> NIC does **not** trigger it — Sculpt starts no NIC driver until you configure
> networking, so nothing fails. A genuine failure is needed: an unsupported
> device whose driver crashes, a component that exits non-zero, or resource
> exhaustion. (The depot-incomplete you see on a disk-less boot is *not* a
> failure — it is an un-configured child the manager infers, not a crashed one,
> so `qr_diag` correctly ignores it.)

### UTM (macOS)

UTM wraps QEMU with a macOS-native UI. Use **Emulate** mode (not
Virtualize — the ISO targets x86-64, not Apple Silicon).

The ISO supports both BIOS and UEFI boot, so UTM works in its default
UEFI (OVMF) mode without any firmware changes.

1. Open UTM → **Create a New Virtual Machine** → **Emulate**.
2. Select **Other** as the operating system (no preset needed).
3. Boot ISO: click **Browse** and choose `qr_diag_demo.iso`
   (or `sculpt_qr.iso`).
4. Architecture: **x86\_64**. Machine: **Standard PC (Q35)**.
   RAM: **512 MB** is enough. Leave firmware at the default (UEFI).
5. Skip the disk image step — the ISO is self-contained and read-only.
6. **Save**, then **Play**. GRUB loads from the EFI partition, boots
   Genode, and the QR window appears automatically.

> **Alternative — use QEMU from Homebrew:**
> ```sh
> brew install qemu
> qemu-system-x86_64 -m 512 -cdrom iso/qr_diag_demo.iso \
>   -machine q35 -serial stdio -no-reboot
> ```

> **Tip — seeing the QR under UTM:** boot `qr_diag_demo.iso` — the QR appears
> automatically after ~5 s, no device setup needed. On the full `sculpt_qr.iso`,
> `qr_diag` runs always-on (boots fine disk-less) but only shows the QR on a real
> component failure — a healthy boot shows the normal Sculpt desktop.

### Write to a USB stick (real hardware)

```sh
# Linux
sudo dd if=qr_diag_demo.iso of=/dev/sdX bs=1M status=progress && sync

# macOS
sudo dd if=qr_diag_demo.iso of=/dev/rdiskN bs=1m && sync
```

Replace `/dev/sdX` / `/dev/rdiskN` with your USB device (check `lsblk` /
`diskutil list`). Boot the target machine from USB; no installation — the
OS runs entirely from the stick.

## Build a QEMU test image

`qr_diag_screenshot.run` boots with canned failures (two child crashes + a USB
device + log output) using mailto mode so the QR decodes to a pre-filled mail
draft. It exits as soon as `diag QR ready` appears in the serial log.

```sh
# run directly under QEMU (opens a display window)
make -C build/x86_64 run/qr_diag_screenshot KERNEL=hw BOARD=pc

# or build the ISO and boot it yourself
make -C build/x86_64 run/qr_diag_screenshot KERNEL=hw BOARD=pc \
     RUN_OPT="--include boot_dir/hw --include image/iso"
# ISO lands at build/x86_64/var/run/qr_diag_screenshot.iso
qemu-system-x86_64 -m 512 -cdrom build/x86_64/var/run/qr_diag_screenshot.iso \
  -serial stdio -no-reboot
```

For the hardware-topology test (real ACPI + pci_decode enumeration):

```sh
make -C build/x86_64 run/qr_diag_hw KERNEL=hw BOARD=pc \
     RUN_OPT="--include boot_dir/hw --include image/iso"
# burn build/x86_64/var/run/qr_diag_hw.iso to a USB stick or boot via IPMI
```

## Integrate into Sculpt OS

Sculpt exposes its existing reports as parent services. Wire `qr_diag` into
the runtime by placing it in your Sculpt runtime config alongside the
subsystems it monitors:

```xml
<start name="qr_diag" caps="200" ram="8M">
  <config version_cap="12" ecc="Q" debounce_ms="750"
          report_log="yes"/>
  <route>
    <!-- state, pci, usb_devices are already published by Sculpt's init -->
    <service name="ROM" label="state">
      <child name="report_rom"/> </service>
    <service name="ROM" label="pci">
      <child name="report_rom"/> </service>
    <service name="ROM" label="usb_devices">
      <child name="report_rom"/> </service>
    <!-- optional: log tail from log_buf companion server -->
    <service name="ROM" label="log">
      <child name="report_rom"/> </service>
    <service name="Gui">   <child name="wm"/>    </service>
    <service name="Timer"> <child name="timer"/> </service>
    <any-service> <parent/> <any-child/> </any-service>
  </route>
</start>
```

`qr_diag` raises a window automatically when a child exits non-zero or enters
`state="incomplete"`. It requires no user interaction on the failing machine.

### mailto mode (recommended for field deployment)

Set `encode_mode="mailto"` and `mailto_to="your@support.addr"` to encode the
diagnostic bundle as a `mailto:` URL. Scanning with an iOS or Android camera
opens the pre-filled mail draft directly. Needs `version_cap="25" ecc="L"` to
fit the longer URL payload.

```xml
<config encode_mode="mailto" mailto_to="support@example.com"
        version_cap="25" ecc="L" debounce_ms="500"
        report_log="yes"/>
```

### log_buf companion server

`log_buf` provides a LOG session that buffers the last 4 KB of output and
publishes it as a `<log>` Report/ROM. Route children whose log you want
included in the QR through it:

```xml
<start name="log_buf" caps="200" ram="4M">
  <provides> <service name="LOG"/> </provides>
  <route>
    <service name="Report"> <child name="report_rom"/> </service>
    <any-service> <parent/> <any-child/> </any-service>
  </route>
</start>
```

Then route the relevant child's LOG to `log_buf` and add the report_rom
policy `label="qr_diag -> log" report="log_buf -> log"`.

## Config reference

| Attribute | Default | Description |
|---|---|---|
| `version_cap` | `12` | Maximum QR version (1–25). Higher = larger symbol. `12` fits a screen scan at scale 6. |
| `ecc` | `Q` | Error correction: `L` / `M` / `Q` / `H`. `Q` is the standard choice; use `L` for mailto mode. |
| `module_px` | `6` | Pixels per QR module. |
| `quiet` | `4` | Quiet-zone width in modules (spec minimum is 4). |
| `debounce_ms` | `750` | Wait after first failure signal before rendering, to let a cascade settle. |
| `encode_mode` | `binary` | `binary` (compact wire format) or `mailto` (URL that opens mail app). |
| `mailto_to` | _(empty)_ | Recipient address for mailto mode. iOS Camera requires this to open Mail. |
| `report_log` | `no` | Opt in to opening the `log` ROM from log_buf. Session is never opened unless set. |
| `report_build_info` | `no` | Opt in to reading a `build_info` ROM for the build version field. |

## Wire format (binary mode, fmt v3)

```
[magic=0x51] [version=0x03]
[TAG_UPTIME=0x02] [u32 uptime_ms]
[TAG_BUILD=0x01] [u8 len] [bytes]   (if report_build_info + routed)
[TAG_FAIL=0x03]  [u8 len] [name] [u16 exit_code]  (one per failed child)
[TAG_PCI_USB=0x04] [u16 vendor_id] [u16 device_id]  (USB host controllers)
[TAG_USBDEV=0x05] [u16 vendor_id] [u16 product_id] [u8 class]
[TAG_LOG=0x06]   [u8 len] [bytes]   (log tail, ≤255 bytes)
[TAG_TRUNC=0xfe]   (present if bundle was truncated to fit)
[TAG_END=0xff]
```

All multi-byte integers are little-endian.
