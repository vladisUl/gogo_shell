#!/usr/bin/env bash
# Rebuild the managed user installation without downloading the model or libraries.
set -euo pipefail
commit=ca123ba76311290ec6ab041dd2058fed8d9f03d2
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root="$HOME/.local/share/gogo"
die() { printf 'GOGO: %s\n' "$*" >&2; exit 1; }
[[ $# == 0 ]] || die 'Usage: ./update.sh'
[[ -f $root/VERSIONS && -x $root/bin/gogo && -e $root/lib/libllama.so && -e $root/lib/libggml.so ]] ||
    die 'Managed installation not found. Use ./install.sh for a new installation.'
IFS= read -r version < "$root/VERSIONS"
[[ $version == "llama.cpp b12810 $commit" ]] ||
    die 'Installed llama.cpp version does not match this source.'
for tool in cc make pkg-config curl ldd; do
    command -v "$tool" >/dev/null || die "Missing prerequisite: $tool."
done
pkg-config --atleast-version=0.15 json-c || die 'Install libjson-c-dev (>= 0.15).'
pkg-config --exists readline || die 'Install libreadline-dev.'
if "$root/bin/gogo" status >/dev/null 2>&1; then
    die 'Stop GOGO first: gogo stop'
fi
stage=$(mktemp -d "$root/.gogo-update.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
mkdir "$stage/include"
ln -s -- "$root/lib" "$stage/lib"
raw="https://raw.githubusercontent.com/ggml-org/llama.cpp/$commit"
download() {
    curl --fail --location --retry 3 --connect-timeout 20 --proto '=https' --proto-redir '=https' --output "$2" "$1"
}
download "$raw/include/llama.h" "$stage/include/llama.h"
for header in ggml.h ggml-cpu.h ggml-backend.h ggml-alloc.h ggml-opt.h gguf.h; do
    download "$raw/ggml/include/$header" "$stage/include/$header"
done
make -C "$source_dir" BUILD_DIR="$stage"
env -u LD_LIBRARY_PATH -u LD_PRELOAD "$stage/bin/gogo" --version
deps=$(env -u LD_LIBRARY_PATH -u LD_PRELOAD ldd "$stage/bin/gogo")
if grep -q 'not found' <<< "$deps"; then
    die 'A shared-library dependency is missing.'
fi
if "$root/bin/gogo" status >/dev/null 2>&1; then
    die 'Stop GOGO before replacing the executable.'
fi
mv -fT -- "$stage/bin/gogo" "$root/bin/gogo"
printf 'Updated: %s\n' "$root/bin/gogo"
echo 'Try: gogo start; gogo -c show free disk space'
