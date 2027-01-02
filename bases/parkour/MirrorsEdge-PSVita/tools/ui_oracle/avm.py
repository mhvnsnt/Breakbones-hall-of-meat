"""AVM1 values, scopes and action dispatch for the Chapter 1 opcode subset."""

from collections import Counter
import math
import operator
import struct

from movie import string, u16


class Undefined:
    def __repr__(self):
        return "undefined"


UNDEFINED = Undefined()
NAN = float("nan")
INF = float("inf")

PROPERTIES = (
    "_x", "_y", "_xscale", "_yscale", "_currentframe", "_totalframes", "_alpha",
    "_visible", "_width", "_height", "_rotation", "_target", "_framesloaded",
    "_name", "_droptarget", "_url", "_highquality", "_focusrect", "_soundbuftime",
    "_quality", "_xmouse", "_ymouse",
)
CLIP_DEFAULTS = dict.fromkeys(("_x", "_y", "_width", "_height", "_rotation",
                              "_xmouse", "_ymouse"), 0.0)
CLIP_DEFAULTS.update(_xscale=100.0, _yscale=100.0, _alpha=100.0, _visible=True)


class Object:
    def __init__(self, prototype=None, kind="object"):
        self.prototype = prototype
        self.kind = kind
        self.props = {}
        self.flags = {}
        self.items = []
        self.native = None
        self.block = None
        self.scope = ()
        self.pool = ()
        self.name = ""


class Clip(Object):
    def __init__(self, prototype, name, parent, symbol, depth):
        super().__init__(prototype, "movieclip")
        self.name = name
        self.parent = parent
        self.symbol = symbol
        self.depth = depth
        self.authored = {}
        self.placements = {}
        self.children = {}
        self.props.update(CLIP_DEFAULTS)
        if symbol:
            self.props.update(symbol.props)
        self.frame = 0
        self.playing = True
        self.live = True

    @property
    def frames(self):
        return self.symbol.frames if self.symbol else ()


def primitive(value):
    return as_string(value) if isinstance(value, Object) else value


def number(value):
    if value is None:
        return 0.0
    if isinstance(value, (float, int, bool)):
        return float(value)
    if isinstance(value, str):
        try:
            return float(value.strip() or "0")
        except ValueError:
            if value.lower().startswith("0x"):
                try:
                    return float(int(value, 16))
                except (ValueError, OverflowError):
                    pass
    return NAN


def integer(value):
    value = number(value)
    return int(value) if math.isfinite(value) else 0


def int32(value):
    return ((integer(value) + (1 << 31)) % (1 << 32)) - (1 << 31)


def as_string(value):
    if value is UNDEFINED:
        return "undefined"
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, (float, int)):
        if math.isnan(value):
            return "NaN"
        if math.isinf(value):
            return "Infinity" if value > 0 else "-Infinity"
        if int(value) == value and abs(value) < 1e21:
            return str(int(value))
        return format(value, ".15g")
    if isinstance(value, Clip):
        path = []
        while value.parent:
            path.append(value.name)
            value = value.parent
        return ".".join(["_level0", *reversed(path)])
    if isinstance(value, Object):
        if value.kind == "array":
            return ",".join("" if item is UNDEFINED or item is None else as_string(item)
                            for item in value.items)
        return "[object Object]"
    return value


def truth(value):
    return bool(value) and value is not UNDEFINED and not (
        isinstance(value, float) and math.isnan(value)
    )


def loose_equal(left, right):
    if left is UNDEFINED or left is None:
        return right is UNDEFINED or right is None
    if right is UNDEFINED or right is None:
        return False
    if isinstance(left, Object) and isinstance(right, Object):
        return left is right
    left, right = primitive(left), primitive(right)
    if isinstance(left, str) and isinstance(right, str):
        return left == right
    return number(left) == number(right)


def divide(left, right):
    if right:
        return left / right
    if left == 0 or math.isnan(left):
        return NAN
    return math.copysign(INF, math.copysign(1, left) * math.copysign(1, right))


def remainder(left, right):
    return math.fmod(left, right) if right and math.isfinite(left) else NAN


