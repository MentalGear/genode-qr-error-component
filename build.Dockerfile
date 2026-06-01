# Linux build environment for Genode + the qr_diag test image.
# Genode builds only on Linux, so macOS users run this in Docker, then copy
# the produced image out and boot it in QEMU on the Mac (see README/host steps).
#
#   docker build -f build.Dockerfile -t genode-build .
#   docker run --rm -it -v "$PWD/out:/out" genode-build
#       # inside: follow the BUILD STEPS below, then: cp build/x86_64/var/run/qr_diag.iso /out/
#
# NOTE: this needs network access to genode.org (toolchain), codeberg.org
# (sources), cdn.kernel.org + zlib.net (ports). That is exactly what the
# Anthropic sandbox blocks and your machine does not.

FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential git make gcc g++ \
      libncurses-dev expect xz-utils flex bison gperf gawk \
      e2fsprogs gdisk mtools xorriso \
      grub-pc-bin grub-efi-amd64-bin \
      qemu-system-x86 \
      python3 pkg-config autoconf wget curl ca-certificates \
      gnat \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /genode

# --- BUILD STEPS (run these inside the container) -------------------------
#
# 1) Toolchain (version 25.05). Easiest: download the prebuilt from
#    https://genode.org/download/tool-chain  (installs to /usr/local/genode/tool/25.05)
#    Deterministic alternative (slow, needs the gnat above):
#       git clone https://codeberg.org/genodelabs/genode.git .
#       ./tool/tool_chain x86          # builds GCC 14.2.0 + binutils 2.44 from source
#
# 2) Sources (canonical is Codeberg; GitHub is a mirror):
#       git clone https://codeberg.org/genodelabs/genode.git .
#
# 3) Drop the qr_diag component into a repo Genode will see, e.g.:
#       mkdir -p repos/world/src/app/qr_diag
#       cp /out/qr_diag/{main.cc,target.mk,qrcodegen.c,qrcodegen.h} \
#          repos/world/src/app/qr_diag/
#       cp /out/qr_diag/qr_diag.run repos/world/run/
#
# 4) Build dir + enable the repos you need:
#       ./tool/create_builddir x86_64
#       cd build/x86_64
#       sed -i 's|^#REPOSITORIES += .*world.*|REPOSITORIES += $(GENODE_DIR)/repos/world|' etc/build.conf
#       # ensure these are enabled in etc/build.conf:
#       #   REPOSITORIES += $(GENODE_DIR)/repos/{base-hw,base,os,demo,libports,dde_linux,pc,gems,world}
#       cd ../..
#
# 5) Prepare the third-party ports the scenario pulls in (needs upstream net):
#       ./tool/ports/prepare_port zlib            # qr_diag deflate
#       ./tool/ports/prepare_port dde_linux       # only if you add usb_host/usb_hid
#
# 6) Build + emit a bootable ISO (easiest to boot in QEMU). KERNEL=hw avoids
#    the nested-virtualization problem NOVA hits under macOS HVF (see host steps).
#       make -C build/x86_64 run/qr_diag KERNEL=hw BOARD=pc \
#            RUN_OPT="--include image/iso" \
#            --no-print-directory
#    Output: build/x86_64/var/run/qr_diag.iso   (well under 25 MB for this scenario)
#
#    For a sized RAW disk instead of ISO:
#       ... RUN_OPT="--include image/disk --image-disk_size 25"  -> qr_diag.img
#
# 7) Copy it out for the host:
#       cp build/x86_64/var/run/qr_diag.iso /out/
# --------------------------------------------------------------------------

CMD ["/bin/bash"]
