from __future__ import annotations

import math
from pathlib import Path
import sys
import unittest

import numpy as np

SCRIPTS = Path(__file__).resolve().parents[1] / "skate3_anim" / "scripts"
sys.path.insert(0, str(SCRIPTS))

from onboard_target_compensation import preserve_child_world_delta


def row_rotation(axis: int, angle: float) -> np.ndarray:
    column = np.identity(4, dtype=np.float64)
    c, s = math.cos(angle), math.sin(angle)
    first, second = (axis + 1) % 3, (axis + 2) % 3
    column[first, first] = c
    column[first, second] = -s
    column[second, first] = s
    column[second, second] = c
    return column.T


def translated(x: float, y: float, z: float) -> np.ndarray:
    result = np.identity(4, dtype=np.float64)
    result[3, :3] = (x, y, z)
    return result


class OnboardTargetCompensationTests(unittest.TestCase):
    def setUp(self):
        self.child_delta = row_rotation(2, 0.37) @ translated(0.2, -0.3, 0.4)
        self.child_reference = (
            row_rotation(1, -math.pi / 2)
            @ translated(-0.1128, -0.0583, 0.1091)
        )
        self.parent_clean = (
            row_rotation(0, -0.41) @ translated(0.0, 0.089, 0.0)
        )

    def assert_world_preserved(self, parent_edited):
        child_edited = preserve_child_world_delta(
            self.child_delta,
            self.child_reference,
            self.parent_clean,
            parent_edited,
        )
        clean_world = self.child_delta @ self.child_reference @ self.parent_clean
        edited_world = child_edited @ self.child_reference @ parent_edited
        np.testing.assert_allclose(edited_world, clean_world, atol=1e-12)

    def test_identity_parent_edit_preserves_child_delta(self):
        actual = preserve_child_world_delta(
            self.child_delta,
            self.child_reference,
            self.parent_clean,
            self.parent_clean,
        )
        np.testing.assert_allclose(actual, self.child_delta, atol=1e-12)

    def test_axis_rotations_preserve_world(self):
        for axis in range(3):
            for angle in (-1.1, -0.2, 0.25, 1.3):
                with self.subTest(axis=axis, angle=angle):
                    self.assert_world_preserved(
                        self.parent_clean @ row_rotation(axis, angle)
                    )

    def test_parent_translation_preserves_world(self):
        self.assert_world_preserved(
            self.parent_clean @ translated(0.3, -0.5, 0.7)
        )

    def test_reference_translation_is_required(self):
        parent_edited = self.parent_clean @ row_rotation(0, 1.2)
        complete = preserve_child_world_delta(
            self.child_delta,
            self.child_reference,
            self.parent_clean,
            parent_edited,
        )
        rotation_only = self.child_reference.copy()
        rotation_only[3, :3] = 0.0
        incomplete = preserve_child_world_delta(
            self.child_delta,
            rotation_only,
            self.parent_clean,
            parent_edited,
        )
        self.assertGreater(
            np.linalg.norm(complete[3, :3] - incomplete[3, :3]),
            0.05,
        )


if __name__ == "__main__":
    unittest.main()
