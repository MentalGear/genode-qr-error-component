# Sculpt Offline Diagnostic QR (`qr_diag`)
## Product Requirements & Technical Specification

| | |
|---|---|
| **Status** | M3 implemented; builds and boots, QEMU-verified on Genode 26.05; AC-1/AC-4/AC-5/AC-6 automated |
| **Target platform** | Sculpt OS / Genode (26.05 line) |
| **Component** | `app/qr_diag` |
| **Related docs** | `main.cc`, `DEBUGGING_NOTES.md`, `qr_diag.run`, `build.Dockerfile` |
| **Author / reviewers** | _TBD_ |

---

## 1. Summary

`qr_diag` is a small Genode component that captures a compact diagnostic
bundle from Sculpt's existing system reports, packs it as compact binary, and
renders it as an on-screen QR code so a user can submit it by photographing the
screen with a phone. It exists to make a Sculpt machine debuggable **when its
keyboard, pointer, and network are all non-functional** — a state in which every
conventional log-extraction path is unavailable but the display still works.

> **Implementation note (M1, Genode 26.05).** The bundle is encoded **raw**
> (no compression). The earlier design compressed with DEFLATE + a preset
> dictionary; that was dropped because the typical payload (~50–80 bytes)
> already fits a small QR uncompressed, and removing the `zlib` libport keeps
> the component to `LIBS = base` with no libc. A raw byte-mode QR remains
> scannable by an ordinary phone camera. See `DEBUGGING_NOTES.md` for the
> 26.05-specific issues resolved during bring-up (`node()` vs `xml()`,
> dynamic_rom sleep terminators, and the non-throwing session-denial model).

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
| FR-2 | It MUST treat the build/version report (`build_info`) as **optional**. Because a denied session is terminal in Genode 26.05 (the framework calls `sleep_forever()`, it does not throw), the component MUST NOT open the session speculatively. Instead it opens `build_info` only on explicit opt-in (`report_build_info="yes"`); default-off it starts successfully and emits the QR without the version field. An integrator that opts in owns routing the ROM. |
| FR-3 | It MUST render a QR **only** when at least one runtime child is in a failed (`exited` ≠ 0) or stuck (`state="incomplete"`) condition. A healthy system MUST display nothing. |
| FR-4 | On failure it MUST **debounce** (configurable settle window) before rendering, so a cascade renders once, and MUST NOT re-render while the failure signature is unchanged. |
| FR-5 | It MUST capture all failed/stuck children up to a payload-bounded cap, not only the first. |
| FR-6 | The bundle MUST begin with an envelope `{magic, format_version, dictionary_version}` and MUST include a uptime field for log correlation. |
| FR-7 | The bundle MUST be packed as compact binary (numeric IDs as integers, not text). Compression is **not** used in M1 (the raw payload already fits a small QR; dropping `zlib` keeps the component at `LIBS = base`). Re-introducing compression is a future option if payloads grow (see §8.3). |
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
`Gui` session for output. Reports are parsed with the Genode 26.05 `Node` API
(`Attached_rom_dataspace::node()`), which transparently handles both the XML and
the new default binary report formats; the legacy `xml()` accessor would return
`<empty/>` on the binary format (see `DEBUGGING_NOTES.md`).

```
 state ─┐
 pci   ─┼─► [parse Node] ─► [binary pack + envelope] ──┐
 usb   ─┘                                              │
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
`{ magic = 0x51 ('Q'), format_version = 3 }`. A decoder MUST reject a mismatched
`format_version`. (`format_version` was bumped to **2** when compression was
removed; bumped to **3** in M3 when the optional log-tail field was added.)

### 8.2 Field encoding (tag–value)
| Tag | Name | Payload |
|-----|------|---------|
| 0x02 | UPTIME | u32 milliseconds |
| 0x01 | BUILD | length-prefixed string (≤255) |
| 0x03 | FAIL | length-prefixed name + u16 exit code |
| 0x04 | PCI_USB | u16 vendor_id, u16 device_id |
| 0x05 | USBDEV | u16 vendor_id, u16 product_id, u8 class |
| 0x06 | LOG | u8 length + recent log tail (≤ 255 bytes, sanitized) |
| 0xFE | TRUNC | (no payload) — bundle was truncated to fit |
| 0xFF | END | terminator |

Integers are little-endian. Strings are length-prefixed and clamped to 255
bytes; the packer reserves field space atomically so a truncated write never
desyncs the length prefix from the bytes written.

### 8.3 Compression
**None in M1.** The raw tag–value bundle is QR-encoded directly. A typical
payload is ~50–80 bytes, which fits a version-10 ECC-Q symbol (8-bit byte
capacity 151 bytes) with margin, so compression buys nothing while `zlib` would
re-introduce a libc dependency and wire complexity (a versioned preset
dictionary). If future fields (e.g. an M2 log tail) push payloads past one
symbol, the options in order of preference are: (a) raise `version_cap`,
(b) multi-symbol fallback (§FR-11), (c) re-introduce raw DEFLATE — at which
point `format_version` would bump again and the dictionary would re-enter the
wire contract.

### 8.4 QR parameters
Byte mode; ECC level configurable (default Q) for robustness to display
capture; version range `[1, version_cap]` with `version_cap` configurable
(default 12, compile-time ceiling **25** sizing the buffers). The encoder is
authoritative on capacity; there is no hand-computed size guess. The higher
ceiling (raised from 15) accommodates `encode_mode="mailto"` whose URL body
is ~200 bytes vs ~54 for binary mode.

### 8.5 Output encodings (FR-12)
- **A — raw byte mode (M1):** the raw bundle is QR-encoded directly in byte
  mode. Maximum density (~8 bits/byte); requires a scanner that returns raw
  bytes. This is the encoding implemented today.
- **B — URL relay (future, M3):** the bundle is base45-encoded (RFC 9285) and
  placed in the fragment of a configurable URL, then QR-encoded as text in
  alphanumeric mode (~8.25 bits/byte). The phone opens the URL; client-side
  script reads the fragment and POSTs the report with user consent. base64 is
  prohibited (it inflates 33 % and forces byte mode regardless).

## 9. Configuration interface

```
<config version_cap="12" module_px="6" quiet="4" ecc="Q"
        debounce_ms="750"
        report_build_info="no"
        encode_mode="binary"
        mailto_to="" />
