#!/usr/bin/env bash
# build_sculpt_iso.sh -- Build a real Sculpt 26.04 OS image with qr_diag embedded.
#
# The resulting ISO boots a complete Sculpt desktop on x86-64.  qr_diag starts
# automatically and displays a QR code whenever a runtime child fails or an
# unrecognised hardware device is present — no keyboard or mouse required.
#
# Usage:
#   ./build_sculpt_iso.sh [OPTIONS]
#
# Options:
#   --genode-dir DIR   Path to Genode sculpt-26.04 sources  (default: ~/genode)
#   --build-dir DIR    Path to x86_64 build directory (default: ~/genode/build/x86_64)
#   --out PATH         Output ISO path                (default: ./sculpt_qr.iso)
#   --skip-setup       Skip auto-install of packages, toolchain, and sources
#
# The script auto-bootstraps missing prerequisites on Ubuntu 22.04 / 24.04:
#   - apt packages (build tools, grub, xorriso, ...)
#   - Genode toolchain 25.05 → /usr/local/genode
#   - Genode sculpt-26.04 sources   → ~/genode  (shallow clone)
#
# First run downloads ~300 MB of Sculpt depot packages from depot.genode.org.
# Subsequent runs reuse the local depot cache and finish in ~15 min.
#
# Flash to USB after build:
#   # macOS
#   diskutil unmountDisk /dev/diskN
#   sudo dd if=sculpt_qr.iso of=/dev/rdiskN bs=1m && sync
#
#   # Linux
#   sudo dd if=sculpt_qr.iso of=/dev/sdX bs=1M status=progress && sync

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
GENODE_DIR="${HOME}/genode"
BUILD_DIR=""
OUT_ISO="${PWD}/sculpt_qr.iso"
SKIP_SETUP=0

TOOLCHAIN_URL="https://codeberg.org/genodelabs/genode/releases/download/25.05/genode-toolchain-25.05-ubuntu-24.04.tar.xz"
GENODE_REPO="https://codeberg.org/genodelabs/genode.git"
GENODE_TAG="sculpt-26.04"

# --- argument parsing ---------------------------------------------------------
while [[ $# -gt 0 ]]; do
    case "$1" in
        --genode-dir)  GENODE_DIR="$2"; shift 2 ;;
        --build-dir)   BUILD_DIR="$2";  shift 2 ;;
        --out)         OUT_ISO="$2";    shift 2 ;;
        --skip-setup)  SKIP_SETUP=1;    shift   ;;
        -h|--help)
            sed -n '2,/^set -/p' "$0" | grep '^#' | sed 's/^# \{0,1\}//'
            exit 0 ;;
        *) echo "ERROR: Unknown option: $1" >&2; exit 1 ;;
    esac
done

BUILD_DIR="${BUILD_DIR:-${GENODE_DIR}/build/x86_64}"

echo "==> Genode dir : ${GENODE_DIR}"
echo "==> Build dir  : ${BUILD_DIR}"
echo "==> Output ISO : ${OUT_ISO}"

