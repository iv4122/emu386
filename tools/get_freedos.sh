#!/bin/sh
# Downloads the FreeDOS 1.4 media used by the boot tests and to make the freedos image (590 MB) and checks them
# against the SHA-256 sums published by the project.
dest=${1:-$HOME/ext/freedos}
mkdir -p "$dest" && cd "$dest" || exit 1
cat > sums <<'SUMS'
2020ff6bb681967fd6eff8f51ad2e5cd5ab4421165948cef4246e4f7fcaf6339  FD14-LiveCD.zip
715b01754b8f5fd24cceb32d023f46aa9456c582c594d7d5fbe34787e1c773d4  FD14-LegacyCD.zip
45b1fa7c52dd996c3bfa5e352ffcd410781b952a6ad629f15a4c9ec4bbaefc5a  FD14-FloppyEdition.zip
SUMS
for f in LiveCD LegacyCD FloppyEdition; do
    curl -sSfL -C - -O "https://download.freedos.org/1.4/FD14-$f.zip" &
done
wait
sha256sum -c sums || exit 1
for f in LiveCD LegacyCD FloppyEdition; do python3 -I -m zipfile -e "FD14-$f.zip" "$f" || exit 1; done
