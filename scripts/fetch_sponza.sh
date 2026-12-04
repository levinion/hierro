#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
destination="${repo_root}/examples/assets/sponza"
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

if [[ -f "${destination}/Sponza.gltf" && "${force}" -eq 0 ]]; then
  printf 'Sponza assets already exist at %s (use --force to re-download)\n' "${destination}"
  exit 0
fi

temporary="$(mktemp -d)"
trap 'rm -rf "${temporary}"' EXIT
mkdir -p "${temporary}/source"

printf 'Fetching Khronos Sponza glTF assets...\n'
git clone --filter=blob:none --sparse --depth 1 \
  https://github.com/KhronosGroup/glTF-Sample-Assets.git \
  "${temporary}/source" >/dev/null
git -C "${temporary}/source" sparse-checkout set Models/Sponza/glTF >/dev/null

source_dir="${temporary}/source/Models/Sponza/glTF"
if [[ ! -f "${source_dir}/Sponza.gltf" ]]; then
  printf 'error: Khronos repository did not provide %s/Sponza.gltf\n' "${source_dir}" >&2
  exit 1
fi

rm -rf "${destination}"
mkdir -p "${destination}"
cp -R "${source_dir}/." "${destination}/"
printf 'Sponza assets installed at %s\n' "${destination}"
