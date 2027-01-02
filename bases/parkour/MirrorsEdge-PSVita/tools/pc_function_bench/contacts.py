"""The step back of a mesh, for the worlds that the cases make up.

The LineCheck of a static mesh does not report the contact. It steps back along the way (0x00DBB52B, the case mesh_contact of
cases_contact.py): by a tenth of the way, at most four units before a triangle and at most one before a simple shape. The flags
of the question choose the shape. Every line and every box of the engine gets it, whoever asks.

A made-up contact is one of a mesh when the lowest bit of its time is set. The same rule is in contacts.h: there our side gets
the bare contact and must do the rest itself.
"""
import math
import struct

COMPLEX = 0x20100  # the triangles are asked for


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def real(b):
    return struct.unpack('<f', struct.pack('<I', b & 0xFFFFFFFF))[0]


def bits(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]


def reported(time, start, end, flags):
    """`time` and the places are bits. Gives the time and the place that the PC reports, or None for a contact with no mesh."""
    if not time & 1:
        return None
    a = [real(v) for v in start]
    d = [f32(real(y) - x) for x, y in zip(a, end)]
    if flags & COMPLEX:
        way = math.sqrt((d[2] * d[2] + d[1] * d[1]) + d[0] * d[0])
        if not way:
            return None
        low, most = f32(.1) / way, f32(4. / way)
        part = f32(.1) if f32(.1) >= low else f32(low)
    else:
        way = f32(math.sqrt((d[0] * d[0] + d[2] * d[2]) + d[1] * d[1]))
        if not way:
            return None
        most = f32(1. / way)
        low = f32(most * f32(.1))
        part = f32(.1) if f32(.1) >= low else low
    t = min(max(f32(real(time) - min(most, part)), 0.), 1.)
    return bits(t), [bits(f32(x + f32(y * t))) for x, y in zip(a, d)]
