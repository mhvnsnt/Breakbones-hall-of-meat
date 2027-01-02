"""Static AVM1 metadata scan. The cooked image contains no action bytecode."""

import struct

from .swf import Reader


def literal_push(data, pool):
    r = Reader(data)
    result = []
    while r.pos < len(data):
        kind = r.u8()
        if kind == 0:
            value = r.string()
        elif kind == 1:
            value = r.number("f")
        elif kind in (2, 3):
            value = None
        elif kind == 4:
            value = ("register", r.u8())
        elif kind == 5:
            value = bool(r.u8())
        elif kind == 6:
            raw = r.take(8)
            value = struct.unpack("<d", raw[4:] + raw[:4])[0]
        elif kind == 7:
            value = r.number("i")
        elif kind in (8, 9):
            index = r.u8() if kind == 8 else r.u16()
            value = pool[index] if index < len(pool) else None
        else:
            raise ValueError(f"unknown ActionPush literal type {kind}")
        result.append(value)
    return result


def instructions(data, pool=()):
    r = Reader(data)
    while r.pos < len(data):
        op = r.u8()
        if not op:
            break
        payload = r.take(r.u16()) if op >= 128 else b""
        if op == 0x88:
            p = Reader(payload)
            pool = [p.string() for _ in range(p.u16())]
        if op == 0x96:
            for literal in literal_push(payload, pool):
                yield op, literal
        elif op in (0x8e, 0x9b):
            p = Reader(payload)
            name, argc = p.string(), p.u16()
            if op == 0x8e:
                p.take(3)  # register count and preload flags
            for _ in range(argc):
                if op == 0x8e:
                    p.u8()
                p.string()
            length = p.u16()
            code = payload[p.pos:] or r.take(length)
            if len(code) != length:
                raise ValueError("function body length mismatch")
            yield op, (name, code, pool)
        elif op == 0x94:
            p = Reader(payload)
            length = p.u16()
            yield op, ("", payload[p.pos:] or r.take(length), pool)
        elif op == 0x83:
            yield op, Reader(payload).string()
        elif op == 0x87:
            yield op, Reader(payload).u8()
        else:
            yield op, None


def key_comparisons(ops):
    """Recognize direct comparisons and switch cases using a stored key code."""
    registers, keys = set(), set()
    for i, (op, value) in enumerate(ops):
        if i >= 2 and op == 0x87:
            if ops[i - 2:i] == [(0x96, "getCode"), (0x52, None)]:
                registers.add(value)
            else:
                registers.discard(value)
        if i < 1 or i + 1 >= len(ops) or op != 0x96 or type(value) not in (int, float):
            continue
        if not 1 <= value <= 255 or value != int(value) or ops[i + 1][0] not in (
                0x0e, 0x49, 0x66):
            continue
        previous_op, previous = ops[i - 1]
        stored = previous_op == 0x87 and previous in registers
        pushed = (previous_op == 0x96 and isinstance(previous, tuple) and
                  previous[0] == "register" and previous[1] in registers)
        direct = i >= 2 and ops[i - 2:i] == [(0x96, "getCode"), (0x52, None)]
        if direct or stored or pushed:
            keys.add(int(value))
    return sorted(keys)


def scanner(data, loc_keys, site, out, pool=(), handler=""):
    ops = list(instructions(data, pool))
    literals = {value for op, value in ops if op == 0x96 and isinstance(value, str)}
    for _, value in ops:
        if isinstance(value, str) and value.lower().startswith("fscommand:"):
            out["fscommands"].add(value[10:])
    for value in literals:
        folded = value.removeprefix("$").lower()
        if folded in loc_keys:
            out["localization"].add(loc_keys[folded])
    # Match the field lookup and text property operands of SetMember.
    for i in range(len(ops) - 4):
        (push, field), (get, _), (prop_op, prop), (key_op, key) = ops[i:i + 4]
        if (push != 0x96 or get not in (0x1c, 0x4e) or prop_op != 0x96 or
                prop not in ("text", "htmlText") or key_op != 0x96 or not isinstance(field, str) or
                not isinstance(key, str)):
            continue
        suffix = key.endswith("_")
        tail = [op for op, _ in ops[i + 4:i + 8]]
        if suffix:
            if len(tail) < 4 or tail[0] != 0x96 or tail[1] not in (0x1c, 0x4e) or tail[2:] not in (
                    [0x47, 0x4f], [0x21, 0x4f]):
                continue
        elif tail[0] != 0x4f:
            continue
        if key.lower() in loc_keys or (suffix and key.lower().startswith("flashui_")):
            out["text_bindings"].append({**site, "handler": handler, "field": field,
                                         "key": loc_keys.get(key.lower(), key), "prefix": suffix})
    for i, (op, value) in enumerate(ops):
        if op not in (0x8e, 0x9b, 0x94):
            continue
        name, code, local_pool = value
        if not name and op != 0x94 and i + 1 < len(ops) and ops[i + 1][0] in (0x1d, 0x4f):
            previous = ops[i - 1] if i else (0, None)
            if previous[0] == 0x96 and isinstance(previous[1], str):
                name = previous[1]
        if name:
            out["functions"].add(name)
        scanner(code, loc_keys, site, out, local_pool, name or handler)
    event = {"onKeyUp": "key_up", "onKeyDown": "key_down", "onPress": "press",
             "onRelease": "release", "onReleaseOutside": "release_outside",
             "onRollOver": "roll_over", "onRollOut": "roll_out"}.get(handler)
    keys = key_comparisons(ops) if "getCode" in literals else []
    if event or keys:
        out["listeners"].append({**site, "event": event or "key_comparison",
                                 "handler": handler, "keys": keys})
