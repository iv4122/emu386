# For make_windows98_image.sh and make_windows2000_image.sh, which read this file with "source": runs the emulator on this PC
# or on the connected phone. Before that: src = the project, phone = 1 or empty, megabytes = size of the new disk,
# pictures = folder for pictures or empty.
emu=${EMU386:-$HOME/build/emu386/x64/emu386}
files=${FILES:-$src/files}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir -p "${pictures:=$work/pictures}"
# there: the folder with everything, on the machine that runs the emulator
if [ -n "$phone" ]; then
    adb=${ADB:-$(ls /mnt/c/Users/*/AppData/Local/Android/Sdk/platform-tools/adb.exe | head -1)}
    there=/data/local/tmp/emu386/install; firmware=../firmware
    on_phone() { "$adb" shell -T "cd $there && $*"; }
    "$adb" shell "rm -rf $there; mkdir -p $there/pictures $there/tmp" < /dev/null
    trap 'rm -rf "$work"; "$adb" shell "rm -rf $there" < /dev/null' EXIT
    emulator() { on_phone "TMPDIR=$there/tmp taskset c0 ../emu386-cli $(printf '%q ' "$@")"; }   # c0 = the two fast cores
    put() { "$adb" push "$(wslpath -w "$1")" "$there/$2" < /dev/null | tail -1; }   # adb shell would stop at the first Ctrl+Z in the file
    fetch() {   # not disk.img: it is still empty, because everything that was written is in changes.emu
        on_phone "tar -cf fetch.tar --exclude disk.img $1" < /dev/null
        "$adb" exec-out cat "$there/fetch.tar" < /dev/null > "$work/fetch.tar"; tar -xmf "$work/fetch.tar" -C "$work"; rm "$work/fetch.tar"
        [ "$1" != vm ] || truncate -s "${megabytes}M" "$work/vm/disk.img"
    }
else
    there=$work; firmware=$src/firmware
    mkdir -p "$there/pictures"
    emulator() { (cd "$there" && "$emu" "$@"); }
    put() { cp "$1" "$there/$2"; }   # much faster than reading it from the Windows drive all the time
    fetch() { :; }
fi
# make_disc NEW.iso LABEL SCRIPT.vbs: a CD with a script for the new Windows
make_disc() { sed 's/$/\r/' "$src/tools/windows/$3" > "$work/script.vbs"; python3 -I "$src/tools/make_cd.py" "$work/new.iso" "$2" "$work/script.vbs=${4:-SETTINGS.VBS}" > /dev/null; put "$work/new.iso" "$1"; }
# Prints the product key once, for the emulator only. It is never shown, stored or photographed. key FILE.txt [BEGINNING OF THE LINE]
key() { python3 -I "$src/tools/windows/key.py" "$files/$1" "${@:2}"; }
# picture NAME: the last picture shows where a failed run went wrong.
n=0; picture() { n=$((n + 1)); echo "shot pictures/$(printf %02d $n)-$1.png"; }
# store DISK.img TO.img: the empty part of the disk takes no room, on a Windows drive either
store() {
    : > "$2"
    case $(readlink -f "$2") in /mnt/?/*) fsutil.exe sparse setflag "$(wslpath -w "$2")" > /dev/null 2>&1 || true;; esac
    cp --sparse=always "$1" "$2"
}
# run_steps IMAGE STEPS OPTIONS...: STEPS is a function that prints commands for the emulator
run_steps() {
    local name=$1 steps=$2 failed; shift 2
    $steps | emulator vm --firmware "$firmware" --commands "$@" > "$work/log" 2>&1 || failed=1
    fetch pictures
    [ "$pictures" = "$work/pictures" ] || cp "$work/pictures/"* "$pictures/"
    [ -z "$failed" ] || { grep -n FAILED "$work/log" | head -5; grep -v '^ok$' "$work/log" | tail -30; echo "$name was not finished. Last picture: $(ls "$pictures" | tail -1)"; exit 1; }
    grep 'real time' "$work/log" | tail -1
    fetch vm
    rm -f "$work/disk.img"; "$emu" save "$work/vm" "$work/disk.img"
}
