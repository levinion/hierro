#!/usr/bin/env bash
# Optional: downloads the Khronos Fox sample used to exercise skinning.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
destination="${repo_root}/examples/assets/fox/Fox.glb"
url="https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models/Fox/glTF-Binary/Fox.glb"
force=0

for argument in "$@"; do
  case "${argument}" in
    --force) force=1 ;;
    -h|--help)
      printf 'usage: %s [--force]\n' "$0"
      exit 0
      ;;
    *)
      printf 'unknown argument: %s\n' "${argument}" >&2
      exit 2
      ;;
  esac
done

if [[ -f "${destination}" && "${force}" -eq 0 ]]; then
  printf 'Fox.glb already exists at %s (use --force to re-download)\n' "${destination}"
  exit 0
fi

mkdir -p "$(dirname "${destination}")"
temporary="$(mktemp)"
trap 'rm -f "${temporary}"' EXIT

printf 'Fetching Khronos Fox glTF binary...\n'
if command -v curl >/dev/null 2>&1; then
  curl -L --fail --silent --show-error "${url}" -o "${temporary}"
elif command -v wget >/dev/null 2>&1; then
  wget -q "${url}" -O "${temporary}"
else
  printf 'error: curl or wget is required to download Fox.glb\n' >&2
  exit 1
fi

cp "${temporary}" "${destination}"
printf 'Fox assets installed at %s\n' "${destination}"
