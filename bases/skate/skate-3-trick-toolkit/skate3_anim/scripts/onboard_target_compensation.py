"""Pure row-vector algebra for board-parented compact OnBoard targets."""

from __future__ import annotations

import numpy as np


def preserve_child_world_delta(
    child_clean_delta: np.ndarray,
    child_reference_local: np.ndarray,
    parent_clean_delta: np.ndarray,
    parent_edited_delta: np.ndarray,
) -> np.ndarray:
    """Return an edited child delta that preserves its clean posed world.

    Skate 3's decoded clip values are additive deltas.  For row vectors, the
    local posed matrix is ``delta * RIG_TPOSE_local`` and a child's hierarchy
    world is ``posed_local * parent_world``.  With only the parent delta
    edited, preserving the child world therefore requires:

      child' = child * child_ref * parent
               * inverse(parent') * inverse(child_ref)

    ``child_reference_local`` is the complete matrix, including translation.
    A signed-axis basis cannot substitute for it.
    """

    child_clean_delta = np.asarray(child_clean_delta, dtype=np.float64)
    child_reference_local = np.asarray(
        child_reference_local, dtype=np.float64
    )
    parent_clean_delta = np.asarray(parent_clean_delta, dtype=np.float64)
    parent_edited_delta = np.asarray(parent_edited_delta, dtype=np.float64)
    for name, matrix in (
        ("child_clean_delta", child_clean_delta),
        ("child_reference_local", child_reference_local),
        ("parent_clean_delta", parent_clean_delta),
        ("parent_edited_delta", parent_edited_delta),
    ):
        if matrix.shape != (4, 4):
            raise ValueError(f"{name} must be a 4x4 matrix")
    return (
        child_clean_delta
        @ child_reference_local
        @ parent_clean_delta
        @ np.linalg.inv(parent_edited_delta)
        @ np.linalg.inv(child_reference_local)
    )
