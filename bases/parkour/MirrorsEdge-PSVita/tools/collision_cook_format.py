"""ACC1 pack preflight. Hashes are two seeded XXH32 lanes, not signatures."""
import hashlib
import struct
from pathlib import Path

MASK = 0xffffffff
P1, P2, P3, P4, P5 = 2654435761, 2246822519, 3266489917, 668265263, 374761393

def _rot(x, n):
    x &= MASK
    return ((x << n) | (x >> (32-n))) & MASK

def xxh32(data, seed=0):
    n = len(data)
    at = 0
    if n >= 16:
        a, b, c, d = (seed+P1+P2)&MASK, (seed+P2)&MASK, seed, (seed-P1)&MASK
        while at+16 <= n:
            x, y, z, w = struct.unpack_from('<4I', data, at)
            a = (_rot(a+x*P2, 13)*P1)&MASK
            b = (_rot(b+y*P2, 13)*P1)&MASK
            c = (_rot(c+z*P2, 13)*P1)&MASK
            d = (_rot(d+w*P2, 13)*P1)&MASK
            at += 16
        h = (_rot(a, 1)+_rot(b, 7)+_rot(c, 12)+_rot(d, 18))&MASK
    else:
        h = (seed+P5)&MASK
    h = (h+n)&MASK
    while at+4 <= n:
        h = (_rot(h+struct.unpack_from('<I', data, at)[0]*P3, 17)*P4)&MASK
        at += 4
    for x in data[at:]:
        h = (_rot(h+x*P5, 11)*P1)&MASK
    h ^= h >> 15
    h = (h*P2)&MASK
    h ^= h >> 13
    h = (h*P3)&MASK
    return h ^ (h >> 16)

def cache_hash(data):
    return xxh32(data) | (xxh32(data, 0x9e3779b1) << 32)

def parse_acc(path, package_dir=None, coalesced=None, expected_pack_id=None):
    data = Path(path).read_bytes()
    if len(data)<144 or data[:4]!=b'ACC1':
        raise ValueError('not an ACC1 collision world')
    version, header, size, nk, nv, nt, ng, nn, ns = struct.unpack_from('<9I', data, 4)
    ni = struct.unpack_from('<I', data, 136)[0]
    blocks = struct.unpack_from('<I', data, 140)[0]
    if version!=3 or header!=144 or size!=len(data) or size>0x7fffffff or blocks!=6:
        raise ValueError('ACC1 header/version/length')
    if nk%4 or not nk or not 0<ni<=nk or header+nk+blocks*12>size:
        raise ValueError('ACC1 section lengths')
    # Integrity before structure: any flipped byte is a hash mismatch, and only
    # a file that matches its hash can be checked for a well-formed block table.
    if cache_hash(data[:128]+data[136:])!=struct.unpack_from('<Q', data, 128)[0]:
        raise ValueError('ACC1 payload hash mismatch')
    raw_sizes = (nv*12, nt*16, nt*4, nn*32, ng*20, ns)
    table, stored_total = [], 0
    for i in range(blocks):
        raw, stored, method = struct.unpack_from('<3I', data, header+nk+i*12)
        if raw!=raw_sizes[i] or method not in (0,1,2) or stored>raw or (method==0 and stored!=raw):
            raise ValueError('ACC1 block table')
        table.append({'raw': raw, 'stored': stored, 'method': method})
        stored_total += stored
    if header+nk+blocks*12+stored_total!=size:
        raise ValueError('ACC1 block total')
    key = memoryview(data)[144:144+ni]
    at = 0
    def u32():
        nonlocal at
        n = struct.unpack_from('<I', key, at)[0]
        at += 4
        return n
    def text():
        nonlocal at
        n = u32()
        if at+n>len(key):
            raise ValueError('ACC1 key text length')
        s = bytes(key[at:at+n]).decode('utf-8')
        at += n
        return s
    def source():
        nonlocal at
        n = struct.unpack_from('<Q', key, at)[0]
        at += 8
        if at+32>len(key):
            raise ValueError('ACC1 SHA256 length')
        digest = bytes(key[at:at+32]).hex()
        at += 32
        return n, digest
    def hex64(s):
        return len(s)==64 and all(c in '0123456789abcdef' for c in s)
    try:
        revision = text()
        if not hex64(revision):
            raise ValueError('ACC1 converter revision')
        pack_offset = 144+at+4
        pack_id = text()
        if not hex64(pack_id) or (expected_pack_id is not None and pack_id!=expected_pack_id):
            raise ValueError('ACC1 pack-id mismatch')
        levels = [text() for _ in range(u32())]
        sources = []
        for _ in range(u32()):
            name = text()
            if not name or '/' in name or '\\' in name or ':' in name or '..' in name:
                raise ValueError('ACC1 unsafe source name')
            source_size, source_hash = source()
            if package_dir is not None:
                blob = (Path(package_dir)/(name+'.upk')).read_bytes()
                if len(blob)!=source_size or hashlib.sha256(blob).hexdigest()!=source_hash:
                    raise ValueError('ACC1 source mismatch: '+name)
            sources.append({'name': name, 'size': source_size, 'sha256': source_hash})
        cfg_size, cfg_hash = source()
        if coalesced is not None:
            config = Path(coalesced).read_bytes()
            if len(config)!=cfg_size or hashlib.sha256(config).hexdigest()!=cfg_hash:
                raise ValueError('ACC1 config mismatch')
        if at!=ni:
            raise ValueError('ACC1 source identity length')
    except (struct.error, UnicodeError, IndexError) as e:
        raise ValueError('malformed ACC1 key') from e
    return {'magic': 'ACC1', 'version': version, 'converter_revision': revision,
            'pack_id': pack_id, 'pack_id_offset': pack_offset,
            'source_identity_bytes': ni, 'vertices': nv, 'triangles': nt,
            'groups': ng, 'bvh_nodes': nn, 'levels': levels, 'sources': sources,
            'key_bytes': nk, 'config_size': cfg_size, 'config_sha256': cfg_hash,
            'blocks': table, 'payload_bytes': stored_total,
            'uncompressed_bytes': sum(b['raw'] for b in table)}


def bind_acc(source, destination, pack_id, package_dir, coalesced):
    # Validate the draft's complete source SHA256s BEFORE emitting a cache.
    info = parse_acc(source, package_dir, coalesced)
    data = bytearray(Path(source).read_bytes())
    at = info['pack_id_offset']
    data[at:at+64] = pack_id.encode('ascii')
    struct.pack_into('<Q', data, 128, cache_hash(data[:128]+data[136:]))
    Path(destination).parent.mkdir(parents=True, exist_ok=True)
    Path(destination).write_bytes(data)
    info['pack_id'] = pack_id
    return info
