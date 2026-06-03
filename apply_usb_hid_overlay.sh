#!/usr/bin/env bash
# apply_usb_hid_overlay.sh -- Patch a Genode sculpt-26.04 tree so that the
# Sculpt OS image starts the `usb_hid` driver ALWAYS-ON (auto-started at boot,
# never toggled back off), and compiles the Apple MacBook `bcm5974` touchpad
# driver into the `usb_hid` component.
#
# Usage:
#   ./apply_usb_hid_overlay.sh [GENODE_DIR]
#     GENODE_DIR  Path to the Genode source tree (default: ~/genode)
#
# The script is idempotent (safe to re-run) and SELF-VERIFYING: every edit is
# confirmed with a grep afterwards.  If any anchor string is missing (e.g. an
# upstream rename), the script aborts with a non-zero exit code rather than
# silently producing an unchanged image.
#
# Why these specific edits (grounded in the sculpt-26.04 sources):
#
#   1. repos/gems/sculpt/option/board-pc
#        The `usb_hid` child ships with `enabled: no` -- it is only started
#        on demand.  Flip to `enabled: yes` so it auto-starts at boot.
#
#   2. repos/gems/src/app/sculpt_manager/main.cc
#        _handle_usb_devices() rewrites the board option to `no` whenever no
#        USB-HID device is on the bus, fighting change (1).  Narrow the
#        condition so the manager only ever ENABLES usb_hid (when a HID device
#        appears) and never disables it.
#
#   3. (intentionally NOT a static usb policy edit)
#        The original investigation proposed adding a `label_prefix: usb_hid`
#        class-3 policy to repos/gems/sculpt/usb/default.  That is redundant:
#        sculpt_manager::_handle_usb_config() unconditionally generates
#        <policy label_prefix="usb_hid"><device class="3"/></policy>, and the
#        usb config is `managed: yes` -- the manager overwrites usb/default at
#        runtime, so a static policy there would be discarded.  Omitted on
#        purpose.
#
#   4. repos/dde_linux/src/virt_linux/target.inc
#        INPUT_MOUSE is in LX_DISABLE, which silently excludes the bcm5974
#        MacBook touchpad driver (CONFIG_MOUSE_BCM5974 lives under
#        CONFIG_INPUT_MOUSE).  Un-disable INPUT_MOUSE and enable
#        INPUT_MOUSE + MOUSE_BCM5974.
#
#   5. repos/dde_linux/src/driver/usb_hid/spec/x86_64/source.list
#        Add drivers/input/mouse/bcm5974.c so the enabled driver is actually
#        compiled into the usb_hid component.
#
# NOTE: changes (1)+(2) require rebuilding the `sculpt_manager` binary from
# source into the depot; changes (4)+(5) require rebuilding the `usb_hid`
# binary from source (which needs the `linux` port prepared).  The build
# pipeline (.github/workflows/sculpt-usb-hid.yml and build_sculpt_iso.sh
# --usb-hid) performs those rebuilds.

set -euo pipefail

GENODE_DIR="${1:-${HOME}/genode}"

BOARD_PC="${GENODE_DIR}/repos/gems/sculpt/option/board-pc"
MAIN_CC="${GENODE_DIR}/repos/gems/src/app/sculpt_manager/main.cc"
TARGET_INC="${GENODE_DIR}/repos/dde_linux/src/virt_linux/target.inc"
SOURCE_LIST="${GENODE_DIR}/repos/dde_linux/src/driver/usb_hid/spec/x86_64/source.list"

echo "==> Applying usb_hid always-on + bcm5974 overlay to: ${GENODE_DIR}"

for f in "${BOARD_PC}" "${MAIN_CC}" "${TARGET_INC}" "${SOURCE_LIST}"; do
    [[ -f "$f" ]] || { echo "ERROR: missing expected file: $f" >&2; exit 1; }
done

# Abort with a clear message if a verification grep fails.
verify() {  # verify <description> <file> <grep-pattern>
    if ! grep -qE -- "$3" "$2"; then
        echo "ERROR: verification failed -- $1" >&2
        echo "       expected pattern /$3/ in $2" >&2
        exit 2
    fi
    echo "    ok: $1"
}

