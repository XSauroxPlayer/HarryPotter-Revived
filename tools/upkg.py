"""Minimal reader for Unreal Engine 1 packages (.u .uax .utx .unr ...): names, imports, exports.

Usage: python tools/upkg.py <package> [--exports] [--sound NAME --out file.wav]
       python tools/upkg.py <package> --texture NAME [--out file.png]   properties, palette alpha, first mip as PNG
       python tools/upkg.py <package> --scripts <folder>   the classes' UnrealScript source, <Class>.uc
"""
import struct
import sys


def compact(d, p):
    b0 = d[p]; p += 1
    neg = b0 & 0x80
    v = b0 & 0x3f
    if b0 & 0x40:
        shift = 6
        while True:
            b = d[p]; p += 1
            v |= (b & 0x7f) << shift
            shift += 7
            if not b & 0x80:
                break
    return (-v if neg else v), p


class Package:
    def __init__(self, path):
        self.d = d = open(path, 'rb').read()
        tag, ver, lic, flags, nn, no, en, eo, im, io = struct.unpack_from('<IHHIIIIIII', d, 0)
        assert tag == 0x9E2A83C1, 'not an Unreal package'
        self.version = ver
        self.names = []
        p = no
        for _ in range(nn):
            if ver >= 64:
                n, p = compact(d, p)
                s = d[p:p + n - 1].decode('latin-1'); p += n
            else:
                e = d.index(b'\0', p); s = d[p:e].decode('latin-1'); p = e + 1
            p += 4
            self.names.append(s)
        self.imports = []
        p = io
        for _ in range(im):
            cp, p = compact(d, p); cn, p = compact(d, p)
            pkg = struct.unpack_from('<i', d, p)[0]; p += 4
            on, p = compact(d, p)
            self.imports.append((self.names[cp], self.names[cn], pkg, self.names[on]))
        self.exports = []
        p = eo
        for _ in range(en):
            cls, p = compact(d, p); sup, p = compact(d, p)
            pkg = struct.unpack_from('<i', d, p)[0]; p += 4
            on, p = compact(d, p)
            fl = struct.unpack_from('<I', d, p)[0]; p += 4
            size, p = compact(d, p)
            off = 0
            if size > 0:
                off, p = compact(d, p)
            self.exports.append(dict(cls=self.objname(cls), name=self.names[on], size=size, off=off, pkg=pkg))

    def objname(self, i):
        if i < 0:
            return self.imports[-i - 1][3]
        if i > 0:
            return self.exports[i - 1]['name'] if hasattr(self, 'exports') and len(self.exports) >= i else f'export{i}'
        return 'Class'

    def properties(self, p):
        """the tagged properties at p: ({name: value or raw bytes}, end); a bool's value is its tag bit"""
        d = self.d
        props = {}
        while True:
            n, p = compact(d, p)
            name = self.names[n]
            if name == 'None':
                return props, p
            info = d[p]; p += 1
            typ, sc, arr = info & 0x0f, (info >> 4) & 7, info & 0x80
            if typ == 10:
                _, p = compact(d, p)          # struct name
            size = {0: 1, 1: 2, 2: 4, 3: 12, 4: 16}.get(sc)
            if sc == 5: size = d[p]; p += 1
            elif sc == 6: size = struct.unpack_from('<H', d, p)[0]; p += 2
            elif sc == 7: size = struct.unpack_from('<I', d, p)[0]; p += 4
            idx = 0
            if arr and typ != 3:
                b = d[p]; p += 1
                if b & 0x80:
                    if b & 0x40: idx = struct.unpack_from('>I', bytes([b & 0x3f]) + d[p:p + 3])[0]; p += 3
                    else: idx = ((b & 0x7f) << 8) | d[p]; p += 1
                else: idx = b
            key = name if not idx else f'{name}[{idx}]'
            raw = d[p:p + size]; p += size
            if typ == 3: props[key] = bool(arr)
            elif typ == 1: props[key] = raw[0]
            elif typ == 2: props[key] = struct.unpack('<i', raw)[0]
            elif typ == 4: props[key] = struct.unpack('<f', raw)[0]
            elif typ in (5, 8): props[key] = self.objname(compact(raw, 0)[0])
            elif typ == 6: props[key] = self.names[compact(raw, 0)[0]]
            else: props[key] = raw
        
    def texture(self, e):
        """(properties, palette [(r, g, b, a)], width, height, first mip's bytes) of a Texture export"""
        d = self.d
        props, p = self.properties(e['off'])
        mips, p = compact(d, p)
        if self.version >= 63:
            p += 4
        size, p = compact(d, p)
        data = d[p:p + size]; p += size
        w, h = struct.unpack_from('<ii', d, p)
        pal = []
        pe = next((x for x in self.exports if x['name'] == props.get('Palette') and x['cls'] == 'Palette'), None)
        if pe:
            _, q = self.properties(pe['off'])
            n, q = compact(d, q)
            pal = [tuple(d[q + 4 * i:q + 4 * i + 4]) for i in range(n)]
        return props, pal, w, h, data

    def text(self, e):
        """a TextBuffer's text (properties, Pos, Top, then the string)"""
        d = self.d
        _, p = self.properties(e['off'])
        p += 8
        n, p = compact(d, p)
        if n < 0:   # UTF-16
            return d[p:p - 2 * n].decode('utf-16-le').rstrip('\0')
        return d[p:p + n].decode('latin-1').rstrip('\0')

    def sound_data(self, e):
        """the WAV bytes of a Sound export (properties 'None', then format name, [lazy array] size, data)"""
        d = self.d
        p = e['off']
        n, p = compact(d, p)          # property list: just 'None' expected
        assert self.names[n] == 'None', self.names[n]
        fmt, p = compact(d, p)
        if self.version >= 63:
            p += 4                    # lazy array skip offset
        size, p = compact(d, p)
        return self.names[fmt], d[p:p + size]


