import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "presence_check"))
import loose_meshes  # noqa: E402
from me_audit import Export, Package  # noqa: E402

NAMES = ["None", "SkeletalMesh", "StaticMesh", "SkeletalMeshComponent", "ObjectProperty", "ComponentProperty", "bHidden", "BoolProperty"]


def tag(name, value, kind="ObjectProperty"):
    return struct.pack("<6Ii", NAMES.index(name), 0, NAMES.index(kind), 0, 4, 0, value)


def package(*rows):
    """Exports of (class, name, flags, bytes before the tags, tags)."""
    data, exports, kinds = bytearray(), [], []
    for kind, name, flags, head, tags in rows:
        if kind not in kinds:
            kinds.append(kind)
        body = bytes(head) + tags + struct.pack("<2I", 0, 0)
        exports.append(Export(-kinds.index(kind) - 1, name, len(data), len(body), 0, 0, flags))
        data += body
    return Package(memoryview(bytes(data)), NAMES, kinds, [], exports)


FACTORY = package(("SkeletalMesh", "SK_Rat", 0, 4, b""), ("ActorFactoryPhysicsAsset", "Factory", 0, 4, tag("SkeletalMesh", 1)),
                  ("ActorFactoryPhysicsAsset", "Default__Factory", 0x200, 4, tag("SkeletalMesh", 1)),
                  ("ActorFactoryRigidBody", "Vent", 0, 4, tag("StaticMesh", 1)), ("ActorFactoryEmitter", "Smoke", 0, 4, b""),
                  ("ActorFactoryStaticMesh", "Still", 0, 4, tag("StaticMesh", 1)))


class LooseMeshes(unittest.TestCase):
    def red(self, cast, files=("rat.vsk",), static=("sk_rat",)):
        return list(loose_meshes.missing("Std", loose_meshes.wanted(FACTORY), cast, set(files), set(static)))

    def test_a_factory_needs_its_mesh_and_a_template_or_a_still_one_none(self):
        self.assertEqual(list(loose_meshes.wanted(FACTORY)), [("factory", 2, "SK_Rat", False), ("factory", 4, "SK_Rat", True)])
        good = {("std", 2): ("rat.vsk", "CH_Rat.SK_Rat", "factory")}
        self.assertEqual(self.red(good), [])
        self.assertRegex(self.red({})[0], "#2 factory SK_Rat: not in cast.list")
        self.assertRegex(self.red(good, files=())[0], "no file rat.vsk")
        self.assertRegex(self.red(good, static=())[0], "#4 .*no static mesh")
        self.assertRegex(self.red({("std", 2): ("rat.vsk", "CH_Dog.SK_Dog", "factory")})[0], "cast.list has factory CH_Dog")
        self.assertRegex(self.red({("std", 2): ("rat.vsk", "CH_Rat.SK_Rat", "matinee")})[0], "cast.list has matinee")

    def test_a_placed_one_is_read_through_its_state_and_its_component(self):
        state = struct.pack("<iiQII", -46, -46, 2**64 - 1, 0, 0) + struct.pack("<i", -1) + bytes(4)
        for head in (8, 16):  # a component with and without the name of its template
            one = package(("SkeletalMesh", "SK_Rat", 0, 4, b""), ("SkeletalMeshComponent", "Part", 0, head, tag("SkeletalMesh", 1)),
                          ("KAsset", "KAsset", 0x0200000000000000, state, tag("SkeletalMeshComponent", 2, "ComponentProperty")))
            self.assertEqual(list(loose_meshes.wanted(one)), [("placed", 3, "SK_Rat", False)])
        empty = package(("KAsset", "KAsset", 0, 4, b""))
        with self.assertRaises(ValueError):
            list(loose_meshes.wanted(empty))

    def test_an_actor_with_a_skeleton_needs_a_row_of_the_cook(self):
        level = package(("SkeletalMeshActor", "Man", 0, 4, b""), ("SkeletalMeshActorMAT", "Faith", 0, 4, b""), ("TdValveSkeletalMeshActor", "Valve", 0, 4, b""),
                        ("SkeletalMeshActor", "Default__Man", 0x200, 4, b""), ("ActorFactorySkeletalMeshActor", "Maker", 0, 4, b""), ("SkeletalMeshSocket", "Hand", 0, 4, b""))
        rows = {("std_cs", 1), ("std_cs", 2), ("std_cs", 3)}
        self.assertEqual(list(loose_meshes.not_cooked("Std_CS", level, rows)), [])
        self.assertEqual(list(loose_meshes.not_cooked("Std_CS", level, rows - {("std_cs", 2)})), ["Std_CS #2 SkeletalMeshActorMAT Faith: in no cast-*.tsv"])
        self.assertEqual(len(list(loose_meshes.not_cooked("Other", level, rows))), 3)


if __name__ == "__main__":
    unittest.main()