def index_of(value):
    name = as_string(value)
    if not name or len(name) > 10 or not name.isascii() or not name.isdecimal():
        return None
    index = int(name)
    return index if str(index) == name else None


OPCODES = {
    0x00: "End", 0x06: "Play", 0x07: "Stop", 0x0B: "Subtract", 0x0C: "Multiply",
    0x0D: "Divide", 0x12: "Not", 0x15: "StringExtract", 0x17: "Pop",
    0x18: "ToInteger", 0x1C: "GetVariable", 0x1D: "SetVariable", 0x22: "GetProperty",
    0x23: "SetProperty", 0x26: "Trace", 0x34: "GetTime", 0x3A: "Delete",
    0x3C: "DefineLocal", 0x3D: "CallFunction", 0x3E: "Return", 0x3F: "Modulo",
    0x40: "NewObject", 0x41: "DefineLocal2", 0x42: "InitArray", 0x43: "InitObject",
    0x44: "TypeOf", 0x47: "Add2", 0x48: "Less2", 0x49: "Equals2",
    0x4C: "PushDuplicate", 0x4E: "GetMember", 0x4F: "SetMember", 0x50: "Increment",
    0x51: "Decrement", 0x52: "CallMethod", 0x55: "Enumerate2", 0x60: "BitAnd",
    0x64: "BitRShift", 0x66: "StrictEquals", 0x67: "Greater", 0x81: "GotoFrame",
    0x83: "GetURL", 0x87: "StoreRegister", 0x88: "ConstantPool", 0x8C: "GoToLabel",
    0x8E: "DefineFunction2", 0x94: "With", 0x96: "Push", 0x99: "Jump",
    0x9B: "DefineFunction", 0x9D: "If", 0x9F: "GotoFrame2",
}


def numeric(operation):
    return lambda left, right: operation(number(left), number(right))


def less(left, right):
    left, right = primitive(left), primitive(right)
    if isinstance(left, str) and isinstance(right, str):
        return left < right
    left, right = number(left), number(right)
    return UNDEFINED if math.isnan(left) or math.isnan(right) else left < right


def add(left, right):
    left, right = primitive(left), primitive(right)
    if isinstance(left, str) or isinstance(right, str):
        return as_string(left) + as_string(right)
    return number(left) + number(right)


BINARY = {
    0x0B: numeric(operator.sub), 0x0C: numeric(operator.mul), 0x0D: numeric(divide),
    0x3F: numeric(remainder), 0x47: add, 0x48: less, 0x49: loose_equal,
    0x60: lambda left, right: float(int32(left) & int32(right)),
    0x64: lambda left, right: float(int32(left) >> (int32(right) & 31)),
    0x66: lambda left, right: type(left) is type(right) and left == right,
    0x67: lambda left, right: less(right, left),
}


