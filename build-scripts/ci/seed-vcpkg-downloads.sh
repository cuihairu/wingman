#!/usr/bin/env bash
set -euo pipefail

# Pre-seed the vcpkg source tarball download cache (sourceforge single-point bypass).
#
# Background (2026-10-01 CI red): in the vcpkg dependency graph of cpp-linux-python-tests,
# python3 -> libuuid goes through vcpkg_from_sourceforge. During the sourceforge incident
# window the origin returned 522 and all ~20 mirrors served bad content (unexpected
# hash); configure's 3 retries all failed — the job stayed red. The repo has no
# ExternalProject/FetchContent; the corresponding hash-pinning mechanism is the vcpkg
# port's SHA512 (built into vcpkg_from_sourceforge, fixed via builtin-baseline). What
# this script adds is the "pre-cache" leg: place the vendored tarball into the vcpkg
# downloads directory. Before downloading, vcpkg checks the local file and re-verifies
# it against the portfile's SHA512 — on a hit, zero network.
# (Locally verified: vcpkg install libuuid --no-downloads passes with network disabled.)
#
# Supply-chain policy: manifest hashes stay in sync with the SHA512 of the portfile
# matching the vcpkg baseline (vcpkg.json builtin-baseline), and vcpkg independently
# re-verifies once at install time — a verification failure here or tampered vendor
# content gets stopped before the build starts. If a baseline upgrade changes a port
# hash: update the files in vcpkg-downloads/ and the manifest (take the pinned SHA512
# from the new portfile). When adding another fragile source (other
# vcpkg_from_sourceforge dependencies): put the file into vcpkg-downloads/ and append
# `sha512sum <file> >> sha512.manifest`.

seed_dir="$(cd "$(dirname "$0")" && pwd)/vcpkg-downloads"
vcpkg_root="${VCPKG_ROOT:-$PWD/vcpkg}"
downloads_dir="$vcpkg_root/downloads"

manifest="$seed_dir/sha512.manifest"
if [ ! -f "$manifest" ]; then
    echo "error: seed manifest not found: $manifest" >&2
    exit 1
fi

# Verify first, copy second: fail immediately if vendor content does not match the
# manifest; unverified bytes never enter the cache
(cd "$seed_dir" && sha512sum --check --strict sha512.manifest)

mkdir -p "$downloads_dir"
copied=0
shopt -s nullglob
for entry in "$seed_dir"/*; do
    base="$(basename "$entry")"
    if [ "$base" = "sha512.manifest" ]; then
        continue
    fi
    cp -f "$entry" "$downloads_dir/$base"
    echo "seeded: $downloads_dir/$base"
    copied=$((copied + 1))
done
shopt -u nullglob

echo "seeded $copied file(s) into $downloads_dir (sourceforge SPOF bypass)"
