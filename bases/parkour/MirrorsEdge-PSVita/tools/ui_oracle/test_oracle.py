"""Asset-independent regression tests for the oracle runtime."""

import math
from pathlib import Path
import struct
import tempfile
import unittest

import detmath
from avm import OPCODES, Object, UNDEFINED
from movie import Movie, decode
from oracle import Session
from player import Player, json_equal


def push(*items):
    body = b"".join(b"\x00" + value.encode() + b"\x00" if isinstance(value, str)
                    else b"\x07" + struct.pack("<i", value) for value in items)
    return b"\x96" + struct.pack("<H", len(body)) + body


class OracleTests(unittest.TestCase):
    def setUp(self):
        owner = tempfile.TemporaryDirectory()
        self.addCleanup(owner.cleanup)
        path = Path(owner.name) / "fixture.gfx"
        data = bytes.fromhex("00001e010040000000")  # Empty bounds, 30 fps, one frame.
        path.write_bytes(b"GFX\x08" + struct.pack("<I", len(data) + 8) + data)
        self.movie = Movie(path)

    def test_action_branch_and_fixed_clock(self):
        player = Player(self.movie)
        script = decode(bytes.fromhex("99020001000734") + push(1) + b"\x0b\x3e", "branch")
        self.assertEqual(player.script(script, player.root), -1)
        self.assertTrue(player.root.playing)
        self.assertEqual(len(OPCODES), 52)
        for _ in range(14):
            player.advance()
        self.assertEqual(player.ms, 466)
        player.advance()
        self.assertEqual(player.ms, 500)
        script = decode(b"\x34\x3e", "time")
        self.assertEqual(player.script(script, player.root), 500)

    def test_property_insertion_and_flags(self):
        player = Player(self.movie)
        proto = Object()
        obj = Object(proto)
        proto.props.update(inherited=3, shadowed=2)
        obj.props.update(first=1, hidden=0, shadowed=UNDEFINED, last=2)
        player.set_flags([obj, "hidden,shadowed", 1.0, 0.0])
        self.assertEqual(list(reversed(list(player.enumerate(obj)))), ["inherited", "last", "first"])

    def test_timers_fire_in_creation_order_and_timeout_fires_once(self):
        player = Player(self.movie)
        first = player.native({}, "first", lambda *_: player.emit("ExternalInterface", "first", []))
        repeat = player.native({}, "repeat", lambda *_: player.emit("ExternalInterface", "repeat", []))
        player.register_timer([first, 30], False)
        token = player.register_timer([repeat, 30], True)
        player.advance()
        player.advance()
        player.clear_timer(None, [token])
        player.advance()
        self.assertEqual([(e["tick"], e["name"]) for e in player.events],
                         [(1, "first"), (1, "repeat"), (2, "repeat")])

    def test_typed_scenario_responses_and_movie_identity(self):
        session = Session({"asset": self.movie}, {}, {
            "query": {"$cases": [{"args": [0, 2], "return": 100}], "$default": False},
        })
        session.act({"tick": 8, "op": "open", "movie": "first", "asset": "asset"})
        session.act({"tick": 9, "op": "open", "movie": "second", "asset": "asset"})
        session.advance_to(12)
        for key in ("first", "second"):
            player = session.players[key]
            self.assertEqual(player.external(["query", 0.0, 2.0]), 100)
            self.assertIs(player.external(["query", 1.0, 2.0]), False)
            self.assertIs(player.external(["query", False, 2.0]), False)
            session.collect(key)
        self.assertEqual([(e["tick"], e["movie"]) for e in session.trace],
                         [(12, "first")] * 3 + [(12, "second")] * 3)

    def test_trace_compare_preserves_callback_and_argument_types(self):
        self.assertTrue(json_equal({"tick": 1, "args": [0.0]}, {"args": [0], "tick": 1}))
        self.assertFalse(json_equal([False], [0]))
        self.assertFalse(json_equal([{"$avm1": "undefined"}], [None]))
        self.assertFalse(json_equal(["first", "second"], ["second", "first"]))

    def test_detmath(self):
        for fn in (detmath.sin, detmath.cos, detmath.tan, detmath.asin):
            for value in (-1.0, -0.5, 0.0, 0.25, 1.0):
                self.assertAlmostEqual(fn(value), getattr(math, fn.__name__)(value), places=14)
        self.assertEqual(detmath.pow(2.0, 10.0), 1024.0)
        self.assertEqual(detmath.pow(-2.0, 3.0), -8.0)
        self.assertTrue(math.isnan(detmath.pow(-2.0, 0.5)))


if __name__ == "__main__":
    unittest.main()