class VM:
    def __init__(self):
        self.object_proto = Object()
        self.array_proto = Object(self.object_proto)
        self.function_proto = Object(self.object_proto)
        self.clip_proto = Object(self.object_proto)
        self.string_proto = Object(self.object_proto)
        self.global_object = Object(self.object_proto)
        self.root = None
        self.depth = 0
        self.ops = Counter()
        self.missing = Counter()
        self.budget = 0

    def array(self, values=()):
        result = Object(self.array_proto, "array")
        result.items.extend(values)
        return result

    def native(self, table, name, handler):
        result = Object(self.function_proto, "function")
        result.native = handler
        result.name = name
        table[name] = result
        return result

    def from_json(self, value):
        if isinstance(value, list):
            return self.array(self.from_json(item) for item in value)
        if isinstance(value, dict):
            result = Object(self.object_proto)
            result.props.update((key, self.from_json(item)) for key, item in value.items())
            return result
        return float(value) if type(value) is int else value

    def member(self, obj, key):
        """Return the member and whether it exists, even when undefined."""
        name = as_string(key)
        if isinstance(obj, str):
            if name == "length":
                return float(len(obj)), True
            obj = self.string_proto
        if not isinstance(obj, Object):
            return UNDEFINED, False
        if obj.kind == "array":
            if name == "length":
                return float(len(obj.items)), True
            index = index_of(name)
            if index is not None and index < len(obj.items):
                return obj.items[index], True
        if isinstance(obj, Clip):
            virtual = {
                "_parent": obj.parent if obj.parent is not None else UNDEFINED,
                "_root": self.root, "_level0": self.root, "_name": obj.name,
                "_target": as_string(obj), "_currentframe": float(obj.frame or 1),
                "_totalframes": float(len(obj.frames) or 1),
                "_framesloaded": float(len(obj.frames) or 1),
            }
            if name in virtual:
                return virtual[name], True
            if name in ("textWidth", "textHeight"):
                return obj.props.get("_width" if name == "textWidth" else "_height", 0.0), True
        current = obj
        while current is not None:
            if name in current.props:
                return current.props[name], True
            current = current.prototype
        if obj.kind == "function" and name == "prototype":
            obj.props[name] = Object(self.object_proto)
            obj.flags[name] = 1
            return obj.props[name], True
        return UNDEFINED, False

    def get(self, obj, key):
        return self.member(obj, key)[0]

    def put(self, obj, key, value):
        if not isinstance(obj, Object):
            return
        name = as_string(key)
        if obj.flags.get(name, 0) & 4:
            return
        if obj.kind == "array":
            index = index_of(name)
            if name == "length" or index is not None:
                length = integer(value) if name == "length" else max(index + 1, len(obj.items))
                if not 0 <= length <= 1_000_000:
                    raise ValueError(f"array length out of range: {length}")
                del obj.items[length:]
                obj.items.extend([UNDEFINED] * (length - len(obj.items)))
                if index is not None:
                    obj.items[index] = value
                return
        obj.props[name] = value
        if isinstance(obj, Clip) and name in ("text", "htmlText"):
            obj.props["htmlText" if name == "text" else "text"] = value

    def lookup(self, scope, name):
        if ":" in name or "." in name or "/" in name:
            parts = name.replace(":", ".").replace("/", ".").split(".")
            if not parts[0]:
                obj, parts = self.root, parts[1:]
            else:
                obj, _ = self.lookup(scope, parts.pop(0))
            while len(parts) > 1:
                obj = self.get(obj, parts.pop(0))
            return (self.get(obj, parts[0]), obj) if parts else (obj, None)
        if name == "this":
            for obj in reversed(scope):
                if not isinstance(obj, Clip) and name in obj.props:
                    return obj.props[name], obj
            return (scope[0], scope[0]) if scope else (UNDEFINED, None)
        if name in ("_global", "_root", "_level0"):
            return (self.global_object if name == "_global" else self.root), None
        for obj in (*reversed(scope), self.global_object):
            value, found = self.member(obj, name)
            if found:
                return value, obj
        return UNDEFINED, None

    def set_variable(self, scope, target, name, value):
        _, owner = self.lookup(scope, name)
        if ":" in name or "." in name or "/" in name:
            name = name.replace(":", ".").replace("/", ".").split(".")[-1]
        self.put(target if owner is None else owner, name, value)

    def call(self, fn, this, args):
        if not isinstance(fn, Object) or fn.kind != "function":
            return UNDEFINED
        if fn.native:
            return fn.native(this, args)
        if self.depth >= 128:
            raise ValueError("AVM1 call depth exceeded")
        block = fn.block
        local = Object()
        registers = [UNDEFINED] * 256
        preload = 1
        flags = block.flags
        if not flags & 2:
            local.props["this"] = this
        if not flags & 8 or flags & 4:
            arguments = self.array(args)
            local.props["arguments"] = arguments
        else:
            arguments = UNDEFINED
        for bit, value in ((1, this), (4, arguments), (16, UNDEFINED), (64, self.root),
                           (128, self.get(this, "_parent")), (256, self.global_object)):
            if flags & bit:
                registers[preload] = value
                preload += 1
        for index, (register, name) in enumerate(block.params):
            value = args[index] if index < len(args) else UNDEFINED
            if register:
                registers[register] = value
            else:
                local.props[name] = value
        self.depth += 1
        try:
            # Frame-defined functions retain their defining timeline scope.
            target = next((obj for obj in reversed(fn.scope) if isinstance(obj, Clip)), self.root)
            return self.execute(block, target, (*fn.scope, local), registers, fn.pool)
        finally:
            self.depth -= 1

    def call_named(self, name, receiver, args):
        fn = self.get(receiver, name)
        if not isinstance(fn, Object) or fn.kind != "function":
            raise ValueError(f"{as_string(receiver)} has no method {name}")
        return self.call(fn, receiver, args)

    def script(self, block, target):
        return self.execute(block, target, (target,), [UNDEFINED] * 256, ())

    def execute(self, block, target, scope, registers, pool):
        stack = []
        with_scopes = []
        pc = next(iter(block.instructions), block.end)

        def pop():
            return stack.pop() if stack else UNDEFINED

        def arguments():
            count = integer(pop())
            if not 0 <= count <= len(stack):
                raise ValueError(f"{block.where}: invalid argument count {count}")
            return [pop() for _ in range(count)]

        while pc != block.end:
            if pc not in block.instructions:
                raise ValueError(f"{block.where}: invalid action offset {pc}")
            while with_scopes and not with_scopes[-1][0] <= pc < with_scopes[-1][1]:
                with_scopes.pop()
                scope = scope[:-1]
            op, pc, data = block.instructions[pc]
            self.ops[op] += 1
            self.budget -= 1
            if self.budget <= 0:
                raise ValueError(f"{block.where}: per-tick opcode budget exceeded")
            if op == 0:
                break
            if op in BINARY:
                right, left = pop(), pop()
                stack.append(BINARY[op](left, right))
            elif op == 0x96:
                stack.extend(self.push_values(data, pool, registers))
            elif op == 0x88:
                values, at = [], 2
                for _ in range(u16(data)):
                    value, at = string(data, at)
                    values.append(value)
                pool = tuple(values)
            elif op == 0x87:
                registers[data[0]] = stack[-1] if stack else UNDEFINED
            elif op == 0x4C:
                value = pop()
                stack.extend((value, value))
            elif op in (0x17, 0x26):
                pop()
            elif op == 0x12:
                stack.append(not truth(pop()))
            elif op == 0x15:
                count, start, source = integer(pop()), integer(pop()), as_string(pop())
                start = max(start - 1, 0)
                stack.append(source[start:start + max(count, 0)])
            elif op == 0x18:
                stack.append(float(integer(pop())))
            elif op in (0x50, 0x51):
                stack.append(number(pop()) + (1 if op == 0x50 else -1))
            elif op == 0x44:
                value = pop()
                names = {Undefined: "undefined", type(None): "null", str: "string",
                         bool: "boolean", float: "number", int: "number"}
                stack.append(value.kind if isinstance(value, Object) and value.kind != "array"
                             else names.get(type(value), "object"))
            elif op == 0x1C:
                stack.append(self.lookup(scope, as_string(pop()))[0])
            elif op == 0x1D:
                value, name = pop(), as_string(pop())
                self.set_variable(scope, target, name, value)
            elif op in (0x3C, 0x41):
                if op == 0x3C:
                    value, name = pop(), as_string(pop())
                    scope[-1].props[name] = value
                else:
                    scope[-1].props.setdefault(as_string(pop()), UNDEFINED)
            elif op in (0x4E, 0x4F, 0x3A):
                if op == 0x4F:
                    value, name, obj = pop(), pop(), pop()
                    self.put(obj, name, value)
                else:
                    name, obj = pop(), pop()
                    stack.append(self.get(obj, name) if op == 0x4E else self.delete(obj, name))
            elif op in (0x22, 0x23):
                value = pop() if op == 0x23 else UNDEFINED
                index, obj = integer(pop()), pop()
                if isinstance(obj, str):
                    obj = self.lookup(scope, obj)[0] if obj else target
                name = PROPERTIES[index] if 0 <= index < len(PROPERTIES) else None
                if op == 0x22:
                    stack.append(self.get(obj, name) if name is not None else UNDEFINED)
                elif name is not None:
                    self.put(obj, name, value)
            elif op in (0x3D, 0x40, 0x52):
                name = pop()
                if op == 0x52:
                    receiver = pop()
                    fn = receiver if name is UNDEFINED or name == "" else self.get(receiver, name)
                else:
                    fn, owner = self.lookup(scope, as_string(name))
                    receiver = owner if isinstance(owner, Clip) else self.lookup(scope, "this")[0]
                args = arguments()
                if not isinstance(fn, Object) or fn.kind != "function":
                    self.missing[f"{OPCODES[op]} {as_string(name)}"] += 1
                if op == 0x40:
                    proto = self.get(fn, "prototype")
                    receiver = Object(proto if isinstance(proto, Object) else self.object_proto)
                value = self.call(fn, receiver, args)
                stack.append(receiver if op == 0x40 and not isinstance(value, Object) else value)
            elif op in (0x8E, 0x9B):
                fn = Object(self.function_proto, "function")
                fn.block, fn.name, fn.scope, fn.pool = data, data.name, scope, pool
                if data.name:
                    self.put(scope[-1], data.name, fn)
                else:
                    stack.append(fn)
            elif op == 0x3E:
                return pop()
            elif op == 0x42:
                stack.append(self.array(arguments()))
            elif op == 0x43:
                count = integer(pop())
                obj = Object(self.object_proto)
                for _ in range(count):
                    value, name = pop(), as_string(pop())
                    obj.props[name] = value
                stack.append(obj)
            elif op == 0x55:
                obj = pop()
                stack.append(None)
                stack.extend(self.enumerate(obj))
            elif op == 0x94:
                obj = pop()
                if isinstance(obj, Object):
                    scope += (obj,)
                    with_scopes.append((pc, data))
                else:
                    pc = data
            elif op == 0x99 or op == 0x9D and truth(pop()):
                pc = data
            elif op == 0x9D:
                continue
            elif op == 0x34:
                stack.append(float(self.ms))
            elif op == 0x83:
                url, at = string(data)
                self.url(url, string(data, at)[0])
            elif op in (0x06, 0x07):
                target.playing = op == 0x06
            elif op == 0x81:
                self.goto(target, u16(data) + 1, target.playing)
            elif op == 0x8C:
                self.goto(target, string(data)[0], target.playing)
            elif op == 0x9F:
                flags = data[0]
                frame = pop()
                if flags & 2:
                    frame = number(frame) + u16(data, 1)
                self.goto(target, frame, bool(flags & 1))
            else:
                raise ValueError(f"{block.where}: unsupported opcode 0x{op:02x}")
        return UNDEFINED

    def push_values(self, data, pool, registers):
        at = 0
        while at < len(data):
            kind = data[at]
            at += 1
            if kind == 0:
                value, at = string(data, at)
            elif kind in (1, 7):
                value = float(struct.unpack_from("<f" if kind == 1 else "<i", data, at)[0])
                at += 4
            elif kind in (2, 3):
                value = None if kind == 2 else UNDEFINED
            elif kind in (4, 5, 8, 9):
                index = u16(data, at) if kind == 9 else data[at]
                at += 2 if kind == 9 else 1
                if kind == 4:
                    value = registers[index]
                elif kind == 5:
                    value = bool(index)
                else:
                    value = pool[index]
            elif kind == 6:
                value = struct.unpack("<d", data[at + 4:at + 8] + data[at:at + 4])[0]
                at += 8
            else:
                raise ValueError(f"unsupported Push type {kind}")
            yield value

    def delete(self, obj, key):
        name = as_string(key)
        if not isinstance(obj, Object) or obj.flags.get(name, 0) & 2:
            return False
        obj.flags.pop(name, None)
        index = index_of(name) if obj.kind == "array" else None
        if index is not None and index < len(obj.items):
            obj.items[index] = UNDEFINED
        else:
            obj.props.pop(name, None)
        return True

    def enumerate(self, obj):
        keys = {}
        seen = set()
        while isinstance(obj, Object):
            if obj.kind == "array":
                for index, item in enumerate(obj.items):
                    if item is not UNDEFINED:
                        keys.setdefault(str(index), None)
            for name in obj.props:
                if name not in seen and not obj.flags.get(name, 0) & 1:
                    if not isinstance(obj, Clip) or name not in CLIP_DEFAULTS:
                        keys.setdefault(name, None)
                seen.add(name)
            obj = obj.prototype
        return keys
