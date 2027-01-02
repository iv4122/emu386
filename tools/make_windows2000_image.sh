#!/bin/bash
# Installs Windows 2000 Advanced Server in the emulator, from your own CD and with your own product key, and makes two ready-to-boot
# images for the PC with a Pentium III and ACPI (profile nt):
#   win2000-clean   as Windows leaves its setup, plus CPU-Z on the desktop
#   win2000-ready   the same with 800x600 in 16-bit color, and it starts right to the desktop. Take this one
# The user is "Administrator". The password is empty in the first and "emu386" in the second. Setup itself finds the drivers for all
# cards. The network is off until you switch it on for an image. Takes about 20 minutes, with --phone 10.
#   tools/make_windows2000_image.sh [--phone] [FOLDER [PICTURES]]     default: images in the project, no pictures
# --phone: the emulator runs on the connected phone. First: tools/phone_cli.sh build. The result is the same disk.
# By running it you accept the licence page of Windows. THE IMAGE IS PRIVATE: it contains your product key. Never publish it.
# Needs in files/: "Windows 2000 Advanced Server SP4.iso", and win2000.txt with the key in a line that begins with "Advanced Server".
# Also tools/get_cpuz.sh, a finished x64 build (tools/test.sh) and the package ntfs-3g.
set -e
src=$(cd "$(dirname "$0")/.." && pwd)
while :; do case $1 in --phone) phone=1; shift;; *) break;; esac; done
out=${1:-$src/images}; pictures=$2
for name in clean ready; do [ -e "$out/win2000-$name" ] && { echo "$out/win2000-$name exists already"; exit 1; }; done
megabytes=10240; source "$src/tools/windows/install.sh"
put "$files/Windows 2000 Advanced Server SP4.iso" cd.iso
put "${CPUZ_DIR:-$HOME/ext/cpuz}/cpuz2000.iso" cpuz.iso
make_disc settings.iso SETTINGS settings2000.vbs
key win2000.txt "Advanced Server" > /dev/null

# The guest's clock counts instructions, so every step takes the same guest time on any computer. The pauses are on the long side,
# and "idle" makes sure that Windows really waits for an answer.
setup() {
    # Text part: one partition with NTFS on the whole disk, copies files
    printf '%s\n' "wait 60 To set up Windows 2000 now" "run 1" "key enter" "wait 20 END-USER LICENSE AGREEMENT" "run 1" "key f8" \
        "wait 20 Unpartitioned space" "run 1" "key enter" "wait 20 Format the partition using the NTFS" "run 1" "key enter" \
        "wait 900 portion of Setup has completed successfully" "run 1" "key enter"
    # Graphical part, from the hard disk. First it looks for hardware
    printf '%s\n' "run 480" "idle 300"
    picture region; printf '%s\n' "key enter" "run 2" "idle 60"
    picture name; printf '%s\n' "type Emu386" "run 0.5" "key enter" "run 2" "idle 60"
    picture key; key win2000.txt "Advanced Server"; printf '%s\n' "run 1" "key enter" "run 10" "idle 60"
    picture licences; printf '%s\n' "key enter" "run 2" "idle 60"
    picture computer-name; printf '%s\n' "type EMU386" "run 0.5" "key enter" "run 3" "idle 60"
    picture components; printf '%s\n' "key enter" "run 3" "idle 60"
    # Windows must not change to daylight saving time itself: the clock of the phone or PC already includes it
    printf '%s\n' "key alt+c" "run 1"; picture clock; printf '%s\n' "key enter" "run 30" "idle 120"
    picture network; printf '%s\n' "key enter" "run 5" "idle 60"
    picture workgroup; printf '%s\n' "key enter" "run 800" "idle 1500"
    picture end-of-setup; printf '%s\n' "key enter" "run 60" "idle 240"
    picture login; log_in
    picture first-start; printf '%s\n' "key alt+f4" "run 3" "cd cpuz.iso" "run 5" "key win+r" "run 2" 'type d:\\install.vbs\n' "run 5"
    picture cpu-z; printf '%s\n' "run 10" "idle 60" "cd none" "run 1"
    shut_down
}
settings() {
    n=30; printf '%s\n' "run 40" "idle 240"; log_in
    printf '%s\n' "key alt+f4" "run 3" "cd settings.iso" "run 5" "key win+r" "run 2" 'type d:\\settings.vbs\n' "run 5" "idle 60" "cd none" "run 1"
    shut_down
}
log_in() { printf '%s\n' "key ctrl+alt+delete" "run 3" "idle 30"; picture password; printf '%s\n' "key enter" "run 20" "idle 240"; }
shut_down() {
    picture desktop; printf '%s\n' "key ctrl+esc" "run 1" "type u" "run 2"
    picture shutdown; printf '%s\n' "key enter" "off 120" "status"
}
emulator new vm $megabytes "Windows 2000" win2000 < /dev/null
for name in clean ready; do
    if [ $name = ready ]; then run_steps win2000-ready settings
    else run_steps win2000-clean setup --cd cd.iso --boot cd --network rtl8029; fi
    bash "$src/tests/win2000/check_disk.sh" "$work/disk.img" || exit 1
    mkdir -p "$out/win2000-$name"
    store "$work/disk.img" "$out/win2000-$name/disk.img"
    sed "s/\"name\": \"Windows 2000\"/\"name\": \"Windows 2000$([ $name = ready ] || echo " ($name)")\"/" "$work/vm/machine.json" > "$out/win2000-$name/machine.json"
    echo "Made $out/win2000-$name. Check it with tests/win98/boots.sh and tests/win2000/programs.sh"
done
