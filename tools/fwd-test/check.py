# verifies a patched forwarder CIA: title IDs everywhere, every hash
import hashlib, struct, sys
c = open(sys.argv[1], 'rb').read()
al = lambda x: (x + 63) & ~63
hdr, typ, ver, cert, tik, tmd, meta, cont = struct.unpack_from('<IHHIIIIQ', c, 0)
ot = al(hdr) + al(cert); om = ot + al(tik); oc = om + al(tmd)
sig = {0x10003: 0x240, 0x10004: 0x140, 0x10005: 0x80}
ts = sig[struct.unpack_from('>I', c, ot)[0]]; ms = sig[struct.unpack_from('>I', c, om)[0]]
tid_tik = struct.unpack_from('>Q', c, ot + ts + 0x9C)[0]
d = om + ms
tid_tmd = struct.unpack_from('>Q', c, d + 0x4C)[0]
n = c[oc:oc + cont]
tid_part, = struct.unpack_from('<Q', n, 0x108); tid_prog, = struct.unpack_from('<Q', n, 0x118)
exh = n[0x200:0xA00]
ids = [tid_tik, tid_tmd, tid_part, tid_prog] + [struct.unpack_from('<Q', exh, o)[0] for o in (0x1C8, 0x200, 0x600)]
sha = lambda b: hashlib.sha256(b).digest()
bad = []
if len(set(ids)) != 1: bad.append('title ids %s' % [hex(i) for i in ids])
if sha(exh[:0x400]) != n[0x160:0x180]: bad.append('exheader hash')
eo = struct.unpack_from('<I', n, 0x1A0)[0] * 0x200; er = struct.unpack_from('<I', n, 0x1A8)[0] * 0x200
e = n[eo:]
for i in range(10):
    name, off, size = struct.unpack_from('<8sII', e, i * 16)
    if name.strip(b'\0'):
        if sha(e[0x200 + off:0x200 + off + size]) != e[0x200 - (i + 1) * 0x20:0x200 - i * 0x20]: bad.append('exefs ' + name.decode())
if sha(e[:er]) != n[0x1C0:0x1E0]: bad.append('exefs superblock')
cnt = struct.unpack_from('>H', c, d + 0x9E)[0]
info = c[d + 0xC4:d + 0xC4 + 0x900]; chunks = c[d + 0x9C4:d + 0x9C4 + cnt * 0x30]
if sha(n) != chunks[0x10:0x30]: bad.append('content hash')
if sha(chunks) != info[4:36]: bad.append('chunk records hash')
if sha(info) != c[d + 0xA4:d + 0xC4]: bad.append('info records hash')
def lz11(b):
    size = b[1] | b[2] << 8 | b[3] << 16; out = bytearray(); i = 4
    while len(out) < size:
        fl = b[i]; i += 1
        for bit in range(7, -1, -1):
            if len(out) >= size: break
            if not fl & (1 << bit): out.append(b[i]); i += 1; continue
            b0 = b[i]
            if b0 >> 4 == 0: ln = (((b0 & 15) << 4) | (b[i+1] >> 4)) + 0x11; ds = (((b[i+1] & 15) << 8) | b[i+2]) + 1; i += 3
            elif b0 >> 4 == 1: ln = (((b0 & 15) << 12) | (b[i+1] << 4) | (b[i+2] >> 4)) + 0x111; ds = (((b[i+2] & 15) << 8) | b[i+3]) + 1; i += 4
            else: ln = (b0 >> 4) + 1; ds = (((b0 & 15) << 8) | b[i+1]) + 1; i += 2
            for _ in range(ln): out.append(out[-ds])
    return bytes(out)
for i in range(10):
    name, off, size = struct.unpack_from('<8sII', e, i * 16)
    if name.strip(b'\0') == b'banner':
        bn = e[0x200 + off:0x200 + off + size]
        co, = struct.unpack_from('<I', bn, 8); wo, = struct.unpack_from('<I', bn, 0x84)
        g = lz11(bn[co:wo])
        print('banner: cgfx %d bytes (compressed %d of slot %d), cwav %s' % (len(g), wo - co, size, bn[wo:wo+4]))
        if len(g) != 0x1580 + 256 * 128 * 2 or bn[wo:wo+4] != b'CWAV': bad.append('banner')
        cw = bn[wo:]; fs, = struct.unpack_from('<I', cw, 0xC); io, = struct.unpack_from('<I', cw, 0x18); do, = struct.unpack_from('<I', cw, 0x24)
        enc, rate, le, nch = cw[io + 8], struct.unpack_from('<I', cw, io + 0xC)[0], struct.unpack_from('<I', cw, io + 0x14)[0], struct.unpack_from('<I', cw, io + 0x1C)[0]
        offs = [struct.unpack_from('<I', cw, io + 0x20 + nch * 8 + c * 0x14 + 4)[0] for c in range(nch)]
        print('sound: %d channels, PCM%d, %d Hz, %d frames (%.2f s), file %d bytes, channel offsets %s, fits: %s' % (nch, 16 if enc == 1 else 8, rate, le, le / rate, fs, offs, wo + fs <= size))
        # the HOME menu: stereo, at most 3 s (else its default beep)
        if nch != 2 or enc != 1 or le / rate > 3.0001 or wo % 0x10 or wo + fs > size: bad.append('sound')
        if do + 0x20 + le * 2 * nch != fs or offs != [0x18 + c * le * 2 for c in range(nch)] or struct.unpack_from('<I', cw, do + 4)[0] != fs - do: bad.append('sound layout')
        if len(sys.argv) > 3:   # the left channel as a WAV, to listen to
            import wave
            o = wave.open(sys.argv[3], 'wb'); o.setnchannels(1); o.setsampwidth(2); o.setframerate(rate); o.writeframes(cw[do + 0x20:do + 0x20 + le * 2]); o.close()
        if len(sys.argv) > 2: open(sys.argv[2], 'wb').write(g)
print('title id %016X' % tid_prog)
print('OK' if not bad else 'BAD: ' + ', '.join(bad))
sys.exit(1 if bad else 0)
