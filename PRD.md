# Sculpt Offline Diagnostic QR (`qr_diag`)
## Product Requirements & Technical Specification

| | |
|---|---|
| **Status** | Draft v0.1 (proposal) |
| **Target platform** | Sculpt OS / Genode (26.04 line) |
| **Component** | `app/qr_diag` |
| **Related docs** | `main.cc`, `README.md`, `REVIEW.md`, `qr_diag.run`, `build.Dockerfile` |
| **Author / reviewers** | _TBD_ |

---

## 1. Summary

`qr_diag` is a small Genode component that captures a compact diagnostic
bundle from Sculpt's existing system reports, compresses it, and renders it as
an on-screen QR code so a user can submit it by photographing the screen with a
phone. It exists to make a Sculpt machine debuggable **when its keyboard,
pointer, and network are all non-functional** — a state in which every
conventional log-extraction path is unavailable but the display still works.

It consumes only reports that Sculpt already publishes (no driver
instrumentation), fires automatically when a runtime component fails, and
requires no user input on the failing machine.

## 2. Background & motivation

Field experience on Apple Intel hardware surfaced the gap. On a 2011 MacBook
Pro the internal trackpad (Broadcom `bcm5974`) has no Genode driver and the
keyboard depends on the internal EHCI bus enumerating; on a 2019 iMac even
wired USB HID failed to register, pointing at a USB host-controller driver that
did not start. In each case the operator could see a Leitzentrale error but had
no way to get logs off the machine: no keyboard to navigate, no pointer to
click, no network to upload.

The display is the one channel that survives. A QR code turns it into an
offline egress path, and the phone that photographs it supplies the
connectivity the failing machine lacks. The diagnostic data needed already
exists as ROM reports — the missing piece is a component that assembles,
encodes, and shows it without depending on the very subsystems that have
failed.

## 3. Goals / Non-goals

**Goals**
- Extract enough structured diagnostic state to triage common driver/startup
  failures, with zero working input or network on the target.
- Trigger automatically on component failure; render a stable, scannable code.
- Keep the payload within a single screen-scannable QR for the common case.
- Provide a clean submission path via the user's phone.

**Non-goals**
- Replacing full log capture or a kernel crash dump.
- Working as part of a full Sculpt desktop image; `qr_diag` targets a focused
  diagnostic scenario rather than the full desktop.
- Driving or emulating unsupported hardware (e.g. the `bcm5974` trackpad).
- Any form of remote/automatic telemetry — submission is user-initiated.

## 4. Users & use cases

1. **Stranded operator** — boots Sculpt on unfamiliar hardware; input/network
   dead. Sees a QR appear on failure, photographs it, and is taken to a
   pre-filled bug report on their phone.
2. **Support engineer** — receives the decoded bundle; immediately sees which
   component failed, its exit code, whether the relevant controller was found
   on PCI, and whether the expected USB device enumerated.
3. **Upstream maintainer** — gets a build-pinned, schema-versioned bundle that
   maps unambiguously to a Sculpt image and driver set.

## 5. Functional requirements

Requirement language follows RFC 2119 (MUST / SHOULD / MAY).

| ID | Requirement |
|----|-------------|
| FR-1 | The component MUST consume existing reports only: runtime `state`, platform `pci` (PCI devices), and usb_host `usb_devices`. It MUST NOT require driver modifications. |
| FR-2 | It MUST treat the build/version report (`build_info`) as **optional** and start successfully when that route is unresolved. |
| FR-3 | It MUST render a QR **only** when at least one runtime child is in a failed (`exited` ≠ 0) or stuck (`state="incomplete"`) condition. A healthy system MUST display nothing. |
| FR-4 | On failure it MUST **debounce** (configurable settle window) before rendering, so a cascade renders once, and MUST NOT re-render while the failure signature is unchanged. |
| FR-5 | It MUST capture all failed/stuck children up to a payload-bounded cap, not only the first. |
| FR-6 | The bundle MUST begin with an envelope `{magic, format_version, dictionary_version}` and MUST include a uptime field for log correlation. |
| FR-7 | The bundle MUST be packed as compact binary (numeric IDs as integers, not text), then compressed (raw DEFLATE + preset dictionary). |
| FR-8 | When the payload does not fit the configured QR version, it MUST degrade gracefully: re-pack a minimal bundle (envelope + failures only), and only if that still does not fit, surface a clear log warning and defer to a multi-symbol path (FR-11). |
| FR-9 | It MUST render with a quiet zone ≥ 4 modules and integer module scaling, suitable for capture from a backlit display. |
| FR-10 | On-screen text MUST be limited to a brief, fixed instruction — e.g. "An error occurred. Scan this code so it can be forwarded to and resolved by the team." — that does not compete with the QR for screen space. The diagnostic contents MUST NOT be shown on-screen; any disclosure of contents happens on the phone submission page. |
| FR-11 | It SHOULD support a multi-symbol fallback (QR Structured Append, or an animated/fountain stream) for payloads exceeding one symbol. |
| FR-12 | It SHOULD support two output encodings: (A) raw compressed bytes in QR byte mode for a custom scanner; (B) base45-encoded payload embedded in a configurable `https://…/#<payload>` URL for the stock-camera→browser relay. It MUST NOT use base64. |
| FR-13 | All operational parameters (QR version cap, ECC level, module scale, quiet zone, debounce window, relay URL template) MUST be `<config>` attributes, tunable without rebuilding. |

