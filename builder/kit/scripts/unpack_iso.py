"""Unpack an Xbox (XDVDFS) disc image. usage: unpack_iso.py image.iso outdir"""
import sys, struct, os
iso, out = sys.argv[1], os.path.abspath(sys.argv[2])
f = open(iso, 'rb'); SEC = 2048
f.seek(0x10000); assert f.read(20) == b'MICROSOFT*XBOX*MEDIA'
rs, rl = struct.unpack('<II', f.read(8))
count = total = 0
def walk(sec, ln, path):
    global count, total
    os.makedirs(path, exist_ok=True)
    if not ln: return
    f.seek(sec*SEC); d = f.read(ln); seen = set(); st = [0]
    while st:
        o = st.pop()
        if o in seen or o+14 > len(d): continue
        seen.add(o)
        l, r, s, n, a, nl = struct.unpack('<HHIIBB', d[o:o+14])
        if l == 0xFFFF: continue
        name = d[o+14:o+14+nl].decode('latin1')
        assert name not in ('', '.', '..') and not set(name) & set('/\\:'), name
        if l: st.append(l*4)
        if r: st.append(r*4)
        p = os.path.join(path, name)
        if a & 0x10: walk(s, n, p)
        else:
            f.seek(s*SEC); left = n
            with open(p, 'wb') as g:
                while left:
                    b = f.read(min(left, 1<<22)); assert b, 'short read'
                    g.write(b); left -= len(b)
            count += 1; total += n
walk(rs, rl, out)
print('unpacked', count, 'files', total, 'bytes')
