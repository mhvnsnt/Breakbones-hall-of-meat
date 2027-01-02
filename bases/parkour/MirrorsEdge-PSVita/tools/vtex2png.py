#!/usr/bin/env python3
# Decode one or more VTX1 container textures to PNG (host diagnostic).
import struct, sys, zlib, os

def dxt_color(c, fmt):
    if fmt == 1:  # DXT1
        c0 = c[0] | (c[1] << 8); c1 = c[2] | (c[3] << 8)
        def rgb(v): return ((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
        a, b = rgb(c0), rgb(c1)
        out = [a, b]
        if c0 > c1:
            out.append(tuple((2 * a[i] + b[i]) // 3 for i in range(3)))
            out.append(tuple((a[i] + 2 * b[i]) // 3 for i in range(3)))
        else:
            out.append(tuple((a[i] + b[i]) // 2 for i in range(3)))
            out.append((0, 0, 0))
        return out, None
    else:  # DXT5: alpha from first 8 bytes, then color
        a0, a1 = c[0], c[1]
        ab = [a0, a1]
        if a0 > a1:
            ab += [((7 - i) * a0 + i * a1) // 7 for i in range(1, 7)]
        else:
            ab += [((5 - i) * a0 + i * a1) // 5 for i in range(1, 5)] + [0, 255]
        c0 = c[8] | (c[9] << 8); c1 = c[10] | (c[11] << 8)
        def rgb(v): return ((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
        a, b = rgb(c0), rgb(c1)
        col = [a, b,
               tuple((2 * a[i] + b[i]) // 3 for i in range(3)),
               tuple((a[i] + 2 * b[i]) // 3 for i in range(3))]
        return col, ab

def decode(data, fmt, w, h):
    out = bytearray(w * h * 4)
    bw, bh = (w + 3) // 4, (h + 3) // 4
    stride = 8 if fmt == 1 else 16
    for by in range(bh):
        for bx in range(bw):
            off = (by * bw + bx) * stride
            blk = data[off:off + stride]
            col, alpha = dxt_color(blk, fmt)
            bits = struct.unpack('<I', blk[4:8] if fmt == 1 else blk[12:16])[0]
            abits = None
            if fmt != 1:
                abits = int.from_bytes(blk[2:8], 'little')
            for py in range(4):
                for px in range(4):
                    x, y = bx * 4 + px, by * 4 + py
                    if x >= w or y >= h: continue
                    idx = (bits >> (2 * (py * 4 + px))) & 3
                    r, g, b = col[idx]
                    a = 255
                    if fmt != 1:
                        a = alpha[(abits >> (3 * (py * 4 + px))) & 7]
                    o = 4 * (y * w + x)
                    out[o:o + 4] = bytes((r, g, b, a))
    return bytes(out)

def write_png(path, w, h, rgba):
    raw = b''.join(b'\x00' + rgba[4 * y * w:4 * (y + 1) * w] for y in range(h))
    def chunk(t, d):
        c = struct.pack('>I', len(d)) + t + d
        return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')
    open(path, 'wb').write(png)

def main():
    outdir = sys.argv[1]
    os.makedirs(outdir, exist_ok=True)
    for path in sys.argv[2:]:
        d = open(path, 'rb').read()
        if d[:4] != b'VTX1': print("not VTX1", path); continue
        ver, fmt = struct.unpack('<HB', d[4:7])
        w = struct.unpack('<H', d[8:10])[0]; h = struct.unpack('<H', d[10:12])[0]
        mips, namelen = struct.unpack('<HH', d[12:16])
        name = d[24:24 + namelen].decode()
        moff = 24 + namelen
        off, size, mw, mh, _ = struct.unpack('<IIHHI', d[moff:moff + 16])
        rgba = decode(d[off:off + size], fmt, mw, mh)
        p = os.path.join(outdir, os.path.basename(path) + '.png')
        write_png(p, mw, mh, rgba)
        print(p, name, fmt, mw, mh)

if __name__ == '__main__':
    main()
