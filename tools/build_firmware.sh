#!/bin/sh
# Builds firmware/bios.bin and firmware/vgabios.bin from the SeaBIOS sources (LGPL-3),
# with the changes in firmware/bios.patch and firmware/vgabios.patch.
# Needs gcc, make, python3 and iasl (package acpica-tools). The result is in git, so this is only for updates.
version=rel-1.17.0
commit=b52ca86e094d19b58e2304417787e96b940e39c6
here=$(cd "$(dirname "$0")/.." && pwd)
src=${1:-$HOME/ext/seabios/src}
[ -d "$src" ] || git clone -q --depth 1 --branch $version https://github.com/coreboot/seabios "$src" || exit 1
[ "$(git -C "$src" rev-parse HEAD)" = $commit ] || { echo "$src is not $version"; exit 1; }
export SOURCE_DATE_EPOCH=0
export GIT_AUTHOR_DATE='2000-01-01T00:00:00Z' GIT_COMMITTER_DATE='2000-01-01T00:00:00Z'
build() {
    work=$(mktemp -d) && cp -r "$src/." "$work" && cp "$here/firmware/$1.config" "$work/.config" &&
    # The change is committed in the copy: otherwise the version text gets the time and the name of this computer.
    { patch -s -d "$work" -p1 < "$here/firmware/$1.patch" && git -C "$work" -c user.name=emu386 -c user.email=emu386@localhost commit -qam emu386; } &&
    make -s -C "$work" EXTRAVERSION=-emu386 olddefconfig >/dev/null && make -s -j 8 -C "$work" PYTHON=python3 EXTRAVERSION=-emu386 "out/$2" > "$work/log" 2>&1 &&
    cp "$work/out/$2" "$here/firmware/$1.bin" || { tail -20 "$work/log"; echo "$2 was NOT built"; rm -rf "$work"; exit 1; }
    rm -rf "$work"
}
build bios bios.bin & a=$!
build vgabios vgabios.bin & b=$!
wait $a && wait $b && ls -l "$here"/firmware/*.bin && sha256sum "$here"/firmware/*.bin