## 6. Non-functional requirements

| ID | Requirement |
|----|-------------|
| NFR-1 | The component MUST remain functional with no keyboard, pointer, or network on the target. |
| NFR-2 | It MUST survive repeated failure events without crashing (no resource leak, no re-construction assertion). |
| NFR-3 | Default QR parameters MUST yield a symbol scannable by a typical phone camera from a glowing display (target ≤ version 12 at ECC Q for the common payload). |
| NFR-4 | The component MUST be memory-bounded and use fixed-size scratch buffers; no unbounded allocation per event. |
| NFR-5 | Third-party code MUST be version-pinned with a recorded hash and its license carried (qrcodegen, MIT). |

## 7. Architecture & data flow

`qr_diag` is a single native Genode component. It opens ROM sessions for the
diagnostic reports (routed in via a `report_rom` relay in production, or a
`dynamic_rom` in the test scenario), a `Timer` session for debouncing, and a
`Gui` session for output.

```
 state ─┐
 pci   ─┼─► [parse Xml_node] ─► [binary pack + envelope] ─► [raw DEFLATE + dict]
 usb   ─┘                                                          │
                                                                   ▼
            [GUI framebuffer render] ◄── [QR encode (byte mode)] ◄─┘
                    ▲                                              │
            (debounced, fail-gated)                    (capacity fail → minimal
                                                        re-pack → multi-symbol)
```

**Trigger model.** A signal handler on the `state` ROM evaluates the report on
every update. If no child is failed/stuck, it returns (FR-3). Otherwise it
computes a cheap signature of the failure set; if unchanged it returns (FR-4);
if changed it arms a one-shot timer. The timer handler performs the actual
pack/compress/encode/render, re-checking that the failure still holds after the
settle window.

This makes the failure itself the trigger — no input, no polling loop, no
network — which is the core property NFR-1 requires.

## 8. Data / wire-format specification

### 8.1 Envelope
`{ magic = 0x51 ('Q'), format_version = 1, dictionary_version = 1 }`. A decoder
MUST reject mismatched `format_version`, and MUST use the dictionary identified
by `dictionary_version` (the preset DEFLATE dictionary is part of the wire
contract).

### 8.2 Field encoding (tag–value)
| Tag | Name | Payload |
|-----|------|---------|
| 0x02 | UPTIME | u32 milliseconds |
| 0x01 | BUILD | length-prefixed string (≤255) |
| 0x03 | FAIL | length-prefixed name + u16 exit code |
| 0x04 | PCI_USB | u16 vendor_id, u16 device_id |
| 0x05 | USBDEV | u16 vendor_id, u16 product_id, u8 class |
| 0xFE | TRUNC | (no payload) — bundle was truncated to fit |
| 0xFF | END | terminator |

Integers are little-endian. Strings are length-prefixed and clamped to 255
bytes; the packer reserves field space atomically so a truncated write never
desyncs the length prefix from the bytes written.

### 8.3 Compression
Raw DEFLATE (`windowBits = -15`, no zlib header / Adler-32 — QR carries its own
Reed–Solomon EC) with a preset dictionary of residual high-frequency tokens.
The dictionary is versioned (§8.1) and SHOULD be derived from real packed
samples.

### 8.4 QR parameters
Byte mode; ECC level configurable (default Q) for robustness to display
capture; version range `[1, version_cap]` with `version_cap` configurable
(default 12, compile-time ceiling 15 sizing the buffers). The encoder is
authoritative on capacity; there is no hand-computed size guess.

### 8.5 Output encodings (FR-12)
- **A — raw byte mode:** the DEFLATE stream is QR-encoded directly. Maximum
  density (~8 bits/byte); requires a scanner that returns raw bytes.
- **B — URL relay:** the DEFLATE stream is base45-encoded (RFC 9285) and placed
  in the fragment of a configurable URL, then QR-encoded as text in alphanumeric
  mode (~8.25 bits/byte). The phone opens the URL; client-side script reads the
  fragment and POSTs the report with user consent. base64 is prohibited (it
  inflates 33 % and forces byte mode regardless).

## 9. Configuration interface

```
<config version_cap="12" module_px="6" quiet="4" ecc="Q"
        debounce_ms="750"
        relay_url="https://example.org/diag/#" />
```

All attributes are optional with the defaults shown. `version_cap` is clamped
to ≥ 1 and to the compile-time ceiling.

