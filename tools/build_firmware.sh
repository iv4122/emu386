#!/bin/sh
# Builds firmware/bios.bin, bios-nt.bin, vgabios.bin and vgabios-cirrus.bin from the SeaBIOS sources (LGPL-3),
# with the changes in firmware/*.patch.
# Needs gcc, make, python3 and iasl (package acpica-tools). The result is in git, so this is only for updates.
version=rel-1.17.0
commit=b52ca86e094d19b58e2304417787e96b940e39c6
here=$(cd "$(dirname "$0")/.." && pwd)
src=${1:-$HOME/ext/seabios/src}
[ -d "$src" ] || git clone -q --depth 1 --branch $version https://github.com/coreboot/seabios "$src" || exit 1
[ "$(git -C "$src" rev-parse HEAD)" = $commit ] || { echo "$src is not $version"; exit 1; }
export SOURCE_DATE_EPOCH=0
export GIT_AUTHOR_DATE='2000-01-01T00:00:00Z' GIT_COMMITTER_DATE='2000-01-01T00:00:00Z'
build() {  # NAME RESULT PATCHES...
    name=$1 result=$2; shift 2
    work=$(mktemp -d) && cp -r "$src/." "$work" && cp "$here/firmware/$name.config" "$work/.config" &&
    # The change is committed in the copy: otherwise the version text gets the time and the name of this computer.
    { for p in "$@"; do patch -s -d "$work" -p1 < "$here/firmware/$p.patch" || exit 1; done && git -C "$work" -c user.name=emu386 -c user.email=emu386@localhost commit -qam emu386; } &&
    make -s -C "$work" EXTRAVERSION=-emu386 olddefconfig >/dev/null && make -s -j 8 -C "$work" PYTHON=python3 EXTRAVERSION=-emu386 "out/$result" > "$work/log" 2>&1 &&
    cp "$work/out/$result" "$here/firmware/$name.bin" || { tail -20 "$work/log"; echo "$name.bin was NOT built"; rm -rf "$work"; exit 1; }
    rm -rf "$work"
}
build bios bios.bin bios & a=$!
build bios-nt bios.bin bios & d=$!
build vgabios vgabios.bin vgabios & b=$!
build vgabios-cirrus vgabios.bin vgabios vgabios-cirrus & c=$!
wait $a && wait $b && wait $c && wait $d && ls -l "$here"/firmware/*.bin && sha256sum "$here"/firmware/*.bin