if __name__ == '__main__':
    pk = Package(sys.argv[1])
    if '--scripts' in sys.argv:
        import os
        out = sys.argv[sys.argv.index('--scripts') + 1]
        os.makedirs(out, exist_ok=True)
        for e in pk.exports:
            if e['cls'] == 'TextBuffer' and e['name'] == 'ScriptText' and e['pkg'] > 0 and e['size'] > 0:
                cls = pk.exports[e['pkg'] - 1]['name']
                open(os.path.join(out, cls + '.uc'), 'w', encoding='utf-8', newline='').write(pk.text(e))
    elif '--texture' in sys.argv:
        name = sys.argv[sys.argv.index('--texture') + 1]
        e = next(e for e in pk.exports if e['name'].lower() == name.lower() and e['cls'] == 'Texture')
        props, pal, w, h, data = pk.texture(e)
        print({k: v for k, v in props.items() if not isinstance(v, bytes)})
        print(f'{w}x{h}, palette {len(pal)} colours, alpha values {sorted(set(c[3] for c in pal))[:8]}, '
              f'index 0 {pal[0] if pal else None}, texels at index 0: {data.count(0)} of {len(data)}')
        if '--out' in sys.argv and pal and len(data) == w * h:
            from PIL import Image
            im = Image.new('RGBA', (w, h))
            im.putdata([pal[i] for i in data])
            im.save(sys.argv[sys.argv.index('--out') + 1])
    elif '--sound' in sys.argv:
        name = sys.argv[sys.argv.index('--sound') + 1]
        e = next(e for e in pk.exports if e['name'].lower() == name.lower() and e['cls'] == 'Sound')
        fmt, data = pk.sound_data(e)
        open(sys.argv[sys.argv.index('--out') + 1], 'wb').write(data)
        print(fmt, len(data))
    else:
        print('version', pk.version, 'names', len(pk.names), 'exports', len(pk.exports))
        if '--exports' in sys.argv:
            for e in pk.exports:
                print(e['cls'], e['name'], e['size'])
