#!/bin/bash
# Installs Windows XP Professional SP3 in the emulator, from your own CD and with your own product key, and makes two ready-to-boot
# images for the PC with a Pentium III and ACPI (profile nt):
#   winxp-clean   as Windows leaves its setup, plus CPU-Z on the desktop
#   winxp-ready   the same with 800x600 in 16-bit color and without messages about updates and virus scanners. Take this one
# The user is "User", without a password. Setup itself finds the drivers for all cards. The network is off until you switch it on
# for an image.
#   tools/make_windowsxp_image.sh [--phone] [FOLDER [PICTURES]]     default: images in the project, no pictures
# --phone: the emulator runs on the connected phone. First: tools/phone_cli.sh build. The result is the same disk.
# By running it you accept the licence page of Windows. THE IMAGE IS PRIVATE: it contains your product key. Never publish it.
# Needs in files/: the CD "en_windows_xp_professional_with_service_pack_3_x86_cd_vl_x14-73974.iso", and winxp.txt with the key in a
# line that begins with "x86 VL". Also tools/get_cpuz.sh, a finished x64 build (tools/test.sh) and the package ntfs-3g.
set -e
src=$(cd "$(dirname "$0")/.." && pwd)
while :; do case $1 in --phone) phone=1; shift;; *) break;; esac; done
out=${1:-$src/images}; pictures=$2
for name in clean ready; do [ -e "$out/winxp-$name" ] && { echo "$out/winxp-$name exists already"; exit 1; }; done
megabytes=10240; source "$src/tools/windows/install.sh"
put "$files/en_windows_xp_professional_with_service_pack_3_x86_cd_vl_x14-73974.iso" cd.iso
put "${CPUZ_DIR:-$HOME/ext/cpuz}/cpuzxp.iso" cpuz.iso
make_disc settings.iso SETTINGS settingsxp.vbs
key winxp.txt "x86 VL" > /dev/null

# The guest's clock counts instructions, so every step takes the same guest time on any computer. The pauses are on the long side.
# "idle" is no help here: setup is quiet for some seconds in the middle of its work, and something moves on many of its pages.
setup() {
    # Text part: one partition on the whole disk, the quick NTFS format (two lines above the slow one), copies files. That takes
    # so long because setup unpacks DRIVER.CAB from its beginning for every single driver
    printf '%s\n' "wait 120 To set up Windows XP now" "run 1" "key enter" "wait 30 F8=I agree" "run 1" "key f8" \
        "wait 30 Unpartitioned space" "run 1" "key enter" "wait 30 Format the partition using the NTFS" "run 1" "key up" "run 0.5" "key up" "run 0.5" "key enter" \
        "wait 6000 portion of Setup has completed successfully" "run 1" "key enter"
    # Graphical part, from the hard disk. First it looks for hardware
    printf '%s\n' "run 1600"
    picture region; printf '%s\n' "key enter" "run 30"
    picture name; printf '%s\n' "type Emu386" "run 0.5" "key enter" "run 30"
    picture key; key winxp.txt "x86 VL"; printf '%s\n' "run 1" "key enter" "run 60"
    picture computer-name; printf '%s\n' "type EMU386" "run 0.5" "key enter" "run 30"
    picture clock; printf '%s\n' "key enter" "run 240"
    picture network; printf '%s\n' "key enter" "run 60"
    picture workgroup; printf '%s\n' "key enter" "run 3600"
    # After the restart: two questions about the screen, which is larger from then on. The first window does not listen to the keyboard
    picture screen; click 323 293; printf '%s\n' "run 5"
    picture larger-screen; click 251 144; printf '%s\n' "run 200"
    # "Welcome to Microsoft Windows" and its questions: updates "Not right now", the Internet "Skip", registration "No".
    picture welcome; page alt+n
    picture updates; printf '%s\n' "key alt+o" "run 2"; page alt+n; printf '%s\n' "run 50"   # looks for a network
    picture internet; page alt+s
    picture registration; printf '%s\n' "key alt+o" "run 2"; page alt+n
    picture user; printf '%s\n' "type User" "run 2"; page alt+n
    picture finished; printf '%s\n' "key alt+f" "run 200"
    picture first-desktop; printf '%s\n' "key esc" "run 1" "cd cpuz.iso" "run 8" "key win+r" "run 3" 'type d:\\install.vbs\n' "run 10"
    picture cpu-z; printf '%s\n' "run 30" "cd none" "run 2"
    # Windows must not change to daylight saving time itself: the clock of the phone or PC already includes it. The page of setup for
    # that is useless, because "Welcome to Microsoft Windows" switches it on again
    printf '%s\n' "key win+r" "run 3" 'type timedate.cpl\n' "run 6" "key ctrl+tab" "run 2" "key alt+u" "run 2"
    picture clock-settings; printf '%s\n' "key enter" "run 5"
    shut_down
}
settings() {
    n=30; printf '%s\n' "run 60" "idle 240"
    picture desktop; printf '%s\n' "cd settings.iso" "run 8" "key win+r" "run 3" 'type d:\\settings.vbs\n' "run 10" "idle 60" "cd none" "run 2"
    shut_down
}
click() { printf '%s\n' "touch $1 $2" "run 0.2" "touch $1 $2 1" "run 0.1" "touch $1 $2"; }
page() { printf '%s\n' "key $1" "run 40"; }
shut_down() {  # U is "Turn Off Computer", and U again the button "Turn Off"
    picture last; printf '%s\n' "key ctrl+esc" "run 2" "type u" "run 3"
    picture shutdown; printf '%s\n' "type u" "off 200" "status"
}
emulator new vm $megabytes "Windows XP" winxp < /dev/null
for name in clean ready; do
    # XP does not work in the year 1999, where the emulator's clock begins. 2008 is the year of this CD
    if [ $name = ready ]; then run_steps winxp-ready settings --date 2008-06-03
    else run_steps winxp-clean setup --cd cd.iso --boot cd --network rtl8029 --no-internet --date 2008-06-02; fi
    bash "$src/tests/winxp/check_disk.sh" "$work/disk.img" || exit 1
    mkdir -p "$out/winxp-$name"
    store "$work/disk.img" "$out/winxp-$name/disk.img"
    sed "s/\"name\": \"Windows XP\"/\"name\": \"Windows XP$([ $name = ready ] || echo " ($name)")\"/" "$work/vm/machine.json" > "$out/winxp-$name/machine.json"
    echo "Made $out/winxp-$name. Check it with tests/win98/boots.sh and tests/winxp/programs.sh"
done
