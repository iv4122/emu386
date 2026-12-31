#!/bin/sh
# Downloads CPU-Z Vintage Edition for Windows 95/98 from its maker and makes a CD image that installs it
# (cpuz98.iso, see windows/install98.vbs).
# CPUID publishes no checksum for this version; this one is from the first download on 2026-12-31.
here=$(cd "$(dirname "$0")" && pwd)
dest=${1:-$HOME/ext/cpuz}
zip=cpu-z_1.04-win9x.zip
mkdir -p "$dest" && cd "$dest" || exit 1
[ -f $zip ] || curl -sSfL -O https://download.cpuid.com/cpu-z/$zip || exit 1
echo "5bbd2a01cf2768248b82f93338815ee1e37445fa255d514272db7ade72bcbc78  $zip" | sha256sum -c || exit 1
rm -rf x && mkdir x && unzip -q -d x $zip || exit 1
sed 's/$/\r/' "$here/windows/install98.vbs" > install.vbs
python3 -I "$here/make_cd.py" cpuz98.iso CPUZ x/cpuz_w9x.exe=CPUZ.EXE x/cpuz_w9x_readme.txt=README.TXT install.vbs && ls -l "$dest/cpuz98.iso"
