# Is the recorded sound the right tone? check.py FILE.wav SECONDS LEFT_HZ RIGHT_HZ PURITY [LEVEL]
# PURITY: the share of the sound that has to be at this frequency, 1 for a perfect sine. LEVEL: its root mean square
import math, struct, sys, wave

path, seconds, want, purity = sys.argv[1], float(sys.argv[2]), [float(x) for x in sys.argv[3:5]], float(sys.argv[5])
level = float(sys.argv[6]) if len(sys.argv) > 6 else 0
with wave.open(path) as f:
    rate = f.getframerate()
    data = struct.unpack("<%dh" % (2 * f.getnframes()), f.readframes(f.getnframes()))
bad = False
for side, hz in enumerate(want):
    s = data[side::2]
    loud = [n for n in range(0, len(s), 48) if max(map(abs, s[n:n + 48])) > 300]  # in steps of 1 ms
    if not loud:
        sys.exit("silence")
    first, last = loud[0], loud[-1] + 48
    length = (last - first) / rate
    part = s[first + 2400:first + 2400 + 24000]  # half a second, from the middle
    total = sum(v * v for v in part) / len(part)
    best = max((abs(sum(v * complex(math.cos(k * n), -math.sin(k * n)) for n, v in enumerate(part))) ** 2 * 2 / len(part) ** 2, h)
               for h in (hz * 0.998, hz * 0.999, hz, hz * 1.001, hz * 1.002) for k in [2 * math.pi * h / rate])
    good = abs(length - seconds) < 0.08 and best[0] / total >= purity and abs(best[1] / hz - 1) < 0.0015 and (not level or abs(math.sqrt(total) / level - 1) < 0.02)
    bad |= not good
    print("%s %.2f s, %.0f Hz, purity %.4f, level %.0f%s" % ("left" if not side else "right", length, best[1], best[0] / total, math.sqrt(total), "" if good else "  WRONG"), end="; " if not side else "\n")
sys.exit(bad)
