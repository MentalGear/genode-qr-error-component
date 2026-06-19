#!/usr/bin/env bash
# apply_qr_diag_overlay.sh -- Patch a Genode sculpt-26.04 tree so that qr_diag is
# deployed as an ALWAYS-ON, storage-free runtime child instead of a depot-deploy
# option.
#
# Usage:
#   ./apply_qr_diag_overlay.sh [GENODE_DIR]          (default: ~/genode)
#
# Idempotent and SELF-VERIFYING (grep-checked afterwards).
#
# ---------------------------------------------------------------------------
# Why this overlay exists
# ---------------------------------------------------------------------------
# qr_diag's purpose is an OFFLINE diagnostic that shows a QR when a runtime child
# fails -- with no storage or network needed on the failing machine.  But the
# stock integration registered it via 'option: qr_diag', which runs through
# Sculpt's depot-deploy subsystem.  That subsystem only activates once a writable
# file system (default_fs_rw) is configured, so on a disk-less boot (QEMU/UTM, or
# a machine whose storage failed) qr_diag NEVER STARTS -- defeating its purpose.
# Verified in QEMU: with 'option: qr_diag', no deploy child starts at all
# (Diagnostics panel: "depot requires default_fs_rw").
#
# This overlay instead adds qr_diag as a child of the BASE runtime option
# (repos/gems/sculpt/option/sculpt), beside the always-on 'gui' and 'report'
# children, so it:
#   * starts at boot, before/without any storage (like the drivers and GUI), and
#   * reads the runtime 'state' report via the 'report' child (report -> state),
#     plus the device reports (report -> platform/devices, report -> usb/devices),
#   * draws the QR through the 'gui' child when a runtime child reports
#     state="incomplete" or exited!=0.
# Its binary comes from the boot image (build: app/qr_diag) via '+ rom qr_diag
# | + parent'.  Verified in QEMU: qr_diag starts storage-free and renders the QR
# on a real runtime-child failure.
#
# We patch repos/gems/sculpt/option/sculpt directly because the run tool's
# ingredient search resolves 'gems' before 'world' (REPOSITORIES order), so a
# world-repo override of this file would not take precedence.

set -euo pipefail

GENODE_DIR="${1:-${HOME}/genode}"
OPT="${GENODE_DIR}/repos/gems/sculpt/option/sculpt"

echo "==> Applying always-on qr_diag overlay to: ${OPT}"
[[ -f "${OPT}" ]] || { echo "ERROR: missing ${OPT}" >&2; exit 1; }

if grep -q '^+ child qr_diag ' "${OPT}"; then
    echo "    already present -- nothing to do."
else
    grep -q '^+ child network ' "${OPT}" || {
        echo "ERROR: anchor '+ child network' not found in ${OPT}" >&2; exit 2; }

    # Insert the qr_diag child immediately before the 'network' child.
    python3 - "${OPT}" <<'PY'
import sys
path = sys.argv[1]
block = """+ child qr_diag | binary: qr_diag | ram: 8M | caps: 200 | priority: driver
  + config | encode_mode: mailto | mailto_to: support@example.com | version_cap: 25 | ecc: L | debounce_ms: 750 | screen: panorama | module_px: 4
  + connect
    + gui             | + child gui    | label: qr_diag
    + rom state       | + child report | label: report -> state
    + rom pci         | + child report | label: report -> platform/devices
    + rom usb_devices | + child report | label: report -> usb/devices
    + rom panorama    | + child report | label: report -> gui/panorama
    + report          | + child report
    + rom qr_diag     | + parent
    + rom ld.lib.so   | + parent

"""
lines = open(path).read().splitlines(keepends=True)
out, done = [], False
for ln in lines:
    if not done and ln.startswith("+ child network "):
        out.append(block); done = True
    out.append(ln)
open(path, "w").writelines(out)
PY
    echo "    inserted '+ child qr_diag' before '+ child network'."
fi

# ---------------------------------------------------------------------------
# Modal keyboard focus: teach the 'gui_focus' rom_filter to focus qr_diag while
# it reports active="yes" (i.e. while the QR is shown), so the Esc key reaches
# qr_diag and closes it.  When qr_diag reports "no" again the normal focus is
# restored, so other apps keep Esc when no QR is on screen.  Priority is below
# the lock screen but above the leitzentrale.
if grep -q 'input qr_active' "${OPT}"; then
    echo "    gui_focus qr_active branch already present -- nothing to do."
else
    python3 - "${OPT}" <<'PY'
import sys
path = sys.argv[1]
s = open(path).read()

