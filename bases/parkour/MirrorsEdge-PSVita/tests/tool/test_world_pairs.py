#!/usr/bin/env python3
"""tools/world_pairs.py on small worlds: objects pair by who refers to them, not by name or address."""
import contextlib
import importlib.util
import io
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("world_pairs", ROOT / "tools/world_pairs.py")
world_pairs = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(world_pairs)


def world(guards, order=None, turn=0):
    """A manager that was loaded and its guards: (address, name, timer, birth), each with a weapon of his own."""
    text = "ACTORS #1 " + " ".join(f"#{a}" for a in (order or [g[0] for g in guards])) + "\n"
    text += f"O #1 loaded Manager Map.Manager\nTurn {turn} \nGuards [{len(guards)} " + " ".join(f"#{g[0]}" for g in guards) + " ] \n"
    for address, name, timer, birth in guards:
        text += f"O #{address} made Guard Map.{name}\nTimer {timer} \nCreationTime {birth} \nWeapon #{address}9 \n"
        text += f"O #{address}9 made Weapon Map.{name}.Gun\nOwner #{address} \nLabel \"a gun\" \n"
    return text


class WorldPairs(unittest.TestCase):
    def compare(self, a, b, *options):
        with tempfile.TemporaryDirectory() as folder:
            paths = []
            for name, text in (("a", a), ("b", b)):
                paths.append(str(pathlib.Path(folder) / name))
                pathlib.Path(paths[-1]).write_text(text, encoding="utf-8")
            out, before = io.StringIO(), sys.argv
            sys.argv = ["world_pairs.py", *paths, *options]
            try:
                with contextlib.redirect_stdout(out):
                    code = world_pairs.main()
            finally:
                sys.argv = before
        return code, out.getvalue()

    def test_other_names_and_addresses_are_the_same_world(self):
        code, text = self.compare(world([(2, "Guard_7", 0.5, 1), (3, "Guard_9", 0.25, 1)]),
                                  world([(30, "Guard_12", 0.5, 1), (20, "Guard_8", 0.25, 1)]))
        self.assertEqual(code, 0, text)
        self.assertIn("paired 5", text)

    def test_a_timer_of_a_guard_made_in_the_game_is_seen(self):
        code, text = self.compare(world([(2, "Guard_7", 0.5, 1)]), world([(3, "Guard_8", 0.466, 1)]))
        self.assertEqual(code, 1)
        self.assertIn("Guard.Timer: 1, Guard_7: 0.5 | 0.466", text)

    def test_two_guards_in_another_order_are_a_difference(self):
        code, text = self.compare(world([(2, "A", 0.5, 1), (3, "B", 0.5, 1)]), world([(2, "A", 0.5, 1), (3, "B", 0.5, 1)], order=[3, 2]))
        self.assertEqual(code, 1, text)
        self.assertIn("out of order: 1", text)

    def test_one_wrong_reference_does_not_pair_strangers(self):
        guards = [(2, "A", 0.5, 1), (3, "B", 0.25, 1)]
        a = world(guards) + "O #7 loaded Node Map.Node\nAnchoredPawn #2 \n"
        b = world(guards) + "O #7 loaded Node Map.Node\nAnchoredPawn #3 \n"
        for x, y in ((a, b), (b, a)):
            code, text = self.compare(x, y)
            self.assertEqual(code, 1)
            self.assertIn("properties that differ: 1,", text)
            self.assertIn("Node.AnchoredPawn: 1", text)

    def test_the_time_of_birth_is_counted_apart(self):
        a, b = world([(2, "A", 0.5, 1)]), world([(2, "A", 0.5, 2)])
        code, text = self.compare(a, b)
        self.assertEqual(code, 0, text)
        self.assertIn("and 1 times of creation", text)
        self.assertEqual(self.compare(a, b, "--births")[0], 1)

    def test_one_guard_more_is_a_difference(self):
        code, text = self.compare(world([(2, "A", 0.5, 1)]), world([(2, "A", 0.5, 1), (3, "B", 0.5, 1)]))
        self.assertEqual(code, 1)
        self.assertIn("Manager.Guards", text)
        self.assertIn("Guard: 1 and 2", text)  # lists of another length pair nobody


if __name__ == "__main__":
    unittest.main()