```

All attributes are optional with the defaults shown. `version_cap` is clamped
to the compile-time ceiling (25). Attributes are re-read on `config` change (a
signal handler reloads tunables and activates/deactivates the optional
`build_info` ROM accordingly). `report_build_info` opts in to the optional
`build_info` ROM (FR-2). `relay_url` is reserved for Encoding B and is not
yet consumed.

| Attribute | Default | Meaning |
|-----------|---------|---------|
| `version_cap` | 12 | max QR version attempted (clamped to ceiling 25) |
| `module_px` | 6 | pixels per QR module |
| `quiet` | 4 | quiet-zone width in modules |
| `ecc` | `Q` | error-correction level: `L`/`M`/`Q`/`H` |
| `debounce_ms` | 750 | settle window before rendering a failure |
| `report_build_info` | `no` | open the optional `build_info` ROM (integrator must route it) |
| `encode_mode` | `binary` | `binary` — compact raw bundle; `mailto` — pre-filled mailto: URL with human-readable body |
| `mailto_to` | _(empty)_ | recipient address for `mailto` mode; iOS Camera requires a recipient to open Mail rather than "Add to Contact" |
| `report_log` | `no` | open the optional `log` ROM from `server/log_buf` (integrator must route it); adds TAG_LOG to binary payload and log lines to mailto body |

## 10. Failure handling & edge cases

- **Payload overflow:** minimal re-pack, then multi-symbol fallback (FR-8/11).
- **Missing/empty ROM at cold start:** the optional `build_info` ROM is only
  opened on opt-in (FR-2), so an absent route never stalls startup; an empty
  *mandatory* report parses to an empty `Node` and is treated as "no data"
  rather than aborting. Note (26.05): a *denied* mandatory session is terminal
  by framework design (`sleep_forever()` with an error log) — mandatory routes
  are the integrator's responsibility.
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
- Vendored `qrcodegen` MUST be pinned with hash + license (NFR-5). M1 carries no
  third-party runtime libraries beyond `qrcodegen` (the component links only
  `base`; `zlib` was removed with compression).

## 12. Testing & acceptance

**Test harness.** Each acceptance criterion has a dedicated run script
(`qr_diag_ac1.run`, `qr_diag_ac4.run`, `qr_diag_ac5.run`) that boots under
QEMU with a `dynamic_rom` feeding canned reports and uses a bounded
`run_genode_until {pattern} timeout` call to exit 0 on success or non-zero on
timeout — the canonical Genode integration-test idiom (Foundations 26.05
§"System integration and automated testing"). The component's `Gui` session is
routed **directly to nitpicker** (standalone full-screen diagnostic, no window
decoration needed); the Sculpt wm + decorator path is exercised only on a real
Sculpt install.

**Build + run.** See `DEBUGGING_NOTES.md` §"Running the tests" for all three
levels: compile-only, individual AC run scripts, and autopilot batch invocation.
The interactive `qr_diag.run` uses `run_genode_until forever` and is for demo
use only — never use it as a CI test.

**Acceptance criteria**

| AC | Description | Run script | Status |
|----|-------------|------------|--------|
| AC-1 | Healthy canned state → no QR rendered (FR-3) | `qr_diag_ac1.run` | ✓ automated |
| AC-2 | Injected failure → exactly one stable QR within debounce + render budget (FR-3/4) | `qr_diag.run` (interactive) | ✓ verified |
| AC-3 | Decoded QR bundle matches canned input: envelope, failure name/code, device IDs (§8) | manual decode | ✓ verified |
| AC-4 | `version_cap=1` → minimal re-pack still fails gracefully with a clear log warning (FR-8) | `qr_diag_ac4.run` | ✓ automated |
| AC-5 | 10 inject/recover cycles → all 10 render; no crash (NFR-2) | `qr_diag_ac5.run` | ✓ automated |
| AC-6 | `log_buf` LOG server feeds log tail; qr_diag opens optional ROM without hang; QR renders (fmt v3) | `qr_diag_ac6.run` | ✓ automated |

**Verification details (Genode 26.05, hw/pc, QEMU).**
- AC-2/AC-3: on the canned `usb_hid` exit + `usb_host` stall the component
  emits `diag QR ready: failures=2 raw=54 modules=37 (fmt v2)` with
  `build_info` opted in, and `raw=42 modules=33` without it, confirming the
  optional-ROM path is hang-proof. A QR scanned from the framebuffer screendump
  round-trips to the exact 54-byte bundle; all fields (envelope, failure
  name/codes, PCI USB-controller `8086:1c26`, USB device `05ac:0252`,
  `build_info` `test-26.05`) match the canned input. (Decoder note: a byte-mode
  QR comes back UTF-8-wrapped from zbar — reverse with
  `decode('utf-8').encode('latin-1')` to recover the raw bytes.)
- AC-5 specifically validates the `_last_sig` reset on recovery: without the
  reset, a component that fails → recovers → fails identically would never
  re-render (the duplicate-signature guard would suppress it).

## 13. Dependencies

- Genode 26.05 line; kernel `hw` (recommended for QEMU) or `nova`.
- Nayuki `qrcodegen` (C, MIT) — vendored, pinned. No `zlib`/libc (M1 links only
  `base`).
- Reports enabled upstream: usb_host `report devices="yes"`, platform devices
  report (default), runtime init `<report>` with child states.
- For Encoding B (M3): a base45 implementation and a receiving web endpoint.

## 14. Milestones

1. **M1 — MVP (implemented, 26.05):** FR-1..FR-10, NFR-1..NFR-5; Encoding A
   (raw, no compression); builds and boots, canned-report pipeline rendering a
   QR in QEMU; direct-nitpicker display; mailto mode with RFC 6068 percent-encoded
   body; AC-2/AC-3 verified visually and by decode.
2. **M2 — Quality & automation (implemented):** PCI vendor/device ID parser
   fixed to read from `<pci-config>` (real platform driver format); `_last_sig`
   reset on recovery so identical re-failures re-render; `with_optional_sub_node`
   replacing `for_each_sub_node` for single sub-node access (26.05 canonical
   idiom); AC-1/AC-4/AC-5 automated as dedicated run scripts; GitHub Actions
   workflow updated to use Genode run tool + autopilot-compatible AC scripts.
3. **M3 — Diagnostic depth (implemented):** `server/log_buf` new LOG server
   (ring buffer 4 KB, ANSI-stripped, published as `<log>…</log>` via
   `Expanding_reporter`); qr_diag gains optional `report_log` ROM session with
   TAG_LOG (0x06) in the binary payload and log lines in the mailto body;
   `format_version` bumped to 3; AC-6 automated.
4. **M4 — Submission UX:** Encoding B (base45 + URL relay) and the phone-side
   form.
5. **M5 — Scale:** multi-symbol fallback (Structured Append / animated stream).
6. **M6 — Upstream:** config-surface finalization, endpoint de-hardcoding,
   contribution.

## 15. Open questions & risks

- **GUI API churn:** resolved for 26.05 — output uses `Gui::Connection` +
  `Gui::Top_level_view` + a framebuffer dataspace, with text drawn via
  `Tff_font`/`Text_painter` (the same direct pattern as `repos/gems/src/app/osci`).
  This remains the most release-sensitive code and should be re-diffed on each
  Genode bump.
- **Report-format churn (26.05):** producers now default to the binary `Node`
  format rather than XML; consumers MUST use `node()`, not `xml()`. Captured in
  `DEBUGGING_NOTES.md`.
- **Log capture gap (resolved in M3):** `server/log_buf` routes LOG into a
  ring-buffer ROM. Integrators route the failing component's LOG to log_buf and
  route qr_diag's ROM "log" session to report_rom serving log_buf's output.
- **Component naming:** GUI server / boot-framebuffer driver names vary across
  releases and must be pinned per checkout.
- **PCI/USB report schema (real hardware):** the `vendor_id`/`device_id` on
  `<pci-config>` format is confirmed from `repos/os/src/driver/platform/device.cc`;
  canned test data and parser both updated (M2). Remaining gap: end-to-end
  validation on a physical machine with a real platform/usb_host report.

## 16. Glossary

- **Sculpt OS** — Genode-based, component-oriented operating system.
- **Leitzentrale** — Sculpt's on-screen control/administration GUI.
- **ROM report** — Genode mechanism by which a component publishes state as a
  ROM module readable by others.
- **DDE-Linux** — Genode's environment for running ported Linux driver code.
- **base45** — RFC 9285 binary-to-text encoding suited to QR alphanumeric mode.
- **Structured Append** — QR feature splitting one message across up to 16
  symbols.
- **`Node` (Genode 26.05)** — syntax-agnostic parsed-report API replacing direct
  `Xml_node` use; auto-detects the XML or the new binary report format.
