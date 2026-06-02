#!/usr/bin/env bash
# build_sculpt_iso.sh -- Build a real Sculpt 26.05 OS image with qr_diag embedded.
#
# The resulting ISO boots a complete Sculpt desktop on x86-64.  qr_diag starts
# automatically and displays a QR code whenever a runtime child fails or an
# unrecognised hardware device is present — no keyboard or mouse required.
#
# Usage:
#   ./build_sculpt_iso.sh [--genode-dir DIR] [--build-dir DIR] [--out PATH]
#
# Options:
#   --genode-dir DIR   Path to Genode 26.05 sources  (default: ~/genode)
#   --build-dir DIR    Path to x86_64 build directory (default: ~/genode/build/x86_64)
#   --out PATH         Output ISO path                (default: sculpt_qr.iso)
#
# Prerequisites (Ubuntu 22.04 / 24.04):
#   sudo apt-get install -y build-essential git make gcc g++ \
#     libncurses-dev expect xz-utils flex bison gperf gawk \
#     e2fsprogs gdisk mtools dosfstools xorriso \
#     grub-pc-bin grub-efi-amd64-bin wget ca-certificates gnat
#
# Genode toolchain (place at /usr/local/genode):
#   wget https://codeberg.org/genodelabs/genode/releases/download/25.05/genode-toolchain-25.05-ubuntu-24.04.tar.xz
#   sudo tar xPf genode-toolchain-25.05-ubuntu-24.04.tar.xz
#
# Genode sources:
#   git clone --depth 1 --branch 26.05 https://codeberg.org/genodelabs/genode.git ~/genode
#
# First run downloads ~300 MB of Sculpt depot packages from depot.genode.org.
# Subsequent runs reuse the local depot cache and finish in ~15 min.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
GENODE_DIR="${HOME}/genode"
BUILD_DIR=""
OUT_ISO="${PWD}/sculpt_qr.iso"

# --- argument parsing --------------------------------------------------------
while [[ $# -gt 0 ]]; do
    case "$1" in
        --genode-dir) GENODE_DIR="$2"; shift 2 ;;
        --build-dir)  BUILD_DIR="$2";  shift 2 ;;
        --out)        OUT_ISO="$2";    shift 2 ;;
        -h|--help)
            sed -n '2,/^set -/p' "$0" | grep '^#' | sed 's/^# \{0,1\}//'
            exit 0 ;;
        *) echo "Unknown option: $1" >&2; exit 1 ;;
    esac
done

BUILD_DIR="${BUILD_DIR:-${GENODE_DIR}/build/x86_64}"

echo "==> Genode dir : ${GENODE_DIR}"
echo "==> Build dir  : ${BUILD_DIR}"
echo "==> Output ISO : ${OUT_ISO}"

# --- sanity checks -----------------------------------------------------------
if [[ ! -d "${GENODE_DIR}" ]]; then
    echo "ERROR: Genode sources not found at ${GENODE_DIR}" >&2
    echo "       Clone with: git clone --depth 1 --branch 26.05 \\" >&2
    echo "         https://codeberg.org/genodelabs/genode.git ${GENODE_DIR}" >&2
    exit 1
fi

if [[ ! -d /usr/local/genode ]]; then
    echo "ERROR: Genode toolchain not found at /usr/local/genode" >&2
    echo "       See script header for download instructions." >&2
    exit 1
fi

WORLD_REPO="${GENODE_DIR}/repos/world"
if [[ ! -d "${WORLD_REPO}" ]]; then
    echo "ERROR: repos/world not found in ${GENODE_DIR}" >&2
    echo "       The world repo ships with Genode 26.05." >&2
    exit 1
fi

# --- install component sources into world repo -------------------------------
echo "==> Installing qr_diag sources into world repo..."
cp -r "${SCRIPT_DIR}/src/app"    "${WORLD_REPO}/"
cp -r "${SCRIPT_DIR}/src/server" "${WORLD_REPO}/"

mkdir -p "${WORLD_REPO}/run"
cp "${SCRIPT_DIR}/run/"*.run "${WORLD_REPO}/run/"

mkdir -p "${WORLD_REPO}/sculpt/option"
cp -r "${SCRIPT_DIR}/sculpt/." "${WORLD_REPO}/sculpt/"

# --- depot user setup --------------------------------------------------------
echo "==> Configuring genodelabs depot user..."
DEPOT_USER="${GENODE_DIR}/depot/genodelabs"
mkdir -p "${DEPOT_USER}"

PUBKEY_SRC="${GENODE_DIR}/repos/gems/sculpt/depot/genodelabs/pubkey"
DOWNLOAD_SRC="${GENODE_DIR}/repos/gems/sculpt/depot/genodelabs/download"

[[ -f "${PUBKEY_SRC}" ]]   && cp "${PUBKEY_SRC}"   "${DEPOT_USER}/pubkey"
[[ -f "${DOWNLOAD_SRC}" ]] && cp "${DOWNLOAD_SRC}" "${DEPOT_USER}/download"

if [[ ! -f "${DEPOT_USER}/pubkey" ]]; then
    echo "WARNING: genodelabs pubkey not found — depot signature verification will fail" >&2
fi

# --- build directory ---------------------------------------------------------
if [[ ! -d "${BUILD_DIR}" ]]; then
    echo "==> Creating build directory..."
    (cd "${GENODE_DIR}" && ./tool/create_builddir x86_64)
fi

echo "==> Enabling repos/world in build.conf..."
sed -i \
    's|^#REPOSITORIES += .*world.*|REPOSITORIES += $(GENODE_DIR)/repos/world|' \
    "${BUILD_DIR}/etc/build.conf"

# --- build -------------------------------------------------------------------
echo "==> Building Sculpt OS image with qr_diag (this may take 15–60 min)..."
echo "    First run fetches ~300 MB of depot packages; subsequent runs are faster."

make -C "${BUILD_DIR}" run/sculpt_qr KERNEL=hw BOARD=pc \
    RUN_OPT="--include boot_dir/hw --include image/iso"

RAW_ISO="${BUILD_DIR}/var/run/sculpt_qr.iso"
if [[ ! -f "${RAW_ISO}" ]]; then
    echo "ERROR: Build succeeded but ISO not found at ${RAW_ISO}" >&2
    exit 1
fi

cp "${RAW_ISO}" "${OUT_ISO}"
echo ""
echo "==> Done. ISO written to: ${OUT_ISO}"
echo ""
echo "Boot in QEMU (trigger failure with -device virtio-net-pci):"
echo "  qemu-system-x86_64 -m 512 -cdrom ${OUT_ISO} \\"
echo "    -machine q35 -device virtio-net-pci -serial stdio -no-reboot"
echo ""
echo "Or in UTM: Emulate → x86_64 → Q35 → UEFI → point at the ISO."
echo "Add a VirtIO network adapter in VM settings to trigger a driver failure."
