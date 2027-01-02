"""ALC1 and ALC3 offline validation. No revision or pack-wide identity dependency."""
import hashlib
import struct
from pathlib import Path
from collision_cook_format import cache_hash


def parse_level_cache(path, package_dir=None, coalesced=None):
    data = Path(path).read_bytes()
    if len(data) < 160 or data[:4] not in (b'ALC1', b'ALC3'):
        raise ValueError('not an ALC1 or ALC3 level cache')
    fmt = data[:4].decode('ascii')
    version, total, nk, nv, nt, ng, nn = struct.unpack_from('<7I', data, 4)
    if fmt == 'ALC3':
        nm, ns, nb, ni, nl, baked = struct.unpack_from('<6I', data, 136)
        if nb + nl != nn or nt > 1 << 24:
            raise ValueError('ALC3 counts')
        payload = nm*40 + nv*12 + nn*28 + ni*132 + ns*10 + nt*3 + ng*20
    else:
        payload = nv*12 + nt*20 + nn*32 + ng*20
    terrain = fmt == 'ALC3' and version == 4
    terrain_start = 160 + nk + payload - ng*20
    terrain_aligned = (terrain_start + 3) & ~3
    if terrain and total < terrain_aligned + 4 + ng*20:
        raise ValueError('ALC3 terrain section length')
    if ((version != int(fmt[-1]) and not terrain) or total != len(data) or total > 256*1024*1024 or
            not nk or nk % 8 or (not terrain and 160+nk+payload != total)):
        raise ValueError(fmt + ' header/length')
    if cache_hash(data[:128]+data[136:]) != struct.unpack_from('<Q', data, 128)[0]:
        raise ValueError(fmt + ' payload hash')
    key = data[160:160+nk]
    at = 0

    def text():
        nonlocal at
        n, = struct.unpack_from('<I', key, at)
        at += 4
        if at+n > len(key):
            raise ValueError(fmt + ' key text length')
        value = key[at:at+n].decode('utf-8')
        at += n
        return value

    def source():
        nonlocal at
        n, = struct.unpack_from('<Q', key, at)
        digest = key[at+8:at+40]
        if len(digest) != 32:
            raise ValueError(fmt + ' source length')
        at += 40
        return n, digest.hex()

    def verify(blob, identity, label):
        if (len(blob), hashlib.sha256(blob).hexdigest()) != identity:
            raise ValueError(fmt + ' source mismatch: '+label)

    try:
        algorithm, level = text(), text()
        if algorithm != ('level-collision-3-terrain-1' if terrain else 'level-collision-' + fmt[-1]):
            raise ValueError(fmt + ' algorithm version')
        if not level or any(c in level for c in ('/', '\\', ':', '..')):
            raise ValueError(fmt + ' unsafe level')
        config = source()
        if coalesced is not None:
            verify(Path(coalesced).read_bytes(), config, 'config')
        count, = struct.unpack_from('<I', key, at)
        at += 4
        sources = []
        for _ in range(count):
            name, identity = text(), source()
            if not name or any(c in name for c in ('/', '\\', ':', '..')):
                raise ValueError(fmt + ' unsafe package')
            if package_dir is not None:
                verify((Path(package_dir)/(name+'.upk')).read_bytes(), identity, name)
            sources.append(dict(name=name, size=identity[0], sha256=identity[1]))
        if [s['name'] for s in sources] != sorted(set(s['name'] for s in sources)):
            raise ValueError(fmt + ' source ordering')
        if level not in [s['name'] for s in sources]:
            raise ValueError(fmt + ' level source missing')
    except (struct.error, UnicodeError) as exc:
        raise ValueError(fmt + ' malformed identity') from exc
    digest = hashlib.sha256(key).hexdigest()
    if Path(path).name != level+'-'+digest+'.alc':
        raise ValueError(fmt + ' content filename mismatch')
    result = dict(format=fmt, version=version, algorithm=algorithm, level=level,
                key_sha256=digest, bytes=total, triangles=nt, vertices=nv,
                groups=ng, bvh_nodes=nn, sources=sources,
                config_size=config[0], config_sha256=config[1])
    if fmt == 'ALC3':
        result.update(meshes=nm, stored_triangles=ns, instances=ni, baked_placements=baked,
                      corner_hash=f'{struct.unpack_from("<Q", data, 120)[0]:016x}')
    if terrain:
        tiles, = struct.unpack_from('<I', data, terrain_aligned)
        end = total - ng*20
        cursor = terrain_aligned + 4 + tiles*96
        begin = cursor
        if begin > end:
            raise ValueError('ALC3 terrain tile count')
        terrain_triangles = 0
        for i in range(tiles):
            offset, group, first, x, y, width, height, world = struct.unpack_from(
                '<3I4HI', data, terrain_aligned + 4 + i*96 + 72)
            if (offset != cursor - begin or first != nt + terrain_triangles or
                    group >= ng or data[end + group*20 + 16] != 8 or
                    not 1 <= width <= 8 or not 1 <= height <= 8 or world > 1):
                raise ValueError('ALC3 terrain tile descriptor')
            cells = width * height
            flags = cursor + (width + 1)*(height + 1)*(12 if world else 2)
            cursor = (flags + (cells + 3)//4 + 3) & ~3
            if cursor > end:
                raise ValueError('ALC3 terrain tile size')
            visible = sum(not (data[flags + j//4] & (1 << (2*(j % 4)))) for j in range(cells))
            if not visible:
                raise ValueError('ALC3 terrain tile has no visible cells')
            terrain_triangles += 2*visible
        if cursor != end or nt + terrain_triangles > 2**31 - 1:
            raise ValueError('ALC3 terrain section coverage')
        result.update(terrain_tiles=tiles, terrain_bytes=end-terrain_start,
                      terrain_triangles=terrain_triangles, triangles=nt+terrain_triangles)
    return result


def parse_level_caches(directory, packages, coalesced, expected_format=None):
    """Validate a directory before using it as a single runtime cache."""
    rows = []
    for path in sorted(Path(directory).glob('*.alc')):
        info = parse_level_cache(path, packages, coalesced)
        if expected_format is None:
            expected_format = info['format']
        if info['format'] != expected_format:
            raise ValueError(f"{path}: expected {expected_format}, found {info['format']}")
        rows.append((path, info))
    return rows
