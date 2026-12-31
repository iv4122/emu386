#!/bin/sh
# Gets test386.asm, a CPU test for the privileged parts of the 386 (GPL-3, 4 MB). Used by tests/test386.
set -e
dir=${1:-$HOME/ext/test386}
[ -d "$dir" ] || git clone -q https://github.com/barotto/test386.asm "$dir"
git -C "$dir" checkout -q cfd052d1e64d5375dea5a681c1eadeed64ceda2c
