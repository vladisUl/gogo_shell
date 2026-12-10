#!/usr/bin/env bash
# Install GOGO into the current user's home. No sudo or global library changes.
set -euo pipefail

tag=b12810
commit=ca123ba76311290ec6ab041dd2058fed8d9f03d2
model_name=dale-0.8b-1.0.0-Q4_K_M.gguf
model_sha=8738d2535680cf7b8227001013a0ba6e6b2a4c8e8f3d149fd181c17cb96e2d3d
model_repo=https://huggingface.co/manuelgscom/dale-0.8b-GGUF
model_rev=7b0718dca0ef3fc2d9067066823b29239de3a849
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
[[ -v HOME && -n $HOME ]] || { echo 'HOME is not set' >&2; exit 1; }
data="$HOME/.local/share"
root="$data/gogo"
bin="$HOME/.local/bin"
link="$bin/gogo"
external_model=
local_src=${GOGO_LLAMA_SRC:-}

die() { printf 'GOGO: %s\n' "$*" >&2; exit 1; }
usage() {
    echo 'Usage: ./install.sh [--model /path/to/dale-0.8b-1.0.0-Q4_K_M.gguf]'
    echo 'Optional: GOGO_LLAMA_SRC=/path/to/b12810/source ./install.sh (locally built shared libraries)'
}
case $# in
    0) ;;
    1) if [[ $1 == --help || $1 == -h ]]; then usage; exit 0; fi; usage >&2; exit 2 ;;
    2) [[ $1 == --model ]] || die 'Unknown option'; external_model=$2 ;;
    *) usage >&2; exit 2 ;;
esac

[[ $(uname -s) == Linux ]] || die 'Linux (including WSL2) is required.'
case $(uname -m) in
    aarch64|arm64)
        arch=arm64
        min_glibc=2.39
        archive_sha=993d6b073e097bc987d2a34dbc49bab47f79eb2470339c15e34aba3f28aa44d9 ;;
    x86_64|amd64)
        arch=x64
        min_glibc=2.35
        archive_sha=63b94be37dcc34cb4933554d4f998e9649841b23da7ffc71d1f66d63762464d7 ;;
    *) die "Unsupported architecture: $(uname -m)" ;;
