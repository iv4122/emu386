#!/usr/bin/env python3
"""Shows tests from a MOO file in readable form. Usage: moo_dump.py FILE [max] [only: exc|noexc|INDEX]"""
import gzip, struct, sys
REGS = 'cr0 cr3 eax ebx ecx edx esi edi ebp esp cs ds es fs gs ss eip eflags dr6 dr7'.split()

def chunks(b):
    o = 0
    while o + 8 <= len(b):
        n = struct.unpack_from('<I', b, o + 4)[0]
        yield b[o:o + 4].decode('latin1').strip(), b[o + 8:o + 8 + n]
        o += 8 + n

def regs(b):
    m = struct.unpack_from('<I', b)[0]
    v = iter(struct.unpack_from('<%dI' % bin(m).count('1'), b, 4))
    return {REGS[i]: next(v) for i in range(32) if m >> i & 1}

def state(b):
    s = {}
    for k, c in chunks(b):
        if k in ('RG32', 'RM32'): s[k] = regs(c)
        elif k == 'RAM': s[k] = [struct.unpack_from('<IB', c, 4 + 5 * i) for i in range(struct.unpack_from('<I', c)[0])]
        elif k == 'EA32': s[k] = struct.unpack('<BHIIIII', c[:23])
    return s

def tests(path):
    for k, c in chunks(gzip.open(path).read()):
        if k == 'RM32': yield 'mask', regs(c)
        if k == 'TEST':
            t = {'idx': struct.unpack_from('<I', c)[0]}
            for k2, d in chunks(c[4:]):
                if k2 == 'NAME': t['name'] = d[4:].decode()
                elif k2 == 'BYTS': t['bytes'] = d[4:].hex(' ')
                elif k2 in ('INIT', 'FINA'): t[k2] = state(d)
                elif k2 == 'EXCP': t['exc'] = struct.unpack_from('<BI', d)
                elif k2 == 'CYCL': t['cyc'] = [struct.unpack_from('<BIBBBBHBBBB', d, 4 + 15 * i) for i in range(struct.unpack_from('<I', d)[0])]
            yield 'test', t

if __name__ == '__main__':
    left = int(sys.argv[2]) if len(sys.argv) > 2 else 5
    only = sys.argv[3] if len(sys.argv) > 3 else ''
    hx = lambda d: ' '.join('%s=%x' % x for x in d.items())
    for kind, t in tests(sys.argv[1]):
        if kind == 'mask': print('file mask:', hx(t)); continue
        if only == 'exc' and 'exc' not in t or only == 'noexc' and 'exc' in t or only.isdigit() and t['idx'] != int(only): continue
        print('#%d %s [%s] exc=%s' % (t['idx'], t['name'], t['bytes'], t.get('exc')))
        print('   in ', hx(t['INIT']['RG32']), 'ea', [hex(x) for x in t['INIT'].get('EA32', [])])
        print('   out', hx(t['FINA']['RG32']), 'mask', hx(t['FINA'].get('RM32', {})), 'ram', ' '.join('%x:%02x' % x for x in t['FINA'].get('RAM', [])))
        left -= 1
        if not left: break
