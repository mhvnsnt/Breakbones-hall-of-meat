from __future__ import annotations

import argparse
from pathlib import Path
import unittest

from skate3_anim.cli import (
    _blender_command,
    _parse_mapping,
    _parse_replacement,
    render_fixture,
)


class CliTests(unittest.TestCase):
    def test_mapping_defaults_output_name_to_action(self):
        self.assertEqual(
            _parse_mapping("CUSTOM,RETAIL"),
            ("CUSTOM", "RETAIL", "CUSTOM"),
        )

    def test_mapping_accepts_explicit_output(self):
        self.assertEqual(
            _parse_mapping("EDITED,RETAIL,CUSTOM"),
            ("EDITED", "RETAIL", "CUSTOM"),
        )

    def test_mapping_rejects_malformed_value(self):
        with self.assertRaises(argparse.ArgumentTypeError):
            _parse_mapping("only-one-field")

    def test_replacement_parser(self):
        self.assertEqual(
            _parse_replacement("RETAIL=CUSTOM"),
            ("RETAIL", "CUSTOM"),
        )

    def test_fixture_is_relative_and_complete(self):
        text = render_fixture(
            asset_name="custom",
            database_name="CUSTOM_DB",
            animation="CUSTOM_LOW_G",
            relative_bank_path="data/anim/Custom.abin",
            replacements=[
                ("RETAIL_LOW_G", "CUSTOM_LOW_G"),
                ("RETAIL_LOW_A", "CUSTOM_LOW_A"),
            ],
        )
        self.assertIn('path = "data/anim/Custom.abin"', text)
        self.assertIn('database_name = "CUSTOM_DB"', text)
        self.assertEqual(text.count("[[animation_leaf_replacements]]"), 2)

    def test_blender_command_opens_blend_before_script(self):
        command = _blender_command(
            Path("blender"),
            "export.py",
            ["--output", "frames.json"],
            blend=Path("input.blend"),
        )
        self.assertEqual(command[1:3], ["--background", "input.blend"])
        self.assertIn("--python", command)
        self.assertEqual(command[-3:], ["--", "--output", "frames.json"])


if __name__ == "__main__":
    unittest.main()
