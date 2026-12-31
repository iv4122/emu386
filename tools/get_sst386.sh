#!/bin/sh
# Downloads the single-step tests recorded on a real 386EX (about 600 MB).
# https://github.com/SingleStepTests/80386, data in the public domain.
set -e
dir=${1:-$HOME/ext/sst386}
[ -d "$dir/v1_ex_real_mode" ] && { echo "already there: $dir"; exit 0; }
mkdir -p "$(dirname "$dir")"
git clone --depth 1 https://github.com/SingleStepTests/80386 "$dir"
