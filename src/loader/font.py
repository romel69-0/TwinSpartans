"""Draws the loader's own title font (blade-like, flared capitals) and writes it as src/loader/title.ttf.
Every letter is built from flared strokes and arcs below; nothing is taken from another font.
Small letters are the capitals at 80 %."""
import math, struct, sys
NAME = 'Ash Blade'
CAP, STEM, HAIR = 1400, 215, 92            # height of capitals, thick and thin strokes; 2048 units to the em

def area(p): return sum(p[i][0]*p[(i+1)%len(p)][1]-p[(i+1)%len(p)][0]*p[i][1] for i in range(len(p)))/2
def cw(p): return p if area(p) < 0 else p[::-1]                       # filled outlines run clockwise
def curve(a, c, b, n=9): return [((1-t)**2*a[0]+2*t*(1-t)*c[0]+t*t*b[0], (1-t)**2*a[1]+2*t*(1-t)*c[1]+t*t*b[1]) for t in (i/n for i in range(n))]

def stroke(x0, y0, x1, y1, w=STEM, f0=1.62, f1=1.62, cut=.16):
    """a bar that is w wide in its middle and flares to f0*w and f1*w at its ends, whose edges are hollow like a blade's"""
    dx, dy = x1-x0, y1-y0; l = math.hypot(dx, dy); ux, uy = dx/l, dy/l; nx, ny = -uy, ux
    P = lambda s, o: (x0+ux*s+nx*o, y0+uy*s+ny*o)
    a, b = w*f0/2, w*f1/2; m = w-(a+b)/2                               # control offset that leaves w in the middle
    h0, h1 = cut*w*f0, cut*w*f1
    return cw(curve(P(0, a), P(l/2, m), P(l, b))+curve(P(l, b), P(l-h1*2, 0), P(l, -b))+curve(P(l, -b), P(l/2, -m), P(0, -a))+curve(P(0, -a), P(h0*2, 0), P(0, a)))

def arc(cx, cy, rx, ry, a0, a1, thick=STEM*1.06, thin=HAIR, end0=1, end1=1):
    """part of an oval, thick at its sides and thin above and below; end0/end1 widen its ends into points"""
    n = max(8, int(abs(a1-a0)/4)); out, inn = [], []
    for i in range(n+1):
        t = i/n; a = math.radians(a0+(a1-a0)*t); c, s = math.cos(a), math.sin(a)
        w = thin+(thick-thin)*abs(c)**1.6
        w *= 1+(end0-1)*max(0, 1-t*4.5)**1.5+(end1-1)*max(0, 1-(1-t)*4.5)**1.5
        out.append((cx+rx*c, cy+ry*s)); inn.append((cx+(rx-w)*c, cy+(ry-w*.96)*s))
    return cw(out+inn[::-1])

def ring(cx, cy, rx, ry):
    n = 90; o = [(cx+rx*math.cos(2*math.pi*i/n), cy+ry*math.sin(2*math.pi*i/n)) for i in range(n)]; q = []
    for i in range(n):                                                  # the hole is an upright almond
        a = 2*math.pi*i/n; c, s = math.cos(a), math.sin(a)
        q.append((cx+(rx-STEM*1.12)*math.copysign(abs(c)**1.22, c), cy+(ry-HAIR)*s))
    return [cw(o), cw(q)[::-1]]

def spike(x, y, w, h):                                                  # a point on a stem
    return cw([(x-w/2, y), (x, y+h), (x+w/2, y)])
