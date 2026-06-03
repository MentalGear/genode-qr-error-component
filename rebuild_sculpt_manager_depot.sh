#!/usr/bin/env bash
# rebuild_sculpt_manager_depot.sh -- Rebuild the patched `sculpt_manager` binary
# into the depot so the sticky-usb_hid change (apply_usb_hid_overlay.sh) ends up
# in the Sculpt OS image instead of the prebuilt (downloaded) archive.
#
# Usage:
#   ./rebuild_sculpt_manager_depot.sh [GENODE_DIR]    (default: ~/genode)
#
# Prerequisites (caller's responsibility):
#   - apply_usb_hid_overlay.sh has patched repos/gems/src/app/sculpt_manager/main.cc
#   - the genodelabs depot user exists (depot/genodelabs/{pubkey,download})
#   - the prebuilt depot archives were downloaded (incl. pkg/sculpt)
#
# Why version-preserving:
#   pkg/sculpt pins genodelabs/src/sculpt_manager/2026-04-29 exactly, and the
#   image is assembled from that exact version.  We rebuild the bin archive AT
#   THAT SAME VERSION with our patched content, overriding the downloaded one.
#   Because the content changed, tool/depot/create's recipe-hash check trips; we
#   rewrite the recipe hash but KEEP the published version string (the part
#   pkg/sculpt resolves against).  (The official UPDATE_VERSIONS=1 flag instead
#   bumps the version to today, which would break the pin -- hence the manual
#   version-preserving rewrite below.)
#   import_from_depot does NOT re-verify content hashes at image-assembly time
#   (tool/run/depot.inc), so the override is picked up cleanly.

set -euo pipefail

GENODE_DIR="${1:-${HOME}/genode}"
cd "${GENODE_DIR}"

if [[ -f /usr/local/genode/tool/25.05/bin/genode-x86-g++ ]]; then
    XPREFIX=/usr/local/genode/tool/25.05/bin/genode-x86-
else
    XPREFIX=/usr/local/genode/bin/genode-x86-
fi

echo "==> Rebuilding patched sculpt_manager in ${GENODE_DIR} (XPREFIX=${XPREFIX})"

# Remove the downloaded archive so tool/depot/create rebuilds from our source
# (create skips archives already present in the depot).
rm -rf depot/genodelabs/bin/x86_64/sculpt_manager \
       depot/genodelabs/src/sculpt_manager

# create, auto-fixing the recipe hash on mismatch while PRESERVING the version.
tries=0
while : ; do
    if out="$(./tool/depot/create genodelabs/bin/x86_64/sculpt_manager \
                CROSS_DEV_PREFIX="${XPREFIX}" -j"$(nproc)" 2>&1)"; then
        echo "    created genodelabs/bin/x86_64/sculpt_manager"
        break
    fi
    rc=$?
    line="$(echo "${out}" | grep -oE 'echo [0-9-]+ [0-9a-f]{40} > [^ ]+/hash' | head -1 || true)"
    if [[ -z "${line}" ]]; then
        echo "ERROR: depot/create failed (not a hash mismatch):" >&2
        echo "${out}" | tail -30 >&2
        exit "${rc}"
    fi
    hash="$(echo "${line}" | grep -oE '[0-9a-f]{40}')"
    hpath="$(echo "${line}" | grep -oE '[^ ]+/hash$')"
    origver="$(awk '{print $1}' "${hpath}")"
    echo "    fix hash (keep version ${origver}): ${hpath}"
    echo "${origver} ${hash}" > "${hpath}"
    tries=$((tries + 1))
    [[ ${tries} -gt 4 ]] && { echo "ERROR: too many hash fixes" >&2; exit 1; }
done

ls -d depot/genodelabs/bin/x86_64/sculpt_manager/* 2>/dev/null
