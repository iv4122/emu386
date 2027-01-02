#!/bin/bash
# Changes between PCs with Windows in the app on the phone: each must go on exactly where it was. Run in Git Bash, phone unlocked,
# app installed (debug build). About 3 minutes.
#   tools/phone_switch.sh IMAGE IMAGE...      folder names in the app, for example windows-98-se windows-2000 windows-xp
# It works with copies of the images and deletes them at the end. Pictures go to build/phone-switch.
cd "$(dirname "$0")/.."
source tools/phone_lib.sh
out=build/phone-switch; rm -rf $out; mkdir -p $out
[ $# -ge 2 ] || { echo "needs at least two images"; exit 1; }
sh "am force-stop $app; mkdir -p $files/check; am start -W -n $app/.MainActivity" > /dev/null
vms=()
for image in "$@"; do copy_of "$image"; vms+=("$vm"); done

# Each one starts from its disk, and gets a mark of its own: a half written line in the window "Run"
for vm in "${vms[@]}"; do
    kind $vm; open_ "--ez fresh true"
    desktop $patience $vm-desktop && ok "$name starts: desktop after $time s" || { bad "start of $name"; continue; }
    press r; sh "sleep 2; input text mark-$system"; sleep 1.5; shot $vm-0
done
# Then from one to the next, two rounds. The app keeps the session of the one before by itself
for round in 1 2; do
    for vm in "${vms[@]}"; do
        kind $vm; go_on; sleep 0.7; shot $vm-$round
        same $vm-$((round - 1)) $vm-$round && ok "round $round: $name goes on where it was, after $time ms" || bad "round $round: $name"
        sh "input text $round"; sleep 1; shot $vm-$round
    done
done
for vm in "${vms[@]}"; do
    kind $vm; go_on; sh "sleep 0.5; input keyevent 111"; sleep 1   # Esc closes the window
    shot last-$vm; python tests/win98/desktop.py "$out/last-$vm.png" && shut_down && ok "$name: desktop, shut down" || bad "the end of $name"
done
for vm in "${vms[@]}"; do test_ delete --es image $vm > /dev/null; done; sh "rm -rf $files/check"
[ $failed = 0 ] && echo "changing between PCs: all passed" || { echo "$failed failed, pictures in $out"; exit 1; }
