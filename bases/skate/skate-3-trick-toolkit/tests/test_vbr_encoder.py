"""Regression tests for the native VBR coefficient bitstream writer."""

from __future__ import annotations

from pathlib import Path
import random
import sys
import unittest

SCRIPTS = Path(__file__).resolve().parents[1] / "skate3_anim" / "scripts"
sys.path.insert(0, str(SCRIPTS))

from abin_importer import _vbr_decode_block
from vbr_encoder import (
    VBRBlockEncodeError,
    pack_coefficient_block,
    quantize_scalar_block,
)


def _decode(packed):
    data = packed.compressed + packed.controls
    return _vbr_decode_block(
        data,
        p_comp=0,
        ctrl_off=len(packed.compressed),
        bone_count=len(packed.bit_widths),
    )


class VBRBlockEncoderTests(unittest.TestCase):
    def test_fixed_signed_coefficients_round_trip_exactly(self):
        source = [
            (0, 1, -1, 2, -3, 7, -8, 15),
            (-16, 31, 0, 63, -64, 127, -128, 255),
        ]
        packed = pack_coefficient_block(source)
        self.assertEqual(
            _decode(packed),
            [float(value) for row in source for value in row],
        )

    def test_selector_refills_cross_boundaries(self):
        source = []
        widths = []
        for entry in range(10):
            source.append(
                tuple(
                    0
                    if (entry + coefficient) % 3 == 0
                    else (-1 if (entry + coefficient) & 1 else 1)
                    for coefficient in range(8)
                )
            )
            widths.append((1,) * 8)
        packed = pack_coefficient_block(source, bit_widths=widths)
        self.assertEqual(packed.selector_bit_count, 80)
        self.assertEqual(
            _decode(packed),
            [float(value) for row in source for value in row],
        )

    def test_seeded_property_round_trip(self):
        rng = random.Random(0x82E88FA8)
        for entry_count in (1, 4, 12, 24):
            for _ in range(20):
                source = [
                    tuple(
                        0 if rng.random() < 0.35 else rng.randint(-16383, 16383)
                        for _ in range(8)
                    )
                    for _ in range(entry_count)
                ]
                self.assertEqual(
                    _decode(pack_coefficient_block(source)),
                    [float(value) for row in source for value in row],
                )

    def test_rejects_unrepresentable_values(self):
        with self.assertRaises(VBRBlockEncodeError):
            pack_coefficient_block([(32768,) + (0,) * 7])

    def test_scalar_quantization_reconstructs_samples(self):
        source = (-0.30, -0.18, 0.02, 0.28, 0.46, 0.35, 0.09, -0.12)
        quantized = quantize_scalar_block(
            source,
            channel_min=-1.0,
            channel_max=1.0,
            dct_min=-1.0,
            dct_max=1.0,
            quant_table_index=64,
        )
        self.assertLess(quantized.max_abs_error, 0.001)
        self.assertEqual(
            _decode(pack_coefficient_block([quantized.coefficients])),
            [float(value) for value in quantized.coefficients],
        )


if __name__ == "__main__":
    unittest.main()
