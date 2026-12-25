"""Read a PSARC (v1.4, zlib) archive: list and extract files."""
import struct, sys, zlib, hashlib

class Psarc:
    def __init__(self, path):
        self.f = f = open(path, 'rb')
        h = f.read(32)
        (self.magic, maj, mn, self.comp, self.toclen, self.esz, self.n,
         self.bs, self.flags) = struct.unpack('>4sHH4sIIIII', h)
        assert self.magic == b'PSAR', self.magic
        toc = f.read(self.toclen - 32)
        self.entries = []
        for i in range(self.n):
            e = toc[i*self.esz:(i+1)*self.esz]
            md5, blk = e[:16], struct.unpack('>I', e[16:20])[0]
            size = int.from_bytes(e[20:25], 'big'); off = int.from_bytes(e[25:30], 'big')
            self.entries.append((md5, blk, size, off))
        # block size table: 2 bytes per block when block size is 64 KiB
        self.bw = 2 if self.bs <= 0x10000 else 3 if self.bs <= 0x1000000 else 4
        rest = toc[self.n*self.esz:]
        self.blocks = [int.from_bytes(rest[i:i+self.bw], 'big') for i in range(0, len(rest) - self.bw + 1, self.bw)]
        names = self.read(0).decode('latin1').split('\n')
        self.names = ['<manifest>'] + names

    def read(self, i):
        md5, blk, size, off = self.entries[i]
        out = bytearray(); f = self.f; f.seek(off)
        while len(out) < size:
            want = min(self.bs, size - len(out))
            z = self.blocks[blk] or self.bs; blk += 1
            data = f.read(z)
            out += data if z == want else zlib.decompress(data)   # stored when size == length
        return bytes(out)

    def find(self, name):
        return self.names.index(name)

if __name__ == '__main__':
    p = Psarc(sys.argv[1])
    if len(sys.argv) > 3:   # psarc.py <archive> <member> <out>
        open(sys.argv[3], 'wb').write(p.read(p.find(sys.argv[2]))); sys.exit()
    print('files', p.n, 'block', p.bs, 'flags', p.flags, 'bw', p.bw)
    for i, (md5, blk, size, off) in enumerate(p.entries[1:], 1):
        print(f'{size:>11} {off:>11x} {p.names[i]}')