esac
if [[ -z $local_src ]]; then
    glibc=$(getconf GNU_LIBC_VERSION 2>/dev/null) ||
        die 'Cannot detect glibc. Official libraries require glibc; see README for a local build.'
    if [[ $glibc =~ ^glibc[[:space:]]+([0-9]+)\.([0-9]+)$ ]]; then
        major=${BASH_REMATCH[1]}
        minor=${BASH_REMATCH[2]}
    else
        die "Cannot determine glibc version: $glibc"
    fi
    required_minor=${min_glibc#*.}
    if (( major < 2 || (major == 2 && minor < required_minor) )); then
        die "Official $arch libraries require glibc >= $min_glibc (found $glibc). Build llama.cpp $tag yourself and set GOGO_LLAMA_SRC as described in README. No downloads performed."
    fi
else
    command -v git >/dev/null || die "Git is required to verify the local llama.cpp source."
    local_src=$(realpath -e -- "$local_src") || die "Local llama.cpp source directory not found."
    local_commit=$(git -C "$local_src" rev-parse HEAD 2>/dev/null) || die "GOGO_LLAMA_SRC must point to a llama.cpp Git checkout."
    [[ $local_commit == "$commit" ]] || die "Local llama.cpp must be $tag ($commit)."
    [[ -f $local_src/include/llama.h && -e $local_src/build/bin/libllama.so && -e $local_src/build/bin/libggml.so ]] ||
        die "Local build/bin shared libraries are missing. See README for the required build options."
fi
for tool in cc make pkg-config curl sha256sum tar find realpath ldd; do
    command -v "$tool" >/dev/null || die "Missing prerequisite: $tool. See README."
done
pkg-config --atleast-version=0.15 json-c || die 'Install json-c development headers (>= 0.15).'
pkg-config --exists readline || die 'Install GNU Readline development headers (libreadline-dev on Debian/Ubuntu).'
[[ ! -e $root && ! -L $root ]] || die "Installation already exists at $root. Uninstall it first."
[[ ! -e $link && ! -L $link ]] || die "Will not overwrite existing $link."

mkdir -p -- "$data" "$bin"
umask 077
stage=$(mktemp -d "$data/.gogo-install.XXXXXXXX")
tmp=
cleanup() {
    if [[ -n $tmp ]]; then rm -rf -- "$tmp"; fi
    if [[ -n $stage ]]; then rm -rf -- "$stage"; fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
tmp=$(mktemp -d)
mkdir -p -- "$stage"/{include,lib,models,licenses} "$tmp/release"

download() {
    curl --fail --location --retry 3 --connect-timeout 20 --proto '=https' --proto-redir '=https' --output "$2" "$1"
}
verify() {
    printf '%s  %s\n' "$1" "$2" | sha256sum --check --status || die "SHA256 mismatch: $2"
}

if [[ -n $local_src ]]; then
    echo "Using locally built llama.cpp $tag from $local_src..."
    libdir="$local_src/build/bin"
else
    archive="llama-$tag-bin-ubuntu-$arch.tar.gz"
    echo "Downloading pinned llama.cpp $tag ($arch)..."
    download "https://github.com/ggml-org/llama.cpp/releases/download/$tag/$archive" "$tmp/$archive"
    verify "$archive_sha" "$tmp/$archive"
    tar -xzf "$tmp/$archive" -C "$tmp/release"
    libfile=$(find "$tmp/release" -type f -name 'libllama.so.*' -print -quit)
    [[ -n $libfile ]] || die 'libllama not found in release archive.'
    libdir=$(dirname -- "$libfile")
fi
# Copy only the runtime libraries; retain symlinks and every CPU variant.
cp -a -- "$libdir"/libllama.so* "$libdir"/libggml.so* \
    "$libdir"/libggml-base.so* "$libdir"/libggml-cpu*.so* "$stage/lib/"
[[ -e $stage/lib/libllama.so && -e $stage/lib/libggml.so ]] || die 'Incomplete runtime library bundle.'

echo "Preparing matching C headers..."
raw="https://raw.githubusercontent.com/ggml-org/llama.cpp/$commit"
if [[ -n $local_src ]]; then
    cp -- "$local_src/LICENSE" "$stage/licenses/llama.cpp-LICENSE"
    cp -- "$local_src/include/llama.h" "$stage/include/llama.h"
    for header in ggml.h ggml-cpu.h ggml-backend.h ggml-alloc.h ggml-opt.h gguf.h; do
        cp -- "$local_src/ggml/include/$header" "$stage/include/$header"
    done
else
    download "$raw/LICENSE" "$stage/licenses/llama.cpp-LICENSE"
    download "$raw/include/llama.h" "$stage/include/llama.h"
    for header in ggml.h ggml-cpu.h ggml-backend.h ggml-alloc.h ggml-opt.h gguf.h; do
        download "$raw/ggml/include/$header" "$stage/include/$header"
    done
fi

echo 'Compiling GOGO...'
make -C "$source_dir" BUILD_DIR="$stage"
env -u LD_LIBRARY_PATH -u LD_PRELOAD "$stage/bin/gogo" --version ||
    die 'The runtime may require compatible glibc or system C++ libraries.'
deps=$(env -u LD_LIBRARY_PATH -u LD_PRELOAD ldd "$stage/bin/gogo") || die 'Cannot inspect runtime dependencies.'
if grep -q 'not found' <<< "$deps"; then
    die 'A shared-library dependency is missing.'
fi

if [[ -n $external_model ]]; then
    external_model=$(realpath -e -- "$external_model") || die 'Existing model not found.'
    [[ -f $external_model && -r $external_model ]] || die 'Existing model is not a readable file.'
    verify "$model_sha" "$external_model"
    ln -s -- "$external_model" "$stage/models/$model_name"
else
    echo 'Downloading Dale 0.8B Q4_K_M (529 MB)...'
    download "$model_repo/resolve/$model_rev/$model_name" "$stage/models/$model_name"
    verify "$model_sha" "$stage/models/$model_name"
fi
download "$model_repo/resolve/$model_rev/LICENSE" "$stage/licenses/Dale-LICENSE"

# Headers are needed at build time only.
rm -rf -- "$stage/include"
printf 'llama.cpp %s %s\nDale 0.8B Q4_K_M %s\n' "$tag" "$commit" "$model_sha" > "$stage/VERSIONS"
mv -T -- "$stage" "$root"
stage=
ln -s -- "$root/bin/gogo" "$link"

add_bash_path() {
    local file=$1
    if [[ ( -e $file || -L $file ) && ! -f $file ]]; then
        printf 'GOGO: Cannot update %s\n' "$file" >&2
        return 1
    fi
    if [[ -f $file ]] && grep -Fqx '# GOGO: user-local executables' "$file"; then
        return 0
    fi
    if ! printf '\n%s\n' '# GOGO: user-local executables' \
        'case ":$PATH:" in' \
        '    *":$HOME/.local/bin:"*) ;;' \
        '    *) export PATH="$HOME/.local/bin:$PATH" ;;' \
        'esac' >> "$file"; then
        printf 'GOGO: Cannot update %s\n' "$file" >&2
        return 1
    fi
    printf 'Configured PATH in %s\n' "$file"
}
configure_bash_path() {
    local profile
    for profile in "$HOME/.bash_profile" "$HOME/.bash_login" "$HOME/.profile"; do
        [[ -f $profile && -r $profile ]] && break
    done
    add_bash_path "$HOME/.bashrc" || return 1
    add_bash_path "$profile" || return 1
}

printf 'Installed: %s\n' "$link"
case ":$PATH:" in
    *":$bin:"*) ;;
    *) login_shell=${SHELL:-/bin/bash}
       if [[ ${login_shell##*/} == bash ]]; then
           if configure_bash_path; then
               echo "PATH configured for future Bash sessions."
           else
               echo "GOGO: Could not configure PATH completely; configure it manually." >&2
           fi
       else
           echo "Configure PATH in your shell startup file if needed."
       fi
       echo 'For this shell session, run:'
       echo 'export PATH="$HOME/.local/bin:$PATH"' ;;
esac
echo 'Try: gogo start'
echo '     gogo -c show free disk space'
echo '     gogo stop'
echo 'Default mode executes immediately; use -c to review and edit before execution.'
