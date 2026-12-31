#!/bin/bash
# Runs the CheckIt tests (tests/checkit/run.sh) with the emulator on the connected phone and collects the pictures. For Git Bash.
#   tools/phone_checkit.sh PICTURES      PICTURES: folder for the pictures and the contact sheets sheet1.png, sheet2.png, ...
# Everything is removed from the phone at the end.
set -e
export MSYS_NO_PATHCONV=1
src=$(dirname "$(dirname "$(cygpath -m "$(realpath "$0")")")")
adb=$(cygpath -m "${ANDROID_HOME:-$LOCALAPPDATA/Android/Sdk}")/platform-tools/adb.exe
dir=/data/local/tmp/emu386
out=$(cygpath -m "$(realpath -m "$1")")
work=$src/build/phone-checkit
linux() { wsl.exe -d Ubuntu-24.04 -u root -- bash "$(echo "$src" | sed 's#^\(.\):#/mnt/\L\1#')/tests/checkit/run.sh" "$1" "$(echo "$work" | sed 's#^\(.\):#/mnt/\L\1#')"; }

rm -rf "$work"; mkdir -p "$work" "$out"
linux prepare
"$src/tools/phone_cli.sh" build | tail -1
trap '"$src/tools/phone_cli.sh" clean' EXIT
# Seven at a time, one core stays free. Whoever is ready takes the next session, the long ones first.
cat > "$work/all.sh" <<'END'
export TMPDIR=$PWD/tmp
worker() {
    for n in hard-disk clock 01 video-graphics benchmark-disk memory benchmark-main benchmark-video keyboard floppy video-memory video-text mouse system-board menus; do
        mkdir lock.$n 2>/dev/null || continue
        ./emu386-cli hd --temporary --fda a.img --firmware firmware --mips 25 --commands < $n.txt > $n.log 2>&1
        echo $? > $n.rc
    done
}
for k in 1 2 3 4 5 6 7; do worker & done
wait
tar cf result.tar *.png *.log *.rc
END
"$adb" shell mkdir -p $dir/hd
"$adb" push "$src/images/freedos-checkit/machine.json" "$src/images/freedos-checkit/disk.img" $dir/hd/ | tail -1
"$adb" push "$work"/*.txt "$work/a.img" "$work/all.sh" $dir/ | tail -1
time "$adb" shell -T "cd $dir && sh all.sh"
"$adb" pull $dir/result.tar "$work/result.tar" | tail -1
(cd "$work" && tar xmf result.tar)
rc=0; linux check || rc=1
mv "$work"/*.png "$out/"
cd "$out"
python "$src/tools/contact_sheet.py" sheet1.png '0*.png' '1[0-7]*.png'
python "$src/tools/contact_sheet.py" sheet2.png '18-video-memory*.png' '18-video-pages.png' '18-video-text*.png'
python "$src/tools/contact_sheet.py" sheet3.png '18-video-graphics*.png'
python "$src/tools/contact_sheet.py" sheet4.png '19*.png' '20*.png' '4*.png' '5*.png'
exit $rc
