"""python tests/test_presence_check.py"""
import importlib.util
import unittest
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1] / "tools/presence_check/presence_check.py"
spec = importlib.util.spec_from_file_location("presence_check", SOURCE)
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)


def drawn(actor, cls, mesh, component="SkeletalMeshComponent", **more):
    return dict({"actor_class": cls, "actor": actor, "component_class": component, "mesh": mesh, "overrides": "",
                 "mesh_materials": "", "owner_no_see": "0"}, **more)


ASSETS = [{"kind": "mesh", "path": "P.S_Desk"}]
MOVERS = [{"actor": "L.W.InterpActor_1"}]


def run(rows, cast=(), reports=()):
    return [f[:3] for f in check.compare(rows, ASSETS, MOVERS, cast, reports)]


class PresenceCheck(unittest.TestCase):
    def test_missing_prop_is_named(self):
        paper = [drawn("L.W.SkeletalMeshActor_2", "SkeletalMeshActor", "Paper.SK_Paper")]
        self.assertEqual(run(paper), [("missing", "L", "Paper.SK_Paper")])
        self.assertEqual(run(paper, [("L", "Paper.SK_Paper")]), [])
        self.assertEqual(run(paper, [("Other", "Paper.SK_Paper")]), [("missing", "L", "Paper.SK_Paper")])

    def test_every_copy_counts(self):
        flags = [drawn(f"L.W.SkeletalMeshActor_{i}", "SkeletalMeshActor", "F.Flag") for i in range(2)]
        self.assertEqual(run(flags, [("L", "F.Flag")]), [("missing", "L", "F.Flag")])
        self.assertEqual(run(flags, [("L", "F.Flag")] * 2), [])

    def test_untextured_material(self):
        row = [drawn("L.W.SkeletalMeshActor_2", "SkeletalMeshActor", "P.K", mesh_materials="P.M_A,P.M_B")]
        self.assertEqual(run(row, [("L", "P.K")], ["  P.M_B -> untextured (no sample)\n"]), [("untextured", "L", "P.K")])

    def test_scenery_and_movers(self):
        fixed = "StaticMeshComponent"
        self.assertEqual(run([drawn("L.W.StaticMeshActor_1", "StaticMeshActor", "P.S_Desk", fixed),
                              drawn("L.W.InterpActor_1", "InterpActor", "P.S_Desk", fixed)]), [])
        self.assertEqual(run([drawn("L.W.InterpActor_9", "InterpActor", "P.S_Desk", fixed)]), [("missing", "L", "P.S_Desk")])
        self.assertEqual(run([drawn("L.W.StaticMeshActor_1", "StaticMeshActor", "P.S_Lamp", fixed)]), [("missing", "L", "P.S_Lamp")])

    def test_invisible_helpers_are_ignored(self):
        self.assertEqual(run([drawn("L.W.SkeletalMeshActor_1", "SkeletalMeshActor", "C.K", overrides="C.M_Transparent,C.M_Transparent"),
                              drawn("L.W.TdPlayerPawn_0", "TdPlayerPawn", "C.Body", owner_no_see="1")]), [])


if __name__ == "__main__":
    unittest.main()
