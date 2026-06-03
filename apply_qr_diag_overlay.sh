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
  + config | version_cap: 12 | ecc: Q | debounce_ms: 750 | screen: panorama | module_px: 10
  + connect
    + gui             | + child gui    | label: qr_diag
    + rom state       | + child report | label: report -> state
    + rom pci         | + child report | label: report -> platform/devices
    + rom usb_devices | + child report | label: report -> usb/devices
    + rom panorama    | + child report | label: report -> gui/panorama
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
echo "==> qr_diag overlay applied and verified successfully."
