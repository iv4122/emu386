#!/bin/sh
# Downloads CPU-Z from its maker and makes CD images that install it:
#   cpuz98.iso    Vintage Edition for Windows 95/98, see windows/install98.vbs
#   cpuz2000.iso  2.15, the newest version whose functions all exist in Windows 2000, see windows/install2000.vbs
# CPUID publishes no checksums for these versions; the ones here are from the first downloads on 2026-12-31 and 2027-01-01.
here=$(cd "$(dirname "$0")" && pwd)
dest=${1:-$HOME/ext/cpuz}
old=cpu-z_1.04-win9x.zip; new=cpu-z_2.15-en.zip
mkdir -p "$dest" && cd "$dest" || exit 1
for zip in $old $new; do [ -f $zip ] || curl -sSfL -O https://download.cpuid.com/cpu-z/$zip || exit 1; done
sha256sum -c <<END || exit 1
5bbd2a01cf2768248b82f93338815ee1e37445fa255d514272db7ade72bcbc78  $old
c8461d995d77a8fe1e8c5823403e88b04b733165cc151083b26379f1fe4b9501  $new
END
rm -rf x y && mkdir x y && unzip -q -d x $old && unzip -q -d y $new || exit 1
sed 's/$/\r/' "$here/windows/install98.vbs" > install.vbs
python3 -I "$here/make_cd.py" cpuz98.iso CPUZ x/cpuz_w9x.exe=CPUZ.EXE x/cpuz_w9x_readme.txt=README.TXT install.vbs || exit 1
# It must not look for a new version at every start: those don't run in Windows 2000
iconv -f utf-16 -t utf-8 y/cpuz.ini | sed 's/^CheckUpdates=1/CheckUpdates=0/' | iconv -f utf-8 -t utf-16 > y/new.ini
sed 's/$/\r/' "$here/windows/install2000.vbs" > install.vbs
python3 -I "$here/make_cd.py" cpuz2000.iso CPUZ y/cpuz_x32.exe=CPUZ.EXE y/new.ini=CPUZ.INI y/cpuz_readme.txt=README.TXT install.vbs || exit 1
ls -l "$dest"/cpuz*.iso
