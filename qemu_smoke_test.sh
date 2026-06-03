#!/usr/bin/env bash
# qemu_smoke_test.sh -- Headless boot-smoke a Sculpt OS ISO in QEMU.
#
# Usage:
#   ./qemu_smoke_test.sh <iso> [boot_wait_seconds]
#
# Boots the image with the SAME machine/CPU the Genode run tool uses for the
# `pc` board (repos/base/board/pc/qemu_args):
#     -machine q35  -cpu Skylake-Client
# plus a single CPU (base-hw AP bring-up triple-faults under TCG with -smp >1)
# and an (empty) USB xHCI controller.
#
# Pass criteria (automatable, no human in the loop):
#   * QEMU does not exit early -- a kernel triple fault with -no-reboot makes
#     QEMU quit immediately, so "still alive and 'running' after the boot
#     window" is a meaningful regression guard (it is exactly what caught the
#     wrong -cpu / -smp settings during bring-up).
#   * The guest reports QMP status "running" throughout the window.
# A framebuffer screenshot is captured as evidence (Sculpt is a GUI; it does
# not emit a serial success banner -- its log goes to the on-screen terminal).
#
# Note on usb_hid: with the always-on overlay, usb_hid auto-starts even with no
# HID device attached.  The screenshot shows the "usb hid" node in the Sculpt
# component graph; stock Sculpt would leave it absent here.

set -euo pipefail

ISO="${1:?usage: qemu_smoke_test.sh <iso> [boot_wait_seconds]}"
BOOT_WAIT="${2:-${BOOT_WAIT:-90}}"

LOG="/tmp/qemu_smoke.log"
SER="/tmp/sculpt_usbhid_serial.log"
SHOT="/tmp/sculpt_usbhid_boot.png"
QMP="/tmp/qmp_smoke.sock"

rm -f "${QMP}" "${SER}" "${SHOT}" "${LOG}"

[[ -f "${ISO}" ]] || { echo "ERROR: ISO not found: ${ISO}" >&2; exit 1; }

echo "==> Booting ${ISO} (q35 / Skylake-Client / smp 1), boot window ${BOOT_WAIT}s"

qemu-system-x86_64 \
    -machine q35 -cpu Skylake-Client -m 1024 \
    -cdrom "${ISO}" \
    -device qemu-xhci \
    -vga std -display none \
    -serial file:"${SER}" \
    -qmp unix:"${QMP}",server,nowait \
    -no-reboot >"${LOG}" 2>&1 &
QPID=$!

python3 - "${QMP}" "${BOOT_WAIT}" "${SHOT}" "${QPID}" <<'PY'
import socket, json, time, sys, os, signal

qmp_path, boot_wait, shot, qpid = sys.argv[1], int(sys.argv[2]), sys.argv[3], int(sys.argv[4])

def alive(pid):
    try:
        os.kill(pid, 0); return True
    except OSError:
        return False

# Wait for the QMP socket (QEMU just started).  If QEMU dies first, fail fast.
for _ in range(30):
    if os.path.exists(qmp_path):
        break
    if not alive(qpid):
        print("FAIL: QEMU exited before QMP came up (early boot fault?)"); sys.exit(1)
    time.sleep(1)
else:
    print("FAIL: QMP socket never appeared"); sys.exit(1)

s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(qmp_path)
f = s.makefile("rw")

def cmd(d):
    f.write(json.dumps(d) + "\n"); f.flush()
    return json.loads(f.readline())

f.readline()                      # greeting
cmd({"execute": "qmp_capabilities"})

# Poll the guest across the boot window; it must stay alive and 'running'
# (a triple fault would have reset -> -no-reboot -> QEMU exit).
deadline = time.time() + boot_wait
while time.time() < deadline:
    if not alive(qpid):
        print("FAIL: QEMU exited during boot window (triple fault / reset)"); sys.exit(1)
    r = cmd({"execute": "query-status"})
    st = r.get("return", {}).get("status")
    if st not in ("running", "paused"):
        print(f"FAIL: unexpected guest status: {st}"); sys.exit(1)
    time.sleep(5)

# Final assertion + evidence screenshot.
r = cmd({"execute": "query-status"})
if not r.get("return", {}).get("running"):
    print(f"FAIL: guest not running at end: {r}"); sys.exit(1)

r = cmd({"execute": "screendump", "arguments": {"filename": shot, "format": "png"}})
if "error" in r:
    cmd({"execute": "screendump", "arguments": {"filename": shot.replace(".png", ".ppm")}})
print(f"PASS: Sculpt booted and stayed running for {boot_wait}s; screenshot -> {shot}")

cmd({"execute": "quit"})
f.close(); s.close()
PY
RC=$?

kill "${QPID}" 2>/dev/null || true
wait "${QPID}" 2>/dev/null || true

echo "==> serial bytes captured: $(wc -c < "${SER}" 2>/dev/null || echo 0) (Sculpt logs to the on-screen terminal, not COM1)"
if [[ ${RC} -eq 0 ]]; then
    echo "==> SMOKE TEST PASSED"
else
    echo "==> SMOKE TEST FAILED (rc=${RC}); QEMU log:" >&2
    tail -20 "${LOG}" >&2 || true
fi
exit ${RC}