S, A, H, T = stroke, arc, HAIR, STEM
C, M = CAP, CAP/2
def bar(x0, x1, y, w=H, f0=1.2, f1=2.5): return S(x0, y, x1, y, w, f0, f1, .1)
def stem(x, y0=0, y1=C, w=T): return S(x, y0, x, y1, w)
G = {   # letter: (width, outlines)
 'A': (1290, [S(110, 0, 640, C+70, H*1.25, 2.3, .9), S(1150, 0, 600, C+70, T*1.05, 1.7, .75), bar(290, 960, 430, H, 1, 1)]),
 'B': (1080, [stem(200), A(420, 1040, 440, 360, 90, -90, T*.95), A(440, 370, 520, 370, 90, -90, T*1.05), bar(200, 450, C-46, H, 1.6, 1), bar(200, 450, 710, H, 1, 1), bar(200, 460, 46, H, 1.6, 1)]),
 'C': (1200, [A(730, M, 640, M+20, 48, 312, end0=2.7, end1=2.2)]),
 'D': (1270, [stem(200), A(480, M, 700, M, 90, -90, T*1.12), bar(200, 520, C-46, H, 1.6, 1), bar(200, 520, 46, H, 1.6, 1)]),
 'E': (1020, [stem(200), bar(200, 930, C-60, H, 1.3, 3), bar(200, 790, 720, H, 1, 2.8), bar(200, 960, 60, H, 1.3, 3.2)]),
 'F': (960, [stem(200), bar(200, 910, C-60, H, 1.3, 3), bar(200, 770, 700, H, 1, 2.8)]),
 'G': (1310, [A(730, M, 640, M+20, 48, 335, end0=2.7), S(1130, 40, 1130, 700, T*.95, 1.1, 1.75), bar(840, 1180, 655, H, 2.2, 1)]),
 'H': (1330, [stem(200), stem(1130), bar(200, 1130, 720, H, 1, 1)]),
 'I': (560, [stem(280)]),
 'J': (760, [S(530, 130, 530, C, T, 1, 1.62), A(330, 190, 308, 320, 8, -140, T, H, 1, 2.2)]),
 'K': (1190, [stem(200), S(300, 690, 1010, C, H*1.2, 1, 2.6), S(480, 850, 1120, -30, T, .9, 1.7)]),
 'L': (960, [stem(200), bar(200, 900, 60, H, 1.3, 3.4)]),
 'M': (1610, [S(190, 0, 260, C, H*1.25, 2.4, 1.6), S(230, C+30, 800, 60, T, 1.5, .55), S(1360, C+30, 790, 60, H*1.25, 2, .9), S(1410, 0, 1340, C, T, 1.65, 1.5)]),
 'N': (1360, [S(210, 0, 210, C, H*1.25, 2.5, 2), S(190, C+30, 1170, -40, T, 1.4, .8), S(1160, 0, 1160, C, H*1.25, 1.2, 2.5)]),
 'O': (1400, ring(700, M, 640, M+20)),
 'P': (1030, [stem(200), A(420, 990, 510, 410, 90, -90, T), bar(200, 440, C-46, H, 1.6, 1), bar(200, 440, 624, H, 1, 1)]),
 'Q': (1400, ring(700, M, 640, M+20)+[S(760, 420, 1330, -250, T*.8, .5, 1.9)]),
 'R': (1140, [stem(200), A(420, 1010, 490, 390, 90, -90, T), bar(200, 440, C-46, H, 1.6, 1), bar(200, 440, 664, H, 1, 1), S(500, 680, 1090, -30, T, .8, 1.7)]),
 'S': (980, [A(490, 1040, 370, 380, 38, 240, T, H, 2.1, 1.7), A(480, 372, 400, 392, 62, -142, T*1.05, H, 1.7, 2.1), S(190, 905, 800, 505, T*.92, .75, .75)]),
 'T': (1160, [stem(580), S(700, C-60, 50, C-60, H, 1.2, 3.2, .1), S(460, C-60, 1110, C-60, H, 1.2, 3.2, .1)]),
 'U': (1290, [S(208, 330, 208, C, T, 1, 1.62), S(1110, 330, 1110, C, H*1.25, 1, 2.5), A(640, 440, 540, 460, 180, 330, T, H), A(640, 440, 527, 460, 300, 362, H*1.3, H)]),
 'V': (1240, [S(120, C, 660, -70, T*1.05, 1.7, .7), S(1120, C, 600, -70, H*1.25, 2.4, .9)]),
 'W': (1830, [S(110, C, 590, -70, T*1.02, 1.7, .7), S(960, C, 540, -70, H*1.25, 1.6, .9), S(890, C, 1320, -70, T*1.02, 1.6, .7), S(1720, C, 1270, -70, H*1.25, 2.4, .9)]),
 'X': (1240, [S(130, C, 1110, 0, T, 1.65, 1.65), S(1080, C, 150, 0, H*1.25, 2.4, 2.4)]),
 'Y': (1200, [S(600, 0, 600, 720, T, 1.62, .95), S(110, C, 640, 610, T, 1.65, .7), S(1090, C, 570, 610, H*1.25, 2.4, 1)]),
 'Z': (1120, [bar(1020, 130, C-60, H, 1.2, 3.2), S(960, C-60, 160, 60, T, .9, .9), bar(110, 1040, 60, H, 1.2, 3.4)]),
 '0': (1120, ring(560, M, 480, M+20)), '1': (640, [stem(360), S(400, C-60, 90, C-330, H, 1.4, 2.2)]),
 '2': (1010, [A(480, 980, 390, 440, 150, -30, T, H, 1.8, 1), S(850, 890, 140, 40, T*.75, .9, .7), bar(120, 930, 60, H, 1.2, 3.2)]),
 '3': (980, [A(440, 1040, 390, 380, 145, -90, T*.95, H, 1.8), A(440, 380, 430, 400, 90, -145, T, H, 1, 1.8)]),
 '4': (1120, [S(760, 0, 760, C, T), S(760, C, 90, 440, H*1.1, 1.2, 1), bar(90, 1040, 430, H, 1, 2.6)]),
 '5': (980, [S(230, C-60, 230, 760, H*1.2, 1.2, 1), bar(230, 860, C-60, H, 1.2, 3), A(420, 430, 450, 440, 118, -145, T, H, 1, 1.8)]),
 '6': (1080, ring(560, 440, 440, 455)+[A(790, 480, 680, 940, 95, 185, T*.9, H, 2.4, .8)]),
 '7': (980, [bar(900, 80, C-60, H, 1.2, 3), S(850, C-60, 340, 0, T, .7, 1.6)]),
 '8': (1040, ring(520, 1050, 360, 370)+ring(520, 380, 430, 400)), '9': (1080, ring(520, 960, 440, 455)+[A(290, 920, 680, 940, -85, 5, T*.9, H, 2.4, .8)]),
 '.': (420, [[(210, 230), (325, 115), (210, 0), (95, 115)]]), ',': (420, [S(250, 200, 120, -230, T*.8, 1.3, .2)]), "'": (380, [S(190, C, 170, 940, T*.7, 1.5, .4)]),
 '-': (720, [S(90, 560, 630, 560, H*1.4, 1.7, 1.7)]), '_': (900, [S(60, -80, 840, -80, H)]), '+': (900, [S(80, 640, 820, 640, H*1.4), S(450, 270, 450, 1010, H*1.4)]), '/': (800, [S(80, -120, 720, C+80, H*1.5, 1.4, 1.4)]),
 ':': (420, [[(210, 230), (325, 115), (210, 0), (95, 115)], [(210, 880), (325, 765), (210, 650), (95, 765)]]), '!': (440, [S(220, 400, 220, C, T*.9, .5, 1.6), [(220, 230), (335, 115), (220, 0), (105, 115)]]),
 '(': (640, [A(700, 640, 520, 940, 125, 235, T*.8, H, 1, 1)]), ')': (640, [A(-60, 640, 520, 940, 55, -55, T*.8, H, 1, 1)]),
}
G[' '] = (520, [])
for c in '.:': G[c] = (G[c][0], [cw(p) for p in G[c][1]])
G['!'] = (440, [cw(p) for p in G['!'][1]])
for c in G: G[c] = (G[c][0]+(0 if c == ' ' else 80), [[(x+40, y) for x, y in p] for p in G[c][1]])      # room between letters
for c in 'ABCDEFGHIJKLMNOPQRSTUVWXYZ': G[c.lower()] = (G[c][0]*.8+14, [[(x*.8+7, y*.8) for x, y in p] for p in G[c][1]])
KERN = {'AV': -190, 'VA': -190, 'WA': -170, 'AW': -170, 'AT': -170, 'TA': -170, 'AY': -190, 'YA': -190, 'LT': -190, 'LV': -170, 'LY': -170, 'FA': -150, 'PA': -150, 'OA': -50, 'AO': -50, 'RT': -40, 'OV': -50, 'VO': -50, 'DA': -60, 'OF': 20, 'TO': -60, 'OT': -60}

