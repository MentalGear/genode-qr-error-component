#!/usr/bin/env bash
# qemu_smoke_test.sh -- Headless functional smoke test for a Sculpt OS ISO.
#
# Usage:
#   ./qemu_smoke_test.sh <iso> [boot_wait_seconds]
#
# Target scenario: iMac 2019 with a WIRED Apple Magic Keyboard + Magic Trackpad.
# Those are standard USB-HID class-3 devices (hid-apple / hid-magicmouse, both
# already compiled into usb_hid).  We emulate the equivalent with QEMU's USB
# keyboard + tablet and assert that usb_hid actually binds them.
#
# The ISO MUST be built with LOG=core (Sculpt disables serial core-logging by
# default); build_sculpt_iso.sh --smoke and the workflow do this.  Then the
# pass/fail oracle is a real functional signal in the serial log, not a
# screenshot or mere liveness:
#
#   PASS  if usb_hid reports an input device (e.g. "USB HID ... Keyboard")
#   FAIL  if usb_hid logs "parent denied Usb-session" / "stop because ..."
#         (the boot race that board-option `enabled: yes` caused), or if QEMU
#         exits early, or no HID is bound within the boot window.
#
# Boots with the machine/CPU the Genode run tool uses for the `pc` board
# (repos/base/board/pc/qemu_args): -machine q35 -cpu Skylake-Client, single CPU
# (base-hw AP bring-up triple-faults under TCG with -smp >1).

set -euo pipefail

ISO="${1:?usage: qemu_smoke_test.sh <iso> [boot_wait_seconds]}"
BOOT_WAIT="${2:-${BOOT_WAIT:-120}}"

LOG="/tmp/qemu_smoke.log"
SER="/tmp/sculpt_usbhid_serial.log"
SHOT="/tmp/sculpt_usbhid_boot.png"
QMP="/tmp/qmp_smoke.sock"

rm -f "${SER}" "${SHOT}" "${LOG}" "${QMP}"
[[ -f "${ISO}" ]] || { echo "ERROR: ISO not found: ${ISO}" >&2; exit 1; }

PASS_RE='usb_hid\].*(USB HID|input:|Connected device|hid-generic|hid-apple|magicmouse)'
FAIL_RE='usb_hid\].*(parent denied|stop because)'

echo "==> Booting ${ISO} with USB keyboard + pointer (q35 / Skylake-Client / smp 1)"
echo "    boot window: ${BOOT_WAIT}s; success = usb_hid binds a HID input device"

qemu-system-x86_64 \
    -machine q35 -cpu Skylake-Client -m 1024 \
    -cdrom "${ISO}" \
    -device qemu-xhci -device usb-kbd -device usb-tablet \
    -vga std -display none \
    -serial file:"${SER}" \
    -qmp unix:"${QMP}",server,nowait \
    -no-reboot >"${LOG}" 2>&1 &
QPID=$!

RESULT="timeout"
for _ in $(seq 1 "${BOOT_WAIT}"); do
    if ! kill -0 "${QPID}" 2>/dev/null; then RESULT="qemu-exited"; break; fi
    if [[ -f "${SER}" ]] && grep -qE "${FAIL_RE}" "${SER}"; then RESULT="denied"; break; fi
    if [[ -f "${SER}" ]] && grep -qE "${PASS_RE}" "${SER}"; then RESULT="pass"; break; fi
    sleep 1
done

# Evidence screenshot (best-effort) before tearing down.
python3 - "${QMP}" "${SHOT}" <<'PY' 2>/dev/null || true
import socket, json, os, sys
qmp, shot = sys.argv[1], sys.argv[2]
if os.path.exists(qmp):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(qmp)
    f = s.makefile("rw"); f.readline()
    f.write(json.dumps({"execute":"qmp_capabilities"})+"\n"); f.flush(); f.readline()
    f.write(json.dumps({"execute":"screendump","arguments":{"filename":shot,"format":"png"}})+"\n"); f.flush(); f.readline()
PY

kill "${QPID}" 2>/dev/null || true
wait "${QPID}" 2>/dev/null || true

echo "----------------------------------------------------------------"
echo "usb_hid-related serial lines:"
grep -nE "usb_hid\]" "${SER}" 2>/dev/null | head -20 || echo "  (none captured)"
echo "----------------------------------------------------------------"

case "${RESULT}" in
    pass)
        echo "==> SMOKE TEST PASSED: usb_hid bound a USB-HID input device."
        echo "    (Same class-3 HID path the wired Magic Keyboard/Trackpad use.)"
        [[ -f "${SHOT}" ]] && echo "    screenshot: ${SHOT}"
        exit 0 ;;
    denied)
        echo "==> SMOKE TEST FAILED: usb_hid was denied its Usb-session (boot race)." >&2
        exit 1 ;;
    qemu-exited)
        echo "==> SMOKE TEST FAILED: QEMU exited early (triple fault / reset)." >&2
        tail -20 "${LOG}" >&2 || true
        exit 1 ;;
    *)
        echo "==> SMOKE TEST FAILED: no HID bound within ${BOOT_WAIT}s." >&2
        exit 1 ;;
esac
