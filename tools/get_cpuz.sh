#!/bin/sh
# Downloads CPU-Z from its maker and makes CD images that install it:
#   cpuz98.iso    Vintage Edition for Windows 95/98, see windows/install98.vbs
#   cpuz2000.iso  2.15, the newest version whose functions all exist in Windows 2000, see windows/install2000.vbs
#   cpuzxp.iso    2.19, the newest version for Windows XP, with the same script. Versions 3.x need Windows 7
# CPUID publishes no checksums for these versions; the ones here are from the first downloads on 2026-12-31 and 2027-01-01.
here=$(cd "$(dirname "$0")" && pwd)
dest=${1:-$HOME/ext/cpuz}
old=cpu-z_1.04-win9x.zip; new=cpu-z_2.15-en.zip; xp=cpu-z_2.19-en.zip
mkdir -p "$dest" && cd "$dest" || exit 1
for zip in $old $new $xp; do [ -f $zip ] || curl -sSfL -O https://download.cpuid.com/cpu-z/$zip || exit 1; done
sha256sum -c <<END || exit 1
5bbd2a01cf2768248b82f93338815ee1e37445fa255d514272db7ade72bcbc78  $old
c8461d995d77a8fe1e8c5823403e88b04b733165cc151083b26379f1fe4b9501  $new
9f7a60be1be3dfe0d79eb5dab03517aeb767c5eb95e56909badbb1fe05083c16  $xp
END
rm -rf x y z && mkdir x y z && unzip -q -d x $old && unzip -q -d y $new && unzip -q -d z $xp || exit 1
sed 's/$/\r/' "$here/windows/install98.vbs" > install.vbs
python3 -I "$here/make_cd.py" cpuz98.iso CPUZ x/cpuz_w9x.exe=CPUZ.EXE x/cpuz_w9x_readme.txt=README.TXT install.vbs || exit 1
# They must not look for a new version at every start: those don't run there
sed 's/$/\r/' "$here/windows/install2000.vbs" > install.vbs
for d in y z; do
    iconv -f utf-16 -t utf-8 $d/cpuz.ini | sed 's/^CheckUpdates=1/CheckUpdates=0/' | iconv -f utf-8 -t utf-16 > $d/new.ini
    [ $d = y ] && iso=cpuz2000.iso || iso=cpuzxp.iso
    python3 -I "$here/make_cd.py" $iso CPUZ $d/cpuz_x32.exe=CPUZ.EXE $d/new.ini=CPUZ.INI $d/cpuz_readme.txt=README.TXT install.vbs || exit 1
done
ls -l "$dest"/cpuz*.iso
