#!/usr/bin/env bash
# Build a Bounce disk image that other Macs accept (B6.5, D64), in two steps:
#   tools/release/build.sh  the VST3, the AU and the standalone app, universal, unsigned;
#   tools/release/sign.sh   sign them with your Developer ID and make the disk image,
#                           with --notarise also notarised by Apple and stapled.
#
# Usage: tools/release/release.sh [--notarise] [label]
#   without --notarise: build, sign and make the disk image locally; nothing leaves this Mac.
#   --notarise:         also send the bundles and the disk image to Apple (a few minutes each).
#   label:              optional, added to the file name (e.g. beta).
# Signing needs are listed in tools/release/sign.sh.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

sign_args=()
build_args=()
for a in "$@"; do
    case "${a}" in
        --notarise|--notarize) sign_args+=(--notarise) ;;
        -h|--help) sed -n '2,11p' "${BASH_SOURCE[0]}"; exit 0 ;;
        -*) printf 'error: unknown option %s\n' "${a}" >&2; exit 1 ;;
        *) build_args+=("${a}") ;;
    esac
done

/bin/bash "${HERE}/build.sh" ${build_args[@]+"${build_args[@]}"}
/bin/bash "${HERE}/sign.sh" ${sign_args[@]+"${sign_args[@]}"}
