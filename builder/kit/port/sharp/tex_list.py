"""tex_list.py game/System/xboxship.umd out.lst : where every texture of the disc lies (offset, bytes, width, height, format, palette)."""
import struct, sys
D = open(sys.argv[1], 'rb').read()
def ci(p):
    b = D[p]; p += 1; neg = b & 128; v = b & 63; more = b & 64; sh = 6
    while more: b = D[p]; p += 1; v |= (b & 127) << sh; sh += 7; more = b & 128
    return (-v if neg else v), p
class Pkg:
    def __init__(s, b):
        s.b = b; t, s.ver, s.lic, s.fl, nc, no, ec, eo, ic, io = struct.unpack_from('<IHHIIIIIII', D, b); s.names = []; p = b + no
        for _ in range(nc): n, p = ci(p); s.names.append(D[p:p + n - 1].decode('latin1')); p += n + 4
        s.imp = []; p = b + io
        for _ in range(ic): a, p = ci(p); c, p = ci(p); p += 4; n, p = ci(p); s.imp.append(s.names[n])
        s.exp = []; p = b + eo
        for _ in range(ec):
            c, p = ci(p); su, p = ci(p); p += 4; n, p = ci(p); fl, = struct.unpack_from('<I', D, p); p += 4; sz, p = ci(p); of = 0
            if sz: of, p = ci(p)
            s.exp.append((c, s.names[n], fl, sz, of))
    def obj(s, i): return None if i == 0 else s.exp[i - 1][1] if i > 0 else s.imp[-i - 1]
    def props(s, e):
        p = s.b + e[4]; r = {}
        if e[2] & 0x02000000:
            a, p = ci(p); _, p = ci(p); p += 12
            if a: _, p = ci(p)
        while 1:
            n, p = ci(p); n = s.names[n]
            if n == 'None': return r, p
            i = D[p]; p += 1; ty = i & 15; k = (i >> 4) & 7; sz = (1, 2, 4, 12, 16, 0, 0, 0)[k]
            if ty == 10: _, p = ci(p)
            if k == 5: sz = D[p]; p += 1
            elif k == 6: sz, = struct.unpack_from('<H', D, p); p += 2
            elif k == 7: sz, = struct.unpack_from('<I', D, p); p += 4
            if i & 128 and ty != 3:
                x = D[p]; p += 1
                if x & 128: p += 1
                n = (n, x)
            if ty == 3: v = bool(i & 128); sz = 0
            elif ty == 1: v = D[p]
            elif ty == 2: v, = struct.unpack_from('<i', D, p)
            elif ty == 5: v = s.obj(ci(p)[0])
            else: v = None
            r[n] = v; p += sz
o = []; i = 0
while (i := D.find(b'\xc1\x83\x2a\x9e', i)) >= 0:
    k = Pkg(i); i += 4; pals = {}
    for e in k.exp:
        if e[3] and k.obj(e[0]) == 'Palette': pals.setdefault(e[1], e)
    for e in k.exp:
        if not e[3] or k.obj(e[0]) != 'Texture': continue
        p, q = k.props(e); f = p.get('Format', 0) or 0; w, h = p['USize'], p['VSize']; n, q = ci(q); c, q = ci(q + 4)
        if min(w, h) < 16 or max(w, h) > 1024 or f not in (3, 7, 8, 5, 0): continue
        po = pn = 0
        if f == 0:
            pe = pals.get(p.get('Palette'))
            if not pe: continue
            _, z = k.props(pe); pn, po = ci(z)
        o.append(struct.pack('<8I', q, c, w, h, f, po, pn, bool(p.get('bMasked'))))
open(sys.argv[2], 'wb').write(b''.join(o)); print(len(o), 'textures')
