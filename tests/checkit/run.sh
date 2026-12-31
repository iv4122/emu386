#!/bin/bash
# Lets CheckIt 3.0 test the machine: every test in a session of its own, all at the same time.
#   tests/checkit/run.sh [EMU386 [PICTURES]]      PICTURES: a folder that gets a picture of every screen
#   ONLY="keyboard mouse" tests/checkit/run.sh    just these
# In two steps, to run the sessions somewhere else (tools/phone_checkit.sh does that):
#   tests/checkit/run.sh prepare FOLDER           writes a.img and NAME.txt, the commands of every session
#   tests/checkit/run.sh check FOLDER             looks at NAME.log and NAME.rc (exit code) of every session
# Needs tools/make_checkit_image.sh.
src=$(cd "$(dirname "$0")/../.." && pwd)
image=$src/images/freedos-checkit
[ -f "$image/disk.img" ] || { echo "Run tools/make_checkit_image.sh first."; exit 1; }
mode=run
case $1 in
prepare|check) mode=$1; work=$2; pictures=. ;;
*)  emu=${1:-$HOME/build/emu386/x64/emu386}
    work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
    pictures=${2:-$work}; mkdir -p "$pictures" ;;
esac
[ "$mode" = check ] || { truncate -s 1228800 "$work/a.img" && mformat -i "$work/a.img" -f 1200 ::; }

shot() { echo "shot $pictures/$1.png"; }
keys() { for k in "$@"; do printf 'key %s\nrun 0.3\n' "$k"; done; }
times() { local n; for ((n = 0; n < $1; n++)); do shift 0; keys "$2"; done; }
# menu COLUMN LINE: opens an entry of the main menu, both counted from 0
menu() { times "$1" right; times "$2" down; keys enter; }
start() {
    printf '%s\n' 'wait 30 Load FreeDOS (normal)' 'key enter' 'wait 60 C:\>' 'run 0.5' 'type checkit\n' 'wait 30 Press Any Key' 'run 0.5'
    [ "$1" = 01 ] && shot 01-start
    printf '%s\n' 'key enter' 'wait 60 Checks Complete' 'run 0.5'
    [ "$1" = 01 ] && shot 02-loading
    printf '%s\n' 'key enter' 'wait 10 SysInfo' 'run 0.5'
}
# session NAME PASSED: runs the commands from the standard input and counts the word "Passed" in the texts they print
session() {
    local name=$1 passed=$2 found
    [ -n "$ONLY" ] && [[ " $ONLY " != *" $name "* ]] && return
    if [ "$mode" != check ]; then { start "$name"; cat; echo status; } > "$work/$name.txt"; fi
    [ "$mode" = prepare ] && return
    if [ "$mode" = run ]; then
        $emu "$image" --temporary --fda "$work/a.img" --firmware "$src/firmware" --mips 25 --commands < "$work/$name.txt" > "$work/$name.log" 2>&1
        echo $? > "$work/$name.rc"
    fi
    found=$(grep '^|' "$work/$name.log" | grep -o 'Passed' | wc -l)
    if [ "$(cat "$work/$name.rc")" = 0 ] && [ "$found" = "$passed" ] && ! grep -q 'FAILED\|WARNING\|ERROR' "$work/$name.log"
    then echo "ok    $name$(sed -n 's/.* = \([0-9]* million\/s\)$/, \1/p' "$work/$name.log")"; else echo "FAIL  $name: $found of $passed passed"; tail -60 "$work/$name.log"; fi
}
end='wait 120 Press Any Key'

