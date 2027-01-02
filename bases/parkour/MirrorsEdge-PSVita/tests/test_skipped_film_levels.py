import sys
from collections import defaultdict
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import skipped_film_levels as films


class FakeMap:
    """Nodes: {number: (kind, event or level)}; wires: (from, output, to, input, delay)."""
    def __init__(self, nodes, wires):
        self.kind = {i: k for i, (k, _) in nodes.items()}
        self.nodes = {i: {"bIsSkippable": (1).to_bytes(4, "little")} if k == "SeqAct_Interp" else {} for i, k in self.kind.items()}
        self.event = {i: v for i, (k, v) in nodes.items() if "RemoteEvent" in k}
        self.levels, self.wires = {i: [v] for i, (_, v) in nodes.items()}, wires
        self.incoming = defaultdict(list)
        for source, out, to, pin, _ in wires:
            self.incoming[to].append((source, out, pin))

    def links(self, i):
        return [(out, to, pin, wait) for source, out, to, pin, wait in self.wires if source == i]

    def input(self, i, number):
        return {"SeqAct_MultiLevelStreaming": ["Load", "Unload"], "SeqAct_Interp": ["Play"]}.get(self.kind[i], ["In"])[number]

    def level_names(self, i):
        return self.levels[i]

    def describe(self, i):
        return f"#{i}"


def chapter(**maps):
    c = films.Chapter.__new__(films.Chapter)
    c.maps, c.sizes, c.unread = maps, {}, []
    c.heard, c.said = defaultdict(list), defaultdict(list)
    for name, graph in maps.items():
        for i, event in graph.event.items():
            (c.heard if graph.kind[i] == "SeqEvent_RemoteEvent" else c.said)[event.casefold()].append((name, i))
    return c


LOAD, SAY, HEAR = "SeqAct_MultiLevelStreaming", "SeqAct_ActivateRemoteEvent", "SeqEvent_RemoteEvent"


class SkippedFilmLevels(unittest.TestCase):
    def test_follows_the_end_of_a_film_into_another_map(self):
        a = FakeMap({1: ("SeqAct_Interp", 0), 2: (SAY, "Go")}, [(1, "Completed", 2, 0, 0.5)])
        b = FakeMap({1: (HEAR, "go"), 2: ("SeqAct_Delay", 0), 3: (LOAD, "Next"), 4: (LOAD, "Old")},
                    [(1, "Out", 2, 0, 0), (2, "Finished", 3, 0, 0), (1, "Out", 4, 1, 0)])
        rows = list(chapter(A=a, B=b).rows())
        self.assertEqual([(r["how"], r["delay"], r["level"]) for r in rows], [("end", "1.5", "Next")])

    def test_a_load_after_an_unload_has_no_known_delay(self):
        a = FakeMap({1: ("SeqAct_Interp", 0), 2: (LOAD, "Old"), 3: (LOAD, "Next")},
                    [(1, "Completed", 2, 1, 0), (2, "Finished", 3, 0, 0)])
        self.assertEqual([r["delay"] for r in chapter(A=a).rows()], ["0.0+"])

    def test_tells_apart_what_the_film_and_its_start_ask_for(self):
        a = FakeMap({1: ("SeqEvent_Touch", 0), 2: ("SeqAct_Interp", 0), 3: (LOAD, "WithStart"), 4: (LOAD, "Inside")},
                    [(1, "Touched", 2, 0, 0), (1, "Touched", 3, 0, 0), (2, "Shot2", 4, 0, 0)])
        self.assertEqual({(r["how"], r["level"]) for r in chapter(A=a).rows()}, {("start", "WithStart"), ("event", "Inside")})

    def test_an_aborted_film_does_not_count(self):
        a = FakeMap({1: ("SeqAct_Interp", 0), 2: (LOAD, "Next")}, [(1, "Aborted", 2, 0, 0)])
        self.assertEqual(list(chapter(A=a).rows()), [])


if __name__ == "__main__":
    unittest.main()
