"""DOL executable loader."""
import struct


class Section:
    def __init__(self, idx, kind, offset, addr, size, data):
        self.idx = idx
        self.kind = kind  # 'text' or 'data'
        self.offset = offset
        self.addr = addr
        self.size = size
        self.data = data

    def contains(self, a):
        return self.addr <= a < self.addr + self.size

    def __repr__(self):
        return f"<{self.kind}{self.idx} {self.addr:08X}-{self.addr + self.size:08X}>"


class Dol:
    def __init__(self, path):
        raw = open(path, "rb").read()
        self.raw = raw
        offs = struct.unpack(">18I", raw[0:72])
        addrs = struct.unpack(">18I", raw[72:144])
        sizes = struct.unpack(">18I", raw[144:216])
        self.bss_addr, self.bss_size, self.entry = struct.unpack(">3I", raw[216:228])
        self.sections = []
        for i in range(18):
            if not sizes[i]:
                continue
            kind = "text" if i < 7 else "data"
            idx = i if i < 7 else i - 7
            self.sections.append(Section(idx, kind, offs[i], addrs[i], sizes[i],
                                         raw[offs[i]:offs[i] + sizes[i]]))
        self.text = [s for s in self.sections if s.kind == "text"]
        self.data = [s for s in self.sections if s.kind == "data"]

    def section_of(self, a):
        for s in self.sections:
            if s.contains(a):
                return s
        return None

    def is_text(self, a):
        return any(s.contains(a) for s in self.text)

    def read32(self, a):
        s = self.section_of(a)
        if s is None or a + 4 > s.addr + s.size:
            return None
        o = a - s.addr
        return struct.unpack_from(">I", s.data, o)[0]

    def text_words(self):
        for s in self.text:
            for o in range(0, s.size, 4):
                yield s.addr + o, struct.unpack_from(">I", s.data, o)[0]