## 10. Failure handling & edge cases

- **Payload overflow:** minimal re-pack, then multi-symbol fallback (FR-8/11).
- **Missing/empty ROM at cold start:** tolerate absent optional ROMs (FR-2);
  treat an empty mandatory report as "no data" rather than aborting.
- **Failure recovers during debounce:** render is skipped.
- **Display area change:** the framebuffer buffer/dataspace is re-allocated only
  when the pixel area changes, with prior allocation released first (no
  re-construction assertion — NFR-2).
- **Misconfiguration** (e.g. `version_cap=0`): clamped to a safe minimum.

## 11. Security & privacy

The bundle is a hardware/software fingerprint (USB/PCI IDs + build string). It
contains no secrets, but it is opaque to the operator, so:
- On-screen text is limited to a brief instruction (FR-10); disclosure of the
  bundle contents happens on the phone submission page, not on the display.
- Submission MUST be user-initiated; the relay endpoint MUST be configurable
  (no hard-coded vendor endpoint) and SHOULD present contents before POST.
- Placing the payload in the URL **fragment** keeps it out of server request
  logs by default; client script forwards it explicitly.
- Vendored `qrcodegen` MUST be pinned with hash + license (NFR-5); `zlib` is a
  managed Genode libport.

## 12. Testing & acceptance

**Test harness.** `qr_diag.run` boots the component under QEMU with a
`dynamic_rom` feeding canned `state` / `pci` / `usb_devices` reports: healthy
for ~3 s, then a simulated `usb_hid` exit + `usb_host` stall. This exercises the
full pipeline without broken hardware.

**Emulation.** Build a bootable ISO on Linux (see `build.Dockerfile`), run on
macOS with `qemu-system-x86_64 … -vga std -serial mux:stdio`. Use `KERNEL=hw`
with `-accel hvf` on Intel Macs (NOVA under HVF fails on nested virtualization;
use `-accel tcg` if NOVA is required).

**Acceptance criteria**
- AC-1: Healthy canned state → no QR rendered (FR-3).
- AC-2: Injected failure → exactly one stable QR within debounce + render
  budget (FR-3/4).
- AC-3: Decoding the QR yields a bundle whose envelope, failure name/code, and
  device IDs match the canned input (§8).
- AC-4: Oversized injected payload → minimal re-pack succeeds, or a clear
  warning is logged (FR-8).
- AC-5: Repeated inject/recover cycles → no crash, no leak across ≥ 100 events
  (NFR-2).

## 13. Dependencies

- Genode 26.04 line; kernel `hw` (recommended for QEMU) or `nova`.
- `zlib` libport (1.3.2, in-tree).
- Nayuki `qrcodegen` (C, MIT) — vendored, pinned.
- Reports enabled upstream: usb_host `report devices="yes"`, platform devices
  report (default), runtime init `<report>` with child states.
- For Encoding B: a base45 implementation and a receiving web endpoint.

## 14. Milestones

1. **M1 — MVP:** FR-1..FR-10, NFR-1..NFR-5; Encoding A; canned-report test
   passing (AC-1..AC-5).
2. **M2 — Diagnostic depth:** log-to-ROM ring buffer feeding a log-tail field
   (highest triage value); verify PCI class encoding against the real platform
   report.
3. **M3 — Submission UX:** Encoding B (base45 + URL relay) and the phone-side
   form; on-screen human-readable summary (glyph rendering).
4. **M4 — Scale:** multi-symbol fallback (Structured Append / animated stream).
5. **M5 — Upstream:** config-surface finalization, endpoint de-hardcoding,
   `run/` regression scenario, contribution.

## 15. Open questions & risks

- **PCI report schema (unverified):** the USB-controller match assumes the
  platform report exposes class/subclass (or a packed 24-bit class). This must
  be confirmed against a real build; the parser currently handles both
  defensively.
- **GUI API churn:** the framebuffer/view command sequence is the most
  release-sensitive code and must track the current GUI session API (diff
  against `repos/os/run/demo.run`).
- **Log capture gap:** LOG is a write service, not a readable ROM. The
  highest-value diagnostic field (the driver's own error line) depends on
  routing LOG into a log-to-ROM ring buffer (M2).
- **Component naming:** GUI server / boot-framebuffer driver names vary across
  releases and must be pinned per checkout.
- **Not yet built:** the implementation is statically reviewed but has not been
  compiled or booted against the Genode toolchain.

## 16. Glossary

- **Sculpt OS** — Genode-based, component-oriented operating system.
- **Leitzentrale** — Sculpt's on-screen control/administration GUI.
- **ROM report** — Genode mechanism by which a component publishes state as a
  ROM module readable by others.
- **DDE-Linux** — Genode's environment for running ported Linux driver code.
- **base45** — RFC 9285 binary-to-text encoding suited to QR alphanumeric mode.
- **Structured Append** — QR feature splitting one message across up to 16
  symbols.
