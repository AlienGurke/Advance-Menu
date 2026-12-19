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
print('title id %016X' % tid_prog)
print('OK' if not bad else 'BAD: ' + ', '.join(bad))
sys.exit(1 if bad else 0)
