#!/usr/bin/env bash
# apply_usb_hid_overlay.sh -- Patch a Genode sculpt-26.04 tree so the Sculpt
# manager keeps the `usb_hid` driver running once it has been started ("sticky"
# usb_hid), instead of stopping it again when the last USB-HID device is removed.
#
# Usage:
#   ./apply_usb_hid_overlay.sh [GENODE_DIR]          (default: ~/genode)
#
# The script is idempotent and SELF-VERIFYING: the edit is confirmed with a
# grep afterwards; if the anchor is missing (e.g. an upstream rename) the script
# aborts non-zero rather than silently producing an unchanged image.
#
# ---------------------------------------------------------------------------
# Design note: why "sticky", not board-option `enabled: yes`
# ---------------------------------------------------------------------------
# Sculpt starts usb_hid on demand: when sculpt_manager sees a class-3 (HID)
# device on the USB bus it flips the board option `usb_hid | enabled` no->yes,
# and back to no when the last HID device disappears.  This on-demand model is
# load-bearing -- it guarantees usb_hid starts AFTER the `usb` host driver has
# announced its Usb service.
#
# Force-starting usb_hid at boot (board `enabled: yes`) was tried and REJECTED:
# usb_hid then races ahead of the usb host driver, its Usb-session is denied,
# and it stops -- and because the board option is already `yes`, the manager's
# natural no->yes transition never fires to restart it.  Verified in QEMU: with
# `enabled: yes`, usb_hid is permanently dead even with a keyboard attached.
#
# The robust result wanted ("usb_hid enabled by default") is therefore achieved
# by making the manager only ever ENABLE usb_hid, never disable it.  On every
# real machine a HID device is present at boot, so usb_hid comes up within ~1s
# (after the bus driver, no race) and then stays up forever -- across unplug and
# replug of all HID devices.
#
#   repos/gems/src/app/sculpt_manager/main.cc  (_handle_usb_devices):
#     - act only when a HID device newly appears (never on its disappearance)
#     - always write "yes"
#
# This requires rebuilding only the `sculpt_manager` binary from source; see
# rebuild_sculpt_manager_depot.sh.  No Linux-driver rebuild is needed.

set -euo pipefail

GENODE_DIR="${1:-${HOME}/genode}"
MAIN_CC="${GENODE_DIR}/repos/gems/src/app/sculpt_manager/main.cc"

echo "==> Applying sticky-usb_hid overlay to: ${GENODE_DIR}"
[[ -f "${MAIN_CC}" ]] || { echo "ERROR: missing ${MAIN_CC}" >&2; exit 1; }

verify() {  # verify <description> <pattern>
    if ! grep -qE -- "$2" "${MAIN_CC}"; then
        echo "ERROR: verification failed -- $1" >&2
        echo "       expected /$2/ in ${MAIN_CC}" >&2
        exit 2
    fi
    echo "    ok: $1"
}

# Condition: act only when a HID device newly appears.
sed -i \
  's/if (orig_usb_hid_present != _usb_hid_present)/if (!orig_usb_hid_present \&\& _usb_hid_present)/' \
  "${MAIN_CC}"
# Lambda: always "yes" (we never reach here to disable).
sed -i \
  's/\[&\] (unsigned) { return _usb_hid_present ? "yes" : "no"; }/[\&] (unsigned) { return "yes"; }/' \
  "${MAIN_CC}"

verify "usb_hid enable-only condition" 'if \(!orig_usb_hid_present && _usb_hid_present\)'
verify "usb_hid enable-only lambda"    '\[&\] \(unsigned\) \{ return "yes"; \}'

echo "==> Overlay applied and verified successfully."