# --------------------------------------------------------------------------- #
# Change 1 -- board-pc: usb_hid child enabled: no -> yes
# --------------------------------------------------------------------------- #
echo "--> [1/4] board-pc: enable usb_hid by default"
# Only touch the usb_hid line; leave every other child's `enabled:` untouched.
sed -i -E '/\+ child usb_hid \|/ s/enabled: no/enabled: yes/' "${BOARD_PC}"
verify "usb_hid auto-start (board-pc)" "${BOARD_PC}" \
    '\+ child usb_hid \|.*enabled: yes'
if grep -qE '\+ child usb_hid \|.*enabled: no' "${BOARD_PC}"; then
    echo "ERROR: usb_hid still has 'enabled: no' in ${BOARD_PC}" >&2; exit 2
fi

# --------------------------------------------------------------------------- #
# Change 2 -- sculpt_manager main.cc: only-enable-never-disable usb_hid
# --------------------------------------------------------------------------- #
echo "--> [2/4] sculpt_manager: never disable usb_hid once enabled"
# Condition: act only when a HID device newly appears.
sed -i \
  's/if (orig_usb_hid_present != _usb_hid_present)/if (!orig_usb_hid_present \&\& _usb_hid_present)/' \
  "${MAIN_CC}"
# Lambda: always write "yes" (we never reach here to disable).
sed -i \
  's/\[&\] (unsigned) { return _usb_hid_present ? "yes" : "no"; }/[\&] (unsigned) { return "yes"; }/' \
  "${MAIN_CC}"
verify "usb_hid enable-only condition (main.cc)" "${MAIN_CC}" \
    'if \(!orig_usb_hid_present && _usb_hid_present\)'
verify "usb_hid enable-only lambda (main.cc)" "${MAIN_CC}" \
    '\[&\] \(unsigned\) \{ return "yes"; \}'

# --------------------------------------------------------------------------- #
# Change 4 -- virt_linux/target.inc: enable INPUT_MOUSE + MOUSE_BCM5974
# --------------------------------------------------------------------------- #
echo "--> [3/4] virt_linux: enable INPUT_MOUSE + MOUSE_BCM5974 (bcm5974)"
# Remove INPUT_MOUSE from the LX_DISABLE line (keep the other disables).
sed -i -E 's/^(LX_DISABLE \+= INPUT_KEYBOARD) INPUT_MOUSE (WLAN WIRELESS ETHERNET)/\1 \2/' \
    "${TARGET_INC}"
# Add the enable line right after that disable line (once).
if ! grep -qE '^LX_ENABLE\s+\+= INPUT_MOUSE MOUSE_BCM5974' "${TARGET_INC}"; then
    sed -i -E '/^LX_DISABLE \+= INPUT_KEYBOARD WLAN WIRELESS ETHERNET/a LX_ENABLE  += INPUT_MOUSE MOUSE_BCM5974' \
        "${TARGET_INC}"
fi
verify "INPUT_MOUSE removed from LX_DISABLE" "${TARGET_INC}" \
    '^LX_DISABLE \+= INPUT_KEYBOARD WLAN WIRELESS ETHERNET'
verify "INPUT_MOUSE + MOUSE_BCM5974 enabled" "${TARGET_INC}" \
    '^LX_ENABLE\s+\+= INPUT_MOUSE MOUSE_BCM5974'
if grep -qE 'LX_DISABLE \+=.*INPUT_MOUSE' "${TARGET_INC}"; then
    echo "ERROR: INPUT_MOUSE still disabled in ${TARGET_INC}" >&2; exit 2
fi

# --------------------------------------------------------------------------- #
# Change 5 -- usb_hid source.list: compile bcm5974.c
# --------------------------------------------------------------------------- #
echo "--> [4/4] usb_hid: add drivers/input/mouse/bcm5974.c to source.list"
if ! grep -qx 'drivers/input/mouse/bcm5974.c' "${SOURCE_LIST}"; then
    # Insert after drivers/input/input.c to keep input drivers grouped.
    sed -i '/^drivers\/input\/input\.c$/a drivers/input/mouse/bcm5974.c' "${SOURCE_LIST}"
fi
verify "bcm5974.c in usb_hid source.list" "${SOURCE_LIST}" \
    '^drivers/input/mouse/bcm5974\.c$'

echo "==> Overlay applied and verified successfully."