# 1. add the qr_active input next to the existing inputs
inp_old = "  | + input leitzentrale_enabled | rom: leitzentrale | node: leitzentrale | + attribute enabled\n"
inp_new = inp_old + "  | + input qr_active            | rom: qr_focus     | node: qr_diag      | + attribute active\n"
assert inp_old in s, "gui_focus input anchor not found"
s = s.replace(inp_old, inp_new, 1)

# 2. wrap the leitzentrale branch so qr_active wins first
br_old = (
"  |     + else\n"
"  |       + if\n"
"  |         + has_value | input: leitzentrale_enabled | value: yes\n"
"  |         + then | + attribute label | value: leitzentrale\n"
"  |         + else | + attribute label | value: focus\n")
br_new = (
"  |     + else\n"
"  |       + if\n"
"  |         + has_value | input: qr_active | value: yes\n"
"  |         + then | + attribute label | value: qr_diag\n"
"  |         + else\n"
"  |           + if\n"
"  |             + has_value | input: leitzentrale_enabled | value: yes\n"
"  |             + then | + attribute label | value: leitzentrale\n"
"  |             + else | + attribute label | value: focus\n")
assert br_old in s, "gui_focus output branch anchor not found"
s = s.replace(br_old, br_new, 1)

# 3. route the qr_focus ROM (qr_diag's focus report) into gui_focus
rt_old = "    + rom leitzentrale | + child report | label: global_keys/leitzentrale\n"
rt_new = rt_old + "    + rom qr_focus     | + child report | label: qr_diag/focus\n"
assert rt_old in s, "gui_focus route anchor not found"
s = s.replace(rt_old, rt_new, 1)

open(path, "w").write(s)
PY
    echo "    patched gui_focus to focus qr_diag while active."
fi

# ---------------------------------------------------------------------------
# GUI placement: route qr_diag's GUI session into the top-most "overlay" domain
# (layer 0) so the QR is drawn ABOVE the leitzentrale (layer 3) and desktop, and
# -- because that domain is "content: client" with no width/height -- receives
# the full screen rect, so the QR sizes and centres correctly.  Without this,
# the unmatched "qr_diag" label falls through to the colour-only "default"
# domain (layer 6, behind everything, no client screen), and the QR renders
# small in the top-left corner.  Mirrors how the leitzentrale itself is placed
# (explicit gui-session label + matching nitpicker policy).
GUI="${GENODE_DIR}/repos/gems/sculpt/gui/default"
echo "==> Placing qr_diag GUI in the top 'overlay' domain via: ${GUI}"
[[ -f "${GUI}" ]] || { echo "ERROR: missing ${GUI}" >&2; exit 1; }

if grep -q 'label: qr_diag | domain: overlay' "${GUI}"; then
    echo "    policy already present -- nothing to do."
else
    grep -q '^+ default-policy | domain: default' "${GUI}" || {
        echo "ERROR: anchor '+ default-policy | domain: default' not found in ${GUI}" >&2; exit 2; }
    grep -q '^+ domain overlay ' "${GUI}" || {
        echo "ERROR: 'overlay' domain not found in ${GUI}" >&2; exit 2; }
    python3 - "${GUI}" <<'PY'
import sys
path = sys.argv[1]
lines = open(path).read().splitlines(keepends=True)
out, done = [], False
for ln in lines:
    if not done and ln.startswith("+ default-policy | domain: default"):
        out.append("+ policy | label: qr_diag | domain: overlay\n"); done = True
    out.append(ln)
open(path, "w").writelines(out)
PY
    echo "    inserted qr_diag -> overlay policy before default-policy."
fi

# Verify
grep -q '^+ child qr_diag | binary: qr_diag' "${OPT}" \
    || { echo "ERROR: verification failed -- qr_diag child not present" >&2; exit 3; }
grep -q 'rom state       | + child report | label: report -> state' "${OPT}" \
    || { echo "ERROR: verification failed -- state route missing" >&2; exit 3; }
grep -q '+ gui             | + child gui    | label: qr_diag' "${OPT}" \
    || { echo "ERROR: verification failed -- qr_diag gui label missing" >&2; exit 3; }
grep -q 'label: qr_diag | domain: overlay' "${GUI}" \
    || { echo "ERROR: verification failed -- qr_diag overlay policy missing" >&2; exit 3; }
grep -q 'input qr_active' "${OPT}" \
    || { echo "ERROR: verification failed -- gui_focus qr_active branch missing" >&2; exit 3; }
grep -q 'rom qr_focus     | + child report | label: qr_diag/focus' "${OPT}" \
    || { echo "ERROR: verification failed -- gui_focus qr_focus route missing" >&2; exit 3; }
echo "==> qr_diag overlay applied and verified successfully."