info() {
    shot 03-menu-sysinfo
    local n=0 name
    for name in configuration memory-map interrupts cmos-table device-drivers; do
        [ $n -gt 0 ] && keys down
        keys enter; echo 'run 2'; echo text; shot 0$((4 + n))-$name; keys esc; echo 'run 0.5'
        n=$((n + 1))
    done
}
menus() { local name; for name in 10-menu-tests 40-menu-benchmarks 50-menu-tools 51-menu-setup 52-menu-exit; do keys right; shot $name; done; }
memory() { menu 1 0; echo 'wait 10 Run memory test'; shot 11-memory-setup; keys y enter; echo 'run 2'; shot 11-memory-running; echo "$end"; shot 11-memory; echo text; }
disk() { menu 1 1; keys enter; echo 'run 1'; shot 12-hard-disk-running; echo "$end"; shot 12-hard-disk; echo text; }
floppy() { menu 1 2; keys enter; echo 'wait 10 Is a disk inserted'; keys y enter; echo 'run 4'; shot 13-floppy-running; echo 'wait 60 Random Write test'; keys y enter; echo "$end"; shot 13-floppy; echo text; }
board() { menu 1 3; echo "$end"; shot 14-system-board; echo text; }
clock() { menu 1 4; echo 'run 2'; shot 15-clock-running; echo "$end"; shot 15-clock; echo text; }
video_memory() { menu 1 8; keys down enter; echo 'run 1'; keys enter; echo 'run 1.5'; shot 18-video-memory-1; echo 'run 8'; shot 18-video-memory-2; echo text; keys enter; echo 'run 5'; shot 18-video-pages; echo text; }
video_text() { menu 1 8; times 2 down; keys enter; local n; for ((n = 1; n <= 10; n++)); do echo 'run 1.5'; shot 18-video-text-$(printf %02d $n); keys enter; done; echo 'run 1'; echo text; }
video_graphics() { menu 1 8; times 3 down; keys enter; local n; for ((n = 1; n <= 22; n++)); do echo 'run 2'; shot 18-video-graphics-$(printf %02d $n); keys enter; done; echo 'run 1'; echo text; }
keyboard() { menu 1 9; keys enter; echo 'wait 10 keyboard type'; shot 19-keyboard-type; keys enter; echo 'run 1'; keys f2 w 1 up f12; shot 19-keyboard-keys; keys t t t; echo 'wait 10 work properly'; keys y enter; echo 'run 1'; shot 19-keyboard-repeat-1; printf 'key b 3\nrun 1\n'; shot 19-keyboard-lights-1; echo 'run 1'; shot 19-keyboard-lights-2; echo 'wait 60 Y-Yes'; shot 19-keyboard-lights-3; keys y enter; echo 'run 1'; shot 19-keyboard; echo text; }
mouse() {
    menu 1 9; keys down enter; echo 'run 1'; shot 20-mouse-1
    printf '%s\nrun 0.5\n' 'mouse 20 0' 'mouse 0 0 1' 'mouse 0 0 0' 'mouse 0 0 2' 'mouse 0 0 0' 'mouse 0 -250' 'mouse 0 250' 'mouse 0 250' 'mouse -250 0' 'mouse -250 0' 'mouse -250 0' 'mouse 250 0' 'mouse 250 0' 'mouse 250 0' 'mouse 250 0'
    echo 'run 1'; shot 20-mouse-2; echo text
}
benchmarks() { menu 2 0; echo "$end"; shot 41-benchmark-main-1; keys enter; echo 'gone 10 Press Any Key'; echo "$end"; keys enter; echo 'gone 10 Press Any Key'; echo 'run 5'; shot 41-benchmark-main-2; echo text; }
benchmark_video() { menu 2 1; echo 'run 12'; shot 42-benchmark-video-1; keys enter; echo 'run 5'; shot 42-benchmark-video-2; echo text; }
benchmark_disk() { menu 2 2; echo 'run 3'; keys enter; echo 'run 20'; shot 43-benchmark-disk-1; keys enter; echo 'run 5'; shot 43-benchmark-disk-2; echo text; }

{
    info | session 01 0 &
    menus | session menus 0 &
    memory | session memory 4 &
    disk | session hard-disk 4 &
    floppy | session floppy 2 &
    board | session system-board 9 &
    clock | session clock 4 &
    video_memory | session video-memory 2 &
    video_text | session video-text 0 &
    video_graphics | session video-graphics 0 &
    keyboard | session keyboard 3 &
    mouse | session mouse 5 &
    benchmarks | session benchmark-main 0 &
    benchmark_video | session benchmark-video 0 &
    benchmark_disk | session benchmark-disk 0 &
    wait
} | tee "$work/result"
! grep -q FAIL "$work/result"
