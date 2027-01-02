"""Small, testable pieces of Skate 3's native VBR encoder.

This module deliberately starts below the DCT/quantization layer.  It packs
the integer coefficient matrix consumed by `_vbr_decode_block` into the two
LSB-first streams used by the game:

* one selector bit for every coefficient whose control nibble is non-zero;
* sign + magnitude bits for every selected, non-zero coefficient.

Keeping this layer independent lets us verify the bitstream exactly before
introducing lossy coefficient selection or ABIN container rewriting.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Iterable, List, Optional, Sequence

try:
    from .abin_importer import _IDCT_COEF_TABLE, _INITIAL_QUANT_TABLES
except ImportError:
    from abin_importer import _IDCT_COEF_TABLE, _INITIAL_QUANT_TABLES


COEFFICIENTS_PER_ENTRY = 8
MAX_MAGNITUDE_BITS = 15
MAX_SELECTOR_BITS = 255


class VBRBlockEncodeError(ValueError):
    """Raised when a coefficient block cannot be represented by VBR."""


@dataclass(frozen=True)
class PackedVBRBlock:
    """A packed coefficient block and its separate per-entry control table."""

    compressed: bytes
    controls: bytes
    selector_bit_count: int
    magnitude_bit_count: int
    bit_widths: tuple[tuple[int, ...], ...]


@dataclass(frozen=True)
class QuantizedScalarBlock:
    """Integer coefficients and the samples they reconstruct in the decoder."""

    coefficients: tuple[int, ...]
    reconstructed: tuple[float, ...]
    max_abs_error: float
    quant_steps: tuple[float, ...]


class _LSBBitWriter:
    def __init__(self) -> None:
        self._bytes = bytearray()
        self._value = 0
        self._count = 0
        self.bit_count = 0

    def write(self, value: int, count: int) -> None:
        if count < 0:
            raise ValueError("bit count must be non-negative")
        if count == 0:
            return
        if value < 0 or value >= (1 << count):
            raise ValueError(f"value {value} does not fit in {count} bits")
        self._value |= value << self._count
        self._count += count
        self.bit_count += count
        while self._count >= 8:
            self._bytes.append(self._value & 0xFF)
            self._value >>= 8
            self._count -= 8

    def finish(self) -> bytes:
        result = bytearray(self._bytes)
        if self._count:
            result.append(self._value & 0xFF)
        return bytes(result)


def _normalize_coefficients(
    coefficients: Iterable[Sequence[int]],
) -> List[tuple[int, ...]]:
    rows: List[tuple[int, ...]] = []
    for entry_index, source_row in enumerate(coefficients):
        row = tuple(int(value) for value in source_row)
        if len(row) != COEFFICIENTS_PER_ENTRY:
            raise VBRBlockEncodeError(
                f"entry {entry_index} has {len(row)} coefficients; expected 8"
            )
        rows.append(row)
    return rows


def _derive_bit_widths(
    rows: Sequence[Sequence[int]],
) -> List[tuple[int, ...]]:
    return [
        tuple(abs(value).bit_length() if value else 0 for value in row)
        for row in rows
    ]


def _normalize_bit_widths(
    rows: Sequence[Sequence[int]],
    bit_widths: Optional[Iterable[Sequence[int]]],
) -> List[tuple[int, ...]]:
    widths = (
        _derive_bit_widths(rows)
        if bit_widths is None
        else [tuple(int(width) for width in row) for row in bit_widths]
    )
    if len(widths) != len(rows):
        raise VBRBlockEncodeError(
            f"received {len(widths)} control rows for {len(rows)} entries"
        )
    for entry_index, (row, width_row) in enumerate(zip(rows, widths)):
        if len(width_row) != COEFFICIENTS_PER_ENTRY:
            raise VBRBlockEncodeError(
                f"control row {entry_index} has {len(width_row)} nibbles; "
                "expected 8"
            )
        for coefficient_index, (value, width) in enumerate(zip(row, width_row)):
            if width < 0 or width > MAX_MAGNITUDE_BITS:
                raise VBRBlockEncodeError(
                    f"entry {entry_index} coefficient {coefficient_index} has "
                    f"invalid {width}-bit width"
                )
            required = abs(value).bit_length()
            if required > width:
                raise VBRBlockEncodeError(
                    f"entry {entry_index} coefficient {coefficient_index} "
                    f"needs {required} bits but its control nibble allows {width}"
                )
    return widths


def pack_coefficient_block(
    coefficients: Iterable[Sequence[int]],
    *,
    bit_widths: Optional[Iterable[Sequence[int]]] = None,
    decoder_guard_bytes: int = 8,
) -> PackedVBRBlock:
    """Pack one block of integer DCT coefficients.

    `coefficients` contains one eight-value row per animated scalar entry.
    Optional `bit_widths` supplies the persistent control nibbles used across
    blocks.  When omitted, the narrowest exact width is chosen for this block.

    The game decoder performs wide speculative reads, so standalone blocks
    include zero guard bytes by default.  A future ABIN writer may replace
    those with container-level alignment/padding.
    """

    rows = _normalize_coefficients(coefficients)
    widths = _normalize_bit_widths(rows, bit_widths)
    if decoder_guard_bytes < 8:
        raise VBRBlockEncodeError("at least 8 decoder guard bytes are required")

    selector = _LSBBitWriter()
    magnitude = _LSBBitWriter()
    control_bytes = bytearray()

    for row, width_row in zip(rows, widths):
        control_word = 0
        for coefficient_index, (value, width) in enumerate(zip(row, width_row)):
            control_word |= width << (coefficient_index * 4)
            if width == 0:
                continue

            selected = value != 0
            selector.write(1 if selected else 0, 1)
            if selected:
                magnitude.write(1 if value > 0 else 0, 1)
                magnitude.write(abs(value), width)

        control_bytes.extend(control_word.to_bytes(4, "big"))

    selector_bytes = selector.finish()
    if selector.bit_count > MAX_SELECTOR_BITS:
        raise VBRBlockEncodeError(
            f"{selector.bit_count} selector bits exceed the one-byte VBR header"
        )

    compressed = bytearray([selector.bit_count])
    compressed.extend(selector_bytes)
    compressed.extend(magnitude.finish())
    compressed.extend(b"\x00" * decoder_guard_bytes)

    return PackedVBRBlock(
        compressed=bytes(compressed),
        controls=bytes(control_bytes),
        selector_bit_count=selector.bit_count,
        magnitude_bit_count=magnitude.bit_count,
        bit_widths=tuple(widths),
    )


def _solve_linear_system(
    matrix: Sequence[Sequence[float]],
    values: Sequence[float],
) -> List[float]:
    """Solve a small dense system with partial-pivot Gaussian elimination."""

    size = len(values)
    work = [list(matrix[row]) + [float(values[row])] for row in range(size)]
    for column in range(size):
        pivot = max(range(column, size), key=lambda row: abs(work[row][column]))
        if abs(work[pivot][column]) < 1.0e-20:
            raise VBRBlockEncodeError("VBR transform matrix is singular")
        work[column], work[pivot] = work[pivot], work[column]
        divisor = work[column][column]
        for item in range(column, size + 1):
            work[column][item] /= divisor
        for row in range(size):
            if row == column:
                continue
            factor = work[row][column]
            if factor == 0.0:
                continue
            for item in range(column, size + 1):
                work[row][item] -= factor * work[column][item]
    return [work[row][size] for row in range(size)]


def _decoder_quant_steps(
    dct_min: float,
    dct_max: float,
    quant_table_index: int,
) -> tuple[float, ...]:
    if quant_table_index < 0 or quant_table_index > 255:
        raise VBRBlockEncodeError("quant table index must be in [0, 255]")
    scale = max(abs(float(dct_min)), abs(float(dct_max)))
    if scale == 0.0:
        raise VBRBlockEncodeError("DCT range cannot be zero")
    scale_sq = scale * scale
    bias = scale * (1.0 / 32768.0)
    initial = _INITIAL_QUANT_TABLES[quant_table_index]
    return tuple(initial[index] * scale_sq + bias for index in range(8))


def quantize_scalar_block(
    samples: Sequence[float],
    *,
    channel_min: float,
    channel_max: float,
    dct_min: float,
    dct_max: float,
    quant_table_index: int,
) -> QuantizedScalarBlock:
    """Convert up to eight decoded channel samples to integer VBR coefficients.

    Short final blocks are padded by repeating their last sample.  This is the
    inverse of the currently verified TU3 decoder equation:

      sample = (dot(integer_coefficients, quant * idct_row) + 0.5)
               * (channel_max - channel_min) + channel_min

    Integer rounding makes this stage intentionally lossy; callers receive the
    exact decoder reconstruction and error so they can choose a different
    quantization table when necessary.
    """

    if not samples or len(samples) > 8:
        raise VBRBlockEncodeError("a scalar VBR block requires 1 to 8 samples")
    channel_range = float(channel_max) - float(channel_min)
    if channel_range == 0.0:
        raise VBRBlockEncodeError("constant channels must use the VBR palette")

    padded = [float(value) for value in samples]
    padded.extend([padded[-1]] * (8 - len(padded)))
    targets = [
        (value - float(channel_min)) / channel_range - 0.5
        for value in padded
    ]
    quant_steps = _decoder_quant_steps(
        dct_min,
        dct_max,
        quant_table_index,
    )
    transform = [
        [
            _IDCT_COEF_TABLE[frame][coefficient] * quant_steps[coefficient]
            for coefficient in range(8)
        ]
        for frame in range(8)
    ]
    continuous = _solve_linear_system(transform, targets)
    coefficients = tuple(int(round(value)) for value in continuous)
    for index, coefficient in enumerate(coefficients):
        if abs(coefficient).bit_length() > MAX_MAGNITUDE_BITS:
            raise VBRBlockEncodeError(
                f"coefficient {index}={coefficient} exceeds 15 magnitude bits; "
                "select a coarser quantization table"
            )

    reconstructed_padded = tuple(
        (
            sum(
                coefficients[coefficient]
                * quant_steps[coefficient]
                * _IDCT_COEF_TABLE[frame][coefficient]
                for coefficient in range(8)
            )
            + 0.5
        )
        * channel_range
        + float(channel_min)
        for frame in range(8)
    )
    reconstructed = reconstructed_padded[:len(samples)]
    max_abs_error = max(
        abs(actual - expected)
        for actual, expected in zip(reconstructed, samples)
    )
    return QuantizedScalarBlock(
        coefficients=coefficients,
        reconstructed=reconstructed,
        max_abs_error=max_abs_error,
        quant_steps=quant_steps,
    )
