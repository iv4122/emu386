#!/bin/bash
# The network card with a real driver: FreeDOS gets an address, pings, asks for a name, downloads a file from a web server on this
# PC and the file must be the same. Uses the NE2000 packet driver and mTCP from the FreeDOS CD (tools/get_freedos.sh) and the
# packages p7zip-full and unzip. No Internet. run.sh EMU386
emu=$1
src=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d); trap 'kill $web 2> /dev/null; rm -rf "$work"' EXIT
mkdir "$work/x" "$work/www"
7z e -y -o"$work/x" "$HOME/ext/freedos/LiveCD/FD14LIVE.iso" net/fdnet/ne2000.com packages/net/mtcp.zip > /dev/null &&
    unzip -q -j "$work/x/mtcp.zip" NET/mTCP/dhcp.exe NET/mTCP/dnstest.exe NET/mTCP/htget.exe NET/mTCP/ping.exe -d "$work/x" && rm "$work/x/mtcp.zip" || exit 1
printf 'PACKETINT 0x60\r\n' > "$work/x/m.cfg"
head -c 400000 /dev/urandom > "$work/www/data.bin"
python3 -I -u -m http.server 0 --bind 127.0.0.1 --directory "$work/www" > "$work/web" 2>&1 & web=$!
for n in $(seq 50); do port=$(sed -n 's/.* port \([0-9]*\).*/\1/p' "$work/web"); [ -n "$port" ] && break; sleep 0.1; done
# A batch file, because DOS forgets keys that are typed while a program runs
printf '%s\r\n' 'set MTCPCFG=A:\M.CFG' 'ne2000 0x60 11 0xC000' dhcp cls 'ping 10.0.2.2' 'dnstest -name localhost' \
    "htget -o c:\\data.bin http://10.0.2.2:$port/data.bin" 'fc /b c:\data.bin a:\data.bin' > "$work/x/go.bat"
mformat -C -f 1440 -i "$work/a.img" :: && mcopy -i "$work/a.img" "$work"/x/* "$work/www/data.bin" ::
printf '%s\n' 'wait 30 Load FreeDOS (normal)' 'key enter' 'wait 60 C:\>' 'run 0.5' 'type a:\n' 'wait 10 A:\>' 'type go\n' \
    'wait 90 Replies received: 4' 'wait 30 resolved to 127.0.0.1' 'wait 60 No differences' text status |
    $emu "$src/images/freedos" --temporary --network rtl8029 --local --fda "$work/a.img" --firmware "$src/firmware" --mips 100 --commands > "$work/log" 2>&1 &&
    echo "ok    network card: address, ping, name, 400000 bytes downloaded without an error" || { echo "FAIL  network card"; grep -v '^ok$' "$work/log" | tail -40; cat "$work/web"; exit 1; }
