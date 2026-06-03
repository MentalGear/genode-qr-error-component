#!/usr/bin/env bash
# rebuild_usb_hid_depot.sh -- Rebuild the depot binaries that the usb_hid
# always-on + bcm5974 overlay touches, so the patched sources end up in the
# Sculpt OS image instead of the prebuilt (downloaded) archives.
#
# Usage:
#   ./rebuild_usb_hid_depot.sh [GENODE_DIR]
#     GENODE_DIR  Genode source tree (default: ~/genode)
#
# Prerequisites (the caller is responsible for these):
#   - apply_usb_hid_overlay.sh has already patched the source tree
#   - the `linux` port is prepared      (tool/ports/prepare_port linux)
#   - the genodelabs depot user exists   (depot/genodelabs/{pubkey,download})
#   - the prebuilt depot archives were downloaded (tool/depot/download ...)
#
# Why this is needed:
#   pkg/sculpt pins  genodelabs/src/sculpt_manager/2026-04-29  and
#   pkg/sculpt_drivers-pc pins  genodelabs/src/usb_hid/2026-04-16 .
#   The image is assembled from those EXACT versions, so we must rebuild the
#   bin archives AT THOSE SAME VERSIONS with our patched content -- overriding
#   the downloaded ones.  Because the content changed, tool/depot/create's
#   recipe-hash check trips; we update the recipe hash while KEEPING the
#   published version number (the part pkg/sculpt resolves against).
#
# Affected recipes (all rebuilt at their original version):
#   repos/gems/recipes/src/sculpt_manager        (main.cc edit)
#   repos/dde_linux/recipes/src/usb_hid          (source.list: +bcm5974.c)
#   repos/dde_linux/recipes/api/virt_linux       (target.inc + mirrored bcm5974.c)

set -euo pipefail

GENODE_DIR="${1:-${HOME}/genode}"
cd "${GENODE_DIR}"

# Cross toolchain prefix (matches build_sculpt_iso.sh / the workflow).
if [[ -f /usr/local/genode/tool/25.05/bin/genode-x86-g++ ]]; then
    XPREFIX=/usr/local/genode/tool/25.05/bin/genode-x86-
else
    XPREFIX=/usr/local/genode/bin/genode-x86-
fi
JOBS="$(nproc)"

echo "==> Rebuilding patched depot binaries in ${GENODE_DIR} (XPREFIX=${XPREFIX})"

# Run `tool/depot/create` for the given archive target(s); if it fails because
# a recipe hash is "out of date" (our edits changed the content), rewrite the
# hash file -- preserving the ORIGINAL version string -- and retry.  This keeps
# the version that pkg/sculpt pins while accepting our new content.
depot_create_hashfix() {  # depot_create_hashfix <archive-target>
    local target="$1"
    local tries=0 out rc line hash hpath origver
    while : ; do
        if out="$(./tool/depot/create "${target}" \
                    CROSS_DEV_PREFIX="${XPREFIX}" -j"${JOBS}" 2>&1)"; then
            echo "    created ${target}"
            return 0
        fi
        rc=$?
        line="$(echo "${out}" | grep -oE 'echo [0-9-]+ [0-9a-f]{40} > [^ ]+/hash' | head -1 || true)"
        if [[ -z "${line}" ]]; then
            echo "ERROR: depot/create failed for ${target} (not a hash mismatch):" >&2
            echo "${out}" | tail -30 >&2
            return "${rc}"
        fi
        hash="$(echo "${line}" | grep -oE '[0-9a-f]{40}')"
        hpath="$(echo "${line}" | grep -oE '[^ ]+/hash$')"
        origver="$(awk '{print $1}' "${hpath}")"
        echo "    fix hash (keep version ${origver}): ${hpath}"
        echo "${origver} ${hash}" > "${hpath}"
        tries=$((tries + 1))
        if [[ ${tries} -gt 6 ]]; then
            echo "ERROR: too many hash fixes for ${target}, giving up" >&2
            return 1
        fi
    done
}

# Remove the prebuilt/downloaded archives so create rebuilds from our sources
# (create skips archives already present in the depot).
echo "--> sculpt_manager (usb_hid always-on)"
rm -rf depot/genodelabs/bin/x86_64/sculpt_manager \
       depot/genodelabs/src/sculpt_manager
depot_create_hashfix genodelabs/bin/x86_64/sculpt_manager

echo "--> usb_hid + virt_linux (bcm5974 trackpad)"
rm -rf depot/genodelabs/bin/x86_64/usb_hid \
       depot/genodelabs/src/usb_hid \
       depot/genodelabs/api/virt_linux
depot_create_hashfix genodelabs/bin/x86_64/usb_hid

echo "==> Patched depot binaries rebuilt:"
ls -d depot/genodelabs/bin/x86_64/sculpt_manager/* depot/genodelabs/bin/x86_64/usb_hid/* 2>/dev/null