def build(path):
    names = ['.notdef']+sorted(G); glyf, loca, hmtx, boxes, big = b'', [0], b'', [], 0
    for n in names:
        w, cs = (900, []) if n == '.notdef' else G[n]
        cs = [[(round(x), round(y)) for x, y in p] for p in cs]
        cs = [[p for i, p in enumerate(c) if p != c[i-1]] for c in cs]
        d = b''; x0 = 0
        if cs:
            pts = [p for c in cs for p in c]; xs, ys = zip(*pts); x0 = min(xs); boxes.append((min(xs), min(ys), max(xs), max(ys))); big = max(big, len(pts))
            d = struct.pack('>5h', len(cs), *boxes[-1]); e = -1
            for c in cs: e += len(c); d += struct.pack('>H', e)
            d += struct.pack('>H', 0)+b'\x41'+b'\x01'*(len(pts)-1)       # 0x40: outlines overlap
            for k in 0, 1: d += b''.join(struct.pack('>h', p[k]-(pts[i-1][k] if i else 0)) for i, p in enumerate(pts))
            d += b'\0'*(-len(d) % 4)
        glyf += d; loca.append(len(glyf)); hmtx += struct.pack('>Hh', round(w), x0)
    N = len(names); ids = {c: i for i, c in enumerate(names)}
    # characters: one segment for each run of codes
    codes = sorted((ord(c), i) for c, i in ids.items() if c != '.notdef'); seg = [(c, c, (i-c) & 65535) for c, i in codes]+[(65535, 65535, 1)]
    n = len(seg); r = 2**int(math.log2(n))*2
    cm = struct.pack('>4H', n*2, r, int(math.log2(r/2)), n*2-r)+b''.join(struct.pack('>H', s[1]) for s in seg)+b'\0\0'+b''.join(struct.pack('>H', s[0]) for s in seg)+b''.join(struct.pack('>H', s[2]) for s in seg)+b'\0\0'*n
    cmap = struct.pack('>HHHHI', 0, 1, 3, 1, 12)+struct.pack('>HHH', 4, len(cm)+6, 0)+cm
    pairs = {}
    for k, v in KERN.items():
        if k[0] not in G or k[1] not in G: continue
        for a, fa in ((k[0], 1), (k[0].lower(), .8)): pairs[ids[a], ids[k[1].lower()]] = round(v*.8)
        pairs[ids[k[0]], ids[k[1]]] = v
    pk = sorted(pairs.items()); np_ = len(pk); r = 2**int(math.log2(np_))*6
    kern = struct.pack('>HHHHH4H', 0, 1, 0, 14+6*np_, 1, np_, r, int(math.log2(r/6)), np_*6-r)+b''.join(struct.pack('>HHh', a, b, v) for (a, b), v in pk)
    bx = (min(b[0] for b in boxes), min(b[1] for b in boxes), max(b[2] for b in boxes), max(b[3] for b in boxes)); adv = max(round(G[c][0]) for c in G)
    fam = NAME; nm = [(1, fam), (2, 'Regular'), (3, fam+' 1'), (4, fam), (5, 'Version 1.0'), (6, fam.replace(' ', '')+'-Regular')]
    st = b''; rec = b''
    for i, t in nm: t = t.encode('utf-16-be'); rec += struct.pack('>6H', 3, 1, 1033, i, len(t), len(st)); st += t
    up, dn = 1640, 430
    T_ = {b'head': struct.pack('>IIIIHHqqhhhhHHhhh', 0x10000, 0x10000, 0, 0x5F0F3CF5, 3, 2048, 3800000000, 3800000000, *bx, 0, 8, 2, 1, 0),
     b'hhea': struct.pack('>IhhhHhhhhhhhhhhhH', 0x10000, up, -dn, 0, adv, 0, 0, bx[2], 1, 0, 0, 0, 0, 0, 0, 0, N),
     b'maxp': struct.pack('>I14H', 0x10000, N, big, 8, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
     b'OS/2': struct.pack('>HhHHHhhhhhhhhhhh10s4I4sHHHhhhHHIIhhHHH', 4, 1000, 400, 5, 0, 700, 650, 0, 140, 700, 650, 0, 480, 90, 500, 0, bytes(10), 3, 0, 0, 0, b'NONE', 64, 32, 122, up, -dn, 0, up, dn, 1, 0, 1120, CAP, 0, 32, 1),
     b'hmtx': hmtx, b'cmap': cmap, b'loca': struct.pack('>%dI' % len(loca), *loca), b'glyf': glyf, b'kern': kern, b'name': struct.pack('>3H', 0, len(nm), 6+12*len(nm))+rec+st, b'post': struct.pack('>IIhhIIIII', 0x30000, 0, -150, 80, 0, 0, 0, 0, 0)}
    tags = sorted(T_); k = len(tags); r = 2**int(math.log2(k))*16; off = 12+16*k; body = b''; hd = struct.pack('>IHHHH', 0x10000, k, r, int(math.log2(r/16)), k*16-r)
    cs = lambda b: sum(struct.unpack('>%dI' % (len(b)//4), b)) & 0xffffffff
    for t in tags:
        b = T_[t]; p = b+b'\0'*(-len(b) % 4); hd += t+struct.pack('>III', cs(p), off+len(body), len(b))
        if t == b'head': at = off+len(body)+8
        body += p
    f = bytearray(hd+body); f[at:at+4] = struct.pack('>I', (0xB1B0AFBA-cs(bytes(f))) & 0xffffffff); open(path, 'wb').write(f)
    print(path, N, 'glyphs', len(f), 'bytes')
if __name__ == '__main__': build(sys.argv[1] if len(sys.argv) > 1 else 'title.ttf')
