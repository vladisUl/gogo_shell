#!/usr/bin/env bash
set -euo pipefail
[[ -v HOME && -n $HOME ]] || { echo 'HOME is not set' >&2; exit 1; }
root="$HOME/.local/share/gogo"
link="$HOME/.local/bin/gogo"

if [[ ! -d $root || -L $root || ! -f $root/VERSIONS || ! -x $root/bin/gogo ]]; then
    echo 'No GOGO installation managed by this installer was found.' >&2
    exit 1
fi
if "$root/bin/gogo" status >/dev/null 2>&1; then
    echo "GOGO is running. Stop it first: $root/bin/gogo stop" >&2
    exit 1
fi
# Never remove another application's launcher or a user-supplied external model.
if [[ -L $link && $(readlink -- "$link") == "$root/bin/gogo" ]]; then
    rm -- "$link"
fi
rm -rf -- "$root"
echo 'GOGO uninstalled.'
