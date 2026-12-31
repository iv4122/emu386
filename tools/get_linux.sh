#!/bin/sh
# Downloads two versions of Tiny Core Linux for the 386 family (38 MB), used by tests/linux. The checksums were made from
# downloads that matched the MD5 sums published by the project.
dest=${1:-$HOME/ext/linux}
mkdir -p "$dest" && cd "$dest" || exit 1
cat > sums <<'SUMS'
e2d98595cf62133df71516602c12aa685c6b4da19db3068d150e4946415d0d86  Core-15.0.iso
a80480b7e231490b2da00d1b54cee58c81fd5ebe509d31fb590dd7ccdae6baef  Core-16.2.iso
SUMS
for v in 15 16; do
    [ $v = 15 ] && f=Core-15.0.iso || f=Core-16.2.iso
    [ -f "$f" ] || curl -sSfL -O "http://tinycorelinux.net/$v.x/x86/release/$f"
done
sha256sum -c sums