# =============================================================================
# BOOTSTRAP — install packages, toolchain, sources if missing
# =============================================================================
if [[ "${SKIP_SETUP}" -eq 0 ]]; then

    # --- apt packages ---------------------------------------------------------
    PKGS=(
        build-essential git make gcc g++
        libncurses-dev expect xz-utils flex bison gperf gawk
        e2fsprogs gdisk mtools dosfstools xorriso
        grub-pc-bin grub-efi-amd64-bin
        wget ca-certificates gnat
    )
    MISSING=()
    for pkg in "${PKGS[@]}"; do
        dpkg -s "$pkg" &>/dev/null || MISSING+=("$pkg")
    done
    if [[ ${#MISSING[@]} -gt 0 ]]; then
        echo "==> Installing missing packages: ${MISSING[*]}"
        sudo apt-get update -qq
        sudo apt-get install -y --no-install-recommends "${MISSING[@]}"
    else
        echo "==> Packages: all present"
    fi

    # --- Genode toolchain -----------------------------------------------------
    if [[ ! -f /usr/local/genode/bin/genode-x86-g++ ]]; then
        echo "==> Downloading Genode toolchain 25.05 (~200 MB)..."
        sudo mkdir -p /usr/local/genode
        sudo chown "$USER" /usr/local/genode
        wget -q --show-progress "${TOOLCHAIN_URL}" -O /tmp/genode-toolchain.tar.xz
        echo "==> Extracting toolchain..."
        sudo tar xPf /tmp/genode-toolchain.tar.xz
        rm /tmp/genode-toolchain.tar.xz
    else
        echo "==> Toolchain: already installed"
    fi

    # --- Genode sources -------------------------------------------------------
    if [[ ! -d "${GENODE_DIR}/.git" ]]; then
        echo "==> Cloning Genode ${GENODE_TAG} sources (~500 MB shallow clone)..."
        git clone --depth 1 --branch "${GENODE_TAG}" "${GENODE_REPO}" "${GENODE_DIR}"
    else
        CURRENT_TAG="$(git -C "${GENODE_DIR}" describe --tags 2>/dev/null || echo unknown)"
        echo "==> Genode sources: already cloned (${CURRENT_TAG})"
    fi

fi  # SKIP_SETUP

# =============================================================================
# SANITY CHECKS
# =============================================================================
if [[ ! -d "${GENODE_DIR}" ]]; then
    echo "ERROR: Genode sources not found at ${GENODE_DIR}" >&2; exit 1
fi
if [[ ! -f /usr/local/genode/bin/genode-x86-g++ ]]; then
    echo "ERROR: Genode toolchain not found at /usr/local/genode" >&2; exit 1
fi
if [[ ! -d "${GENODE_DIR}/repos/world" ]]; then
    echo "ERROR: repos/world not found in ${GENODE_DIR}" >&2; exit 1
fi

# =============================================================================
# INSTALL qr_diag SOURCES INTO WORLD REPO
# =============================================================================
WORLD_REPO="${GENODE_DIR}/repos/world"
echo "==> Installing qr_diag sources..."
cp -r "${SCRIPT_DIR}/src/app"    "${WORLD_REPO}/"
cp -r "${SCRIPT_DIR}/src/server" "${WORLD_REPO}/"
mkdir -p "${WORLD_REPO}/run"
cp "${SCRIPT_DIR}/run/"*.run "${WORLD_REPO}/run/"
mkdir -p "${WORLD_REPO}/sculpt/option"
cp -r "${SCRIPT_DIR}/sculpt/." "${WORLD_REPO}/sculpt/"

# =============================================================================
# DEPOT USER (genodelabs pubkey + download URL)
# =============================================================================
echo "==> Configuring genodelabs depot user..."
DEPOT_USER="${GENODE_DIR}/depot/genodelabs"
mkdir -p "${DEPOT_USER}"
PUBKEY_SRC="${GENODE_DIR}/repos/gems/sculpt/depot/genodelabs/pubkey"
DOWNLOAD_SRC="${GENODE_DIR}/repos/gems/sculpt/depot/genodelabs/download"
[[ -f "${PUBKEY_SRC}" ]]   && cp "${PUBKEY_SRC}"   "${DEPOT_USER}/pubkey"
[[ -f "${DOWNLOAD_SRC}" ]] && cp "${DOWNLOAD_SRC}" "${DEPOT_USER}/download"
if [[ ! -f "${DEPOT_USER}/pubkey" ]]; then
    echo "WARNING: genodelabs pubkey not found — depot signature verification may fail" >&2
fi

# =============================================================================
# BUILD DIRECTORY
# =============================================================================
if [[ ! -d "${BUILD_DIR}" ]]; then
    echo "==> Creating build directory..."
    (cd "${GENODE_DIR}" && ./tool/create_builddir x86_64)
fi

echo "==> Enabling all repos (Genode wildcard scanning ignores non-existent paths)..."
sed -i 's|^#REPOSITORIES += |REPOSITORIES += |' "${BUILD_DIR}/etc/build.conf"
# world repo holds qr_diag sources + sculpt overlay; append if not already present
grep -q 'repos/world' "${BUILD_DIR}/etc/build.conf" || \
    echo 'REPOSITORIES += $(GENODE_DIR)/repos/world' >> "${BUILD_DIR}/etc/build.conf"

# =============================================================================
# BUILD
# =============================================================================
echo ""
echo "==> Building Sculpt OS image with qr_diag..."
echo "    First run: ~60 min (fetches ~300 MB depot packages + builds kernel)"
echo "    Subsequent runs: ~15 min (depot cached)"
echo ""

# Create depot archives that cannot be downloaded from depot.genode.org.
# - pkg/* archives: fast (just recipe metadata files)
# - bin/x86_64/base-hw-pc: compiles the hw kernel (~15 min, once)
echo "==> Creating required depot archives (base-hw-pc must be built from source)..."
if [[ -f /usr/local/genode/tool/25.05/bin/genode-x86-g++ ]]; then
    XPREFIX=/usr/local/genode/tool/25.05/bin/genode-x86-
else
    XPREFIX=/usr/local/genode/bin/genode-x86-
fi
(cd "${GENODE_DIR}" && ./tool/depot/create \
    genodelabs/pkg/x86_64/acpica \
    genodelabs/pkg/x86_64/black_hole \
    genodelabs/pkg/x86_64/bsd_audio \
    genodelabs/pkg/x86_64/dbg_download \
    genodelabs/pkg/x86_64/pc_i2c_hid \
    genodelabs/pkg/x86_64/recall_fs \
    genodelabs/pkg/x86_64/record_play_mixer \
    genodelabs/pkg/x86_64/sculpt \
    genodelabs/pkg/x86_64/sculpt_drivers-pc \
    genodelabs/pkg/x86_64/system_clock-pc \
    genodelabs/pkg/x86_64/trace_logger \
    genodelabs/bin/x86_64/base-hw-pc \
    CROSS_DEV_PREFIX="${XPREFIX}")

make -C "${BUILD_DIR}" run/sculpt_qr KERNEL=hw BOARD=pc \
    RUN_OPT="--include boot_dir/hw --include image/iso"

RAW_ISO="${BUILD_DIR}/var/run/sculpt_qr.iso"
if [[ ! -f "${RAW_ISO}" ]]; then
    echo "ERROR: Build succeeded but ISO not found at ${RAW_ISO}" >&2; exit 1
fi

cp "${RAW_ISO}" "${OUT_ISO}"

# =============================================================================
# DONE
# =============================================================================
SIZE_MB=$(( $(wc -c < "${OUT_ISO}") / 1024 / 1024 ))
echo ""
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
echo "  Done. ISO written to: ${OUT_ISO}  (${SIZE_MB} MB)"
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
echo ""
echo "Flash to USB:"
echo "  macOS : diskutil unmountDisk /dev/diskN"
echo "          sudo dd if=${OUT_ISO} of=/dev/rdiskN bs=1m && sync"
echo "  Linux : sudo dd if=${OUT_ISO} of=/dev/sdX bs=1M status=progress && sync"
echo ""
echo "QEMU test (virtio-net-pci triggers a driver failure → QR appears):"
echo "  qemu-system-x86_64 -m 512 -cdrom ${OUT_ISO} \\"
echo "    -machine q35 -device virtio-net-pci -serial stdio -no-reboot"
echo ""
echo "UTM: Emulate → x86_64 → Q35 → UEFI → load ISO."
echo "     Add a VirtIO NIC in VM settings to trigger a failure."
