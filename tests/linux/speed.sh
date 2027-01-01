# Runs on the phone: the speed while Linux works without a pause. See tools/phone_cli.sh speed. Argument: seconds, without the start of Linux
work='i=0; while :; do
gzip -c /bin/busybox > /tmp/a; gunzip -c /tmp/a | md5sum; seq 1 20000 | sort -rn | sort -n | tail -1; cat /lib/libc.so.6 /lib/libc.so.6 | md5sum
find / -xdev | wc -l; awk "BEGIN { for (i=0;i<60000;i++) s+=sin(i)*i/3.7; print s }"
i=0; while [ $i -lt 100 ]; do /bin/busybox true; i=$((i+1)); done; done'
rm -f tmp/speed.log tmp/work.sh
touch tmp/speed.log
{
    printf '%s\n' 'wait 60 boot:' 'type microcore loglevel=3\n' 'wait 200 tc@box' 'type clear\n'
    echo "$work" | while IFS= read -r line; do printf 'type %s\\n\n' "$line"; done
    echo status
    until grep -q 'million/s' tmp/speed.log; do sleep 1; done
    start=$(date +%s) n=1
    while [ $(($(date +%s) - start)) -lt "$1" ]; do  # always two more ahead, so that it never waits
        while [ "$(grep -c 'million/s' tmp/speed.log)" -lt $((n - 2)) ]; do sleep 1; done
        echo 'run 20'
        echo status
        n=$((n + 1))
    done
} | taskset c0 ./emu386-cli --profile nt --cd speed.iso --boot d --ram 256 --firmware firmware --commands > tmp/speed.log 2>&1 &
pid=$!
last=0
while kill -0 $pid 2>/dev/null; do
    sleep 20
    echo "$(grep 'million/s' tmp/speed.log | tail -1) battery $(dumpsys battery | sed -n 's/ *temperature: //p') $(dumpsys thermalservice 2>/dev/null | grep -m1 'Thermal Status')"
done | awk '/million/ { if (n && $5 > s) { v = ($1 - m) / ($5 - s); t += $5 - s; i += $1 - m; if (!low || v < low) low = v
                     printf "%4.0f s: %4.0f million/s, battery %.1f C, %s %s %s\n", $5 - first, v, $(NF-3) / 10, $(NF-2), $(NF-1), $NF }
                 else if (!n) first = $5
                 if (!n || $5 > s) { m = $1; s = $5; n++ } }
     END { printf "average %.0f million/s over %.0f s, lowest %.0f\n", i / t, t, low }'
