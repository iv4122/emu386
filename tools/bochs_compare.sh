#!/bin/bash
# Runs a DOS program in Bochs, an independent emulator, and shows what it writes to port E9h.
#   tools/bochs_compare.sh PROGRAM.COM [SECONDS]     the program has to end its output with a line starting with #
# tests/pmode/expected.txt was made this way. Bochs is used only from the outside, none of its code is in this project.
# Needs tools/get_freedos.sh and the packages bochs, bochsbios, vgabios and mtools.
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
program=$(realpath "$1"); cd "$work" || exit 1
printf '@echo off\r\nset PATH=A:\\FREEDOS\\BIN\r\ntest\r\n' > fdauto.bat
cp "${FREEDOS_DIR:-$HOME/ext/freedos}/LegacyCD/FD14BOOT.img" a.img
mdel -i a.img ::setup.bat ::fdauto.bat && mcopy -i a.img fdauto.bat :: && mcopy -i a.img "$program" ::test.com || exit 1
cat > bochsrc <<END
megs: 32
romimage: file=/usr/share/bochs/BIOS-bochs-legacy
vgaromimage: file=/usr/share/vgabios/vgabios.bin
pci: enabled=0
cpu: model=pentium, ips=50000000
floppya: 1_44=$work/a.img, status=inserted
boot: floppy
display_library: rfb, options="timeout=5"
port_e9_hack: enabled=1
clock: sync=none
log: $work/bochs.log
END
echo c > commands
timeout "${2:-30}" bochs -q -f bochsrc -rc commands < <(exec sleep 120) > out 2>&1 & bochs=$!
# Bochs waits for a screen viewer. This one only shakes hands and throws the picture away.
python3 -I - <<'END' & viewer=$!
import socket, struct, time
for _ in range(100):
    try: s = socket.create_connection(("127.0.0.1", 5900), 1); break
    except OSError: time.sleep(0.1)
s.settimeout(None)
s.recv(12); s.sendall(b"RFB 003.003\n"); s.recv(4); s.sendall(b"\x01"); s.recv(24)
s.sendall(struct.pack(">BBHi", 2, 0, 1, 0) + struct.pack(">BBHHHH", 3, 0, 0, 0, 720, 480))
while s.recv(65536): pass
END
while kill -0 $bochs 2>/dev/null; do sleep 0.3; grep -aq '^#' out && break; done
kill $bochs $viewer 2>/dev/null; wait 2>/dev/null
# After the line that Bochs prints before the first instruction, everything comes from the guest
sed -n '/unk. ctxt/,/^#/p' out | sed 1d
