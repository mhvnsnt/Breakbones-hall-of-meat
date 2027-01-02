"""
Skate 3 AIPath recorder  --  external RPCS3-memory tool, CustomTkinter UI.

Poll cadence: **engine-frame sync** -- watch a small signature for change and
only process on engine-frame advance (one process == one game frame, no aliasing).

Emission policy: byte-for-byte port of Sk2's
`PhysOutConditioner_PathRecording::ShouldOutputNode` (sk82_na_zd.xex 0x82ac39a0).
Adaptive -- always emit on events / bitflag flips / new trajectories / the 128-frame
hard cap, else run a linear-interpolation fidelity test against the per-frame
high-detail buffer (pos < 0.02 u, board+skater orientations < 5 deg, half-widths
within 7) and skip emit if LERP between the last-emitted and the candidate can
faithfully reproduce every intermediate frame. This is what produces the variable
2-23 frames-since-last-node gaps seen in shipped Sk3 AIPath PSGs.

Output: AIPathRecorder/recordings/aipath_<ts>.bin
File format:  "AIPNODE2" + u32 LE count + per-node { 44 B tAIPathNode,
                                                     u8 hasExt,
                                                     40 B tAIPathNodeExtData if hasExt }
(P4 = ArenaBuilder.Core packer reads this and emits the .psg-embedded form.)

Layouts confirmed byte-for-byte against a shipped Sk3 PSG dump
(AIPATHDUMP.txt -> tAIPathNode 44 B, tAIPathNodeExtData 40 B; mEventType enum:
None=0, StartTrick=1, EndTrick=2, IncidentalAir=4).

Offsets: DlcBuilder.Core/docs/AIPath_Node_Sk3_PhysOut_Offsets.md
Requires:  pip install pymem customtkinter      (Skate 3 must be running in RPCS3)
Run:       python recorder.py
"""

import ctypes
import datetime
import math
import os
import struct
import sys
import threading
import time
import tkinter as tk
from collections import deque
from dataclasses import dataclass, field
from typing import Optional, Tuple

try:
    import pymem
    import pymem.exception
except ImportError:
    sys.exit("pymem is not installed.  Run:  pip install pymem")

try:
    import customtkinter as ctk
except ImportError:
    sys.exit("customtkinter is not installed.  Run:  pip install customtkinter")


# --- RPCS3 guest -> host memory mapping --------------------------------------
HOST_BASE = 0x300000000
SIM_SINGLETON = 0x0192FE08

OFF_SIM_MGR         = 0xC0
OFF_MGR_SKATER      = 0x10
OFF_SKATER_PPHILOD  = 0x710
OFF_PPHILOD_PHYSOUT = 0x708

MODULE_NAMES = [
    "SkateboardReckoning", "SkateboardMotion", "Air", "Physics", "Grinds",
    "Skeleton", "Collision", "State", "Ground", "SystemReckoning", "Audio",
    "Camera", "Trick", "Intents", "Animation", "Scoring2", "Filtered",
    "PathRecording", "OffBoard",
]

# In-module field offsets (runtime-confirmed -- see the doc).
SR_TRANSFORM         = 0x00     # SkateboardReckoning.mTransform        Matrix44Affine
SR_DECK_POSITION     = 0x90     # SkateboardReckoning.mDeckPosition     Vector3
SR_IS_FLIPPED        = 0x110    # SkateboardReckoning.mIsTransformFlipped  bool (= fakie)
AIR_TRAJ_OFFSET      = 0x60     # Air.mTrajectoryOffset                 Vector3
AIR_TRAJ_START_POS   = 0xF0     # Air.mTrajectoryStruct + 0x00          Vector3
AIR_TRAJ_START_VEL   = 0x100    # Air.mTrajectoryStruct + 0x10          Vector3
AIR_IS_TRAJ_VALID    = 0x1A5    # Air.mIsTrajValid                      u8
                                # Sk2 conditioner gates UpdateTrajectoryData
                                # on this byte (sk82_na_zd.xex disasm
                                # @0x82ac2880: lbz r10, 0x1A5(r11)).
                                # Trajectory struct is stale unless this set.
AIR_IS_AIRBORNE      = 0x1B6    # Air.mIsSkateboardAirborne             bool
SKEL_ROOT_MATRIX     = 0x170    # Skeleton.mSkeletonRootMatrix          Matrix44Affine
SKEL_EFF_ROOT_MATRIX = 0x1B0    # Skeleton.mEffectiveSkeletonRootMatrix Matrix44Affine
STATE_CATEGORY       = 0x0C     # State.mPhysicsStateCategory           int  (coarse)
STATE_FINE           = 0x10     # State.mPhysicsState                   int  (fine)
STATE_FRAMES_SINCE_RESET = 0x14 # State.mFramesSinceReset -- engine's per-respawn
                                # counter: 0 the frame a reset/teleport fires,
                                # increments every frame thereafter. Offset
                                # extracted from Sk2 _zd
                                # BreadCrumbManager::Implementation::Update
                                # (sk82_na_zd.xex @ 0x83236c48,
                                #  `lwz r5, 0x14(r6)` where r6 = PhysOut->mState).
                                # Assumed identical in Sk3; the UI shows it
                                # live so we can verify or correct.
SC2_CLUSTER          = 0x98     # Scoring2 raw-scorable cluster, 9 dwords +0x98..+0xB8
SC2_FIN_AIR_SPIN     = 0x2670   # Scoring2.mAirFinishedData.mPlayerSpin180Count
SC2_FIN_AIR_FLIPS    = 0x2674   # Scoring2.mAirFinishedData.mPlayerNumFlips
SC2_CUR_AIR_SPIN     = 0x3018   # Scoring2.mCurrentAirData.mPlayerSpin180Count
SC2_CUR_AIR_FLIPS    = 0x301C   # Scoring2.mCurrentAirData.mPlayerNumFlips
INT_IS_CROUCHED      = 0x34     # Intents -- crouch flag (ollie wind-up; 0 during a manual)

MAT_WAXIS = 0x30
STATE_OFFBOARD = 500
SCORABLE_INVALID = 0xFFFFFFFF

STATE_NAMES = {100: "on-board  ·  ground", 200: "on-board  ·  air", 500: "off-board"}

# Scoring2 raw-scorable cluster slots, in struct order.
CLUSTER_LABELS = [
    "ScorableID", "Started", "Ended", "Revert +", "Revert -",
    "Manual +", "Manual -", "Pslide +", "Pslide -",
]
STARTED_SLOT_INDICES = (1, 3, 5, 7)         # +0x9C, +0xA4, +0xAC, +0xB4
FINISHED_SLOT_INDICES = (2, 4, 6, 8)        # +0xA0, +0xA8, +0xB0, +0xB8
STARTED_SLOTS = {1: "trick started", 3: "revert started",
                 5: "manual started", 7: "powerslide started"}

# tAIPathNode.m_i8Flags bits (Sk3 EBOOT strings @ 0x149b078, in order;
# the 5th slot "NodeBitFlag5" is reserved -- never set across 1409 shipped nodes).
BIT_BOARD_FLIPPED = 0x01   # mIsBoardFlipped  (= fakie)
BIT_CROUCHED      = 0x02   # mIsCrouched
BIT_AIRBORNE      = 0x04   # mIsAirborne
BIT_OFFBOARD      = 0x08   # mIsOffBoard
BIT_RESERVED_5    = 0x10   # NodeBitFlag5  -- reserved, do not set

# tAIPathNode.m_uiEventType (confirmed values: 0, 1, 2, 4 in AIPATHDUMP).
EVT_NONE           = 0
EVT_START_TRICK    = 1
EVT_END_TRICK      = 2
EVT_INCIDENTAL_AIR = 4

# tAIPathNodeExtData.m_i8Flags bits (matches Sk2).
EXT_HAS_TRAJECTORY = 0x01
EXT_HAS_FRONTFLIP  = 0x02
EXT_HAS_BACKFLIP   = 0x04

# Emission policy -- emit ONE NODE PER CAPTURED ENGINE FRAME.
# The old Sk2 ShouldOutputNode filter (high-detail buffer + LERP-tolerance check
# + 128-frame cap) was too aggressive: it dropped enough frames that AI skaters
# following the path lost fidelity in tight turns / quick state changes. With
# every frame captured the AI gets the exact route, at the cost of larger PSGs.
IDLE_WAIT_S          = 0.001                    # sleep between change-detect probes
IDLE_REFRESH_S       = 0.2                      # republish snapshot every 200 ms when idle
SPEED_WINDOW_S       = 0.2                      # rolling speed window (smooths jitter)

# Respawn detection -- engine counter only, with a "stay-low" confirmation
# window. State+0x14 in Sk3 isn't strictly mFramesSinceReset (the field at
# that offset spuriously zeroes for events other than respawn) but a REAL
# respawn produces the pattern "<large> -> 0 -> 1 -> 2 -> ...", whereas a
# spurious zero bounces straight back ("<large> -> 0 -> <large+1>"). So when
# the counter drops, we don't fire yet; we wait for it to stay below the
# pre-drop value for several consecutive frames, then confirm.
RESET_HOLD_S              = 1.5                 # UI indicator stays lit this long
RESET_FSR_PREV_MIN        = 30                  # min "established baseline" before a drop counts
RESET_CONFIRM_FRAMES      = 3                   # frames the value must STAY below the pre-drop high-water

# Recording file format (AIPNODE3) -- everything the ArenaBuilder needs in one
# .bin (no sidecars). The recorder auto-splits on every detected engine reset,
# so a session with N respawns ends with N+1 paths in one file.
#
# File layout:
#   "AIPNODE3"               magic (8 B)
#   u32 LE schema_version    = 3
#   u64 LE allowed_skaters   tAIPath.m_AllowedSkaters bitmask
#                            (stock: 0x3FFFFFFFFFFFFFFF = any skater)
#   u8  skill_level          tAIPath.m_SkillLevel
#   u8  is_loop              file-wide default for tAIPath.m_IsLoop
#   u8  reserved[6]
#   u16 LE name_stem_len
#   utf8 name_stem           prefix for per-path names ("freeskate_dwmc")
#   u32 LE path_count
#   For each path:
#     u32 LE node_count
#     For each node:
#       44 B tAIPathNode
#       u8  has_ext
#       40 B tAIPathNodeExtData (if has_ext)
AIPNODE_MAGIC             = b"AIPNODE3"
AIPNODE_VERSION           = 3
DEFAULT_ALLOWED_SKATERS   = 0x3FFFFFFFFFFFFFFF
DEFAULT_SKILL_LEVEL       = 0
DEFAULT_IS_LOOP           = 0
DEFAULT_NAME_STEM         = "recording"

# 3D canvas viz
CANVAS_W                  = 440
CANVAS_H                  = 380                 # taller — head sits higher in frame
CANVAS_LIVE_POINTS        = 220                 # ~7 sec at 30 Hz
CANVAS_ARC_HISTORY        = 8                   # most recent trajectories kept
CANVAS_ARC_SAMPLES        = 28                  # points sampled along each arc
CANVAS_YAW                = -0.6                # rad; -ve so +Z projects down-left (textbook layout)
CANVAS_PITCH              = 0.45                # rad, isometric pitch
CANVAS_PAD                = 18                  # px margin inside canvas
CANVAS_SCALE_PX_PER_M     = 22                  # fixed world → screen scale
CANVAS_GRID_STEP_M        = 1.0                 # fixed grid step (metres per unit)
CANVAS_GRID_CELLS         = 10                  # cells per axis (frame = 10 m on a side)
GRAVITY_MPS2              = 9.80665             # Sk2 traj asserts -9.8 in y

# Airborne edge debounce. PhysOut_Air.mIsSkateboardAirborne flickers during
# wall contacts, micro-bounces, and certain animation transitions; raw 0->1
# edges fire multiple times per ollie. We require N consecutive same-state
# frames before promoting a candidate edge to a confirmed launch/land.
AIR_CONFIRM_FRAMES        = 3



# --- memory access -----------------------------------------------------------
class Sk3Mem:
    """Raw read access to RPCS3's mapped PS3 guest memory (big-endian)."""

    def __init__(self):
        self.pm = pymem.Pymem("rpcs3.exe")

    def rd(self, a, n):   return self.pm.read_bytes(HOST_BASE + a, n)
    def u8(self, a):      return self.rd(a, 1)[0]
    def u32(self, a):     return struct.unpack(">I", self.rd(a, 4))[0]
    def i32(self, a):     return struct.unpack(">i", self.rd(a, 4))[0]
    def f32(self, a):     return struct.unpack(">f", self.rd(a, 4))[0]
    def vec3(self, a):    return struct.unpack(">fff", self.rd(a, 12))
    def mat44(self, a):   return struct.unpack(">16f", self.rd(a, 64))


class Sk3Chain:
    """Walks Simulation -> ... -> PhysOut and resolves the 19 module pointers."""

    def __init__(self, mem):
        self.m = mem
        self.physout = 0
        self.modules = {}

    def walk(self):
        m = self.m
        sim = m.u32(SIM_SINGLETON)
        if not sim:
            return False
        mgr = m.u32(sim + OFF_SIM_MGR)
        if not mgr:
            return False
        skater = m.u32(mgr + OFF_MGR_SKATER)
        if not skater:
            return False
        pphilod = m.u32(skater + OFF_SKATER_PPHILOD)
        if not pphilod:
            return False
        self.physout = m.u32(pphilod + OFF_PPHILOD_PHYSOUT)
        if not self.physout:
            return False
        self.modules = {name: m.u32(self.physout + i * 4)
                        for i, name in enumerate(MODULE_NAMES)}
        return True

    def module(self, name):
        return self.modules.get(name, 0)


# --- AIPath compression helpers ----------------------------------------------
def pack_component(c):
    """CompressedQuaternion component -- matches Sk8::AIPath::PackComponent."""
    return max(0, min(255, int((c + 1.0) * 127.5)))


def pack_quat(q):
    return bytes(pack_component(c) for c in q)


def mat44_to_quat(m):
    """Rotation of a Matrix44Affine -> unit quaternion (x, y, z, w)."""
    m00, m01, m02 = m[0], m[1], m[2]
    m10, m11, m12 = m[4], m[5], m[6]
    m20, m21, m22 = m[8], m[9], m[10]
    tr = m00 + m11 + m22
    if tr > 0.0:
        s = math.sqrt(tr + 1.0) * 2.0
        w, x, y, z = 0.25 * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s
    elif m00 > m11 and m00 > m22:
        s = math.sqrt(1.0 + m00 - m11 - m22) * 2.0
        w, x, y, z = (m21 - m12) / s, 0.25 * s, (m01 + m10) / s, (m02 + m20) / s
    elif m11 > m22:
        s = math.sqrt(1.0 + m11 - m00 - m22) * 2.0
        w, x, y, z = (m02 - m20) / s, (m01 + m10) / s, 0.25 * s, (m12 + m21) / s
    else:
        s = math.sqrt(1.0 + m22 - m00 - m11) * 2.0
        w, x, y, z = (m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25 * s
    n = math.sqrt(x * x + y * y + z * z + w * w) or 1.0
    return (x / n, y / n, z / n, w / n)


# --- data ---------------------------------------------------------------------
@dataclass
class ExtNodeData:
    """A 40-byte tAIPathNodeExtData (matches shipped PSG layout exactly)."""
    traj_start_pos: Tuple[float, float, float] = (0.0, 0.0, 0.0)
    traj_start_vel: Tuple[float, float, float] = (0.0, 0.0, 0.0)
    traj_offset:    Tuple[float, float, float] = (0.0, 0.0, 0.0)
    trick_index:    int = -1                     # int16; -1 = INVALID
    air_spin_180:   int = 0                      # int8
    flags:          int = 0                      # uint8 (EXT_HAS_*)

    def to_bytes(self) -> bytes:
        b = bytearray(40)
        struct.pack_into(">3f", b, 0x00, *self.traj_start_pos)
        struct.pack_into(">3f", b, 0x0C, *self.traj_start_vel)
        struct.pack_into(">3f", b, 0x18, *self.traj_offset)
        struct.pack_into(">h", b, 0x24, max(-32768, min(32767, self.trick_index)))
        struct.pack_into(">b", b, 0x26, max(-128, min(127, self.air_spin_180)))
        b[0x27] = self.flags & 0xFF
        return bytes(b)


@dataclass
class Node:
    """A 44-byte tAIPathNode (matches shipped PSG layout exactly)."""
    pos: Tuple[float, float, float]
    direction: Tuple[float, float, float]
    board_quat: Tuple[float, float, float, float]
    skater_quat: Tuple[float, float, float, float]
    bitflags:    int = 0
    frame_count: int = 1                          # m_uiFramesSinceLastNode (clamped 0..255)
    width_left:  int = 255                        # 255 = unbounded (matches shipped)
    width_right: int = 255
    event_type:  int = 0
    extra:       Tuple[int, int, int] = (0, 0, 0)
    ext:         Optional[ExtNodeData] = None     # None => m_pExtData = 0 on disk

    def to_bytes(self) -> bytes:
        b = bytearray(44)
        struct.pack_into(">3f", b, 0x00, *self.pos)
        struct.pack_into(">3f", b, 0x0C, *self.direction)
        b[0x18:0x1C] = pack_quat(self.board_quat)
        b[0x1C:0x20] = pack_quat(self.skater_quat)
        struct.pack_into(">I", b, 0x20, 0)             # m_pExtData -- P4 fixup
        b[0x24] = self.frame_count & 0xFF
        b[0x25] = self.width_left  & 0xFF
        b[0x26] = self.width_right & 0xFF
        b[0x27] = self.event_type  & 0xFF
        b[0x28] = self.bitflags    & 0xFF
        b[0x29], b[0x2A], b[0x2B] = (v & 0xFF for v in self.extra)
        return bytes(b)


@dataclass
class Telemetry:
    """Per-poll live readout (not all packed into the Node)."""
    category:        int
    fine_state:      int
    air_spin:        int
    air_flips:       int
    scorables:       Tuple[int, ...]              # 9 raw EScorableID dwords
    traj_start_pos:  Tuple[float, float, float]
    traj_start_vel:  Tuple[float, float, float]
    traj_offset:     Tuple[float, float, float]
    is_traj_valid:   bool = False                 # Air.mIsTrajValid @+0x1A5
    deck_pos:        Tuple[float, float, float] = (0.0, 0.0, 0.0)   # always read
    skel_pos:        Tuple[float, float, float] = (0.0, 0.0, 0.0)   # always read
    physout_ptr:     int = 0                                          # diagnostic
    frames_since_reset: int = -1                                      # State+0x14, see const


@dataclass
class Snapshot:
    """Latest poll result, published from the poll thread to the GUI."""
    connected: bool
    status:    str
    node:      Optional[Node]      = None
    tele:      Optional[Telemetry] = None
    speed:     float = 0.0
    latch:     Tuple = ()
    recorded:  int = 0
    poll_hz:   float = 0.0
    last_emit: str = ""
    reset_active: bool = False                   # true for RESET_HOLD_S after a detected respawn
    reset_count:  int  = 0                       # cumulative respawns since launch
    # Live engine-counter readout (frames_since_reset). Bumps each game frame;
    # snaps to 0 the frame a teleport/respawn fires.
    fsr_now:  int = -1
    fsr_prev: int = -1
    # Most recent fire's (fsr_after, fsr_before) -- inspect this when the
    # indicator goes off to see what values actually triggered it.
    last_fire_fsr:  int = -1
    last_fire_prev: int = -1
    # Multi-path recording state
    paths_count:        int = 0                  # number of paths captured this session
    current_path_nodes: int = 0                  # nodes in the currently-recording path


def capture(mem: Sk3Mem, chain: Sk3Chain) -> Tuple[Node, Telemetry]:
    """Read the live PhysOut modules into a Node (no direction) and Telemetry."""
    sr      = chain.module("SkateboardReckoning")
    air     = chain.module("Air")
    skel    = chain.module("Skeleton")
    st      = chain.module("State")
    s2      = chain.module("Scoring2")
    intents = chain.module("Intents")

    category = mem.i32(st + STATE_CATEGORY)
    offboard = (category == STATE_OFFBOARD)

    # Read both positions every frame so the UI can show them side-by-side
    # (helps diagnose which is glitching). pos = whichever matches state, as before.
    deck_pos = mem.vec3(sr   + SR_DECK_POSITION)
    skel_pos = mem.vec3(skel + SKEL_EFF_ROOT_MATRIX + MAT_WAXIS)
    pos = skel_pos if offboard else deck_pos

    board_quat  = mat44_to_quat(mem.mat44(sr + SR_TRANSFORM))
    skater_quat = mat44_to_quat(mem.mat44(skel + SKEL_ROOT_MATRIX))

    bitflags = 0
    if mem.u8(sr      + SR_IS_FLIPPED):     bitflags |= BIT_BOARD_FLIPPED
    if mem.u8(intents + INT_IS_CROUCHED):   bitflags |= BIT_CROUCHED
    if mem.u8(air     + AIR_IS_AIRBORNE):   bitflags |= BIT_AIRBORNE
    if offboard:                            bitflags |= BIT_OFFBOARD

    node = Node(pos=pos, direction=(0.0, 0.0, 0.0),
                board_quat=board_quat, skater_quat=skater_quat,
                bitflags=bitflags)
    tele = Telemetry(category=category,
                     fine_state=mem.i32(st + STATE_FINE),
                     air_spin=mem.i32(s2 + SC2_CUR_AIR_SPIN),
                     air_flips=mem.i32(s2 + SC2_CUR_AIR_FLIPS),
                     scorables=struct.unpack(">9I", mem.rd(s2 + SC2_CLUSTER, 36)),
                     traj_start_pos=mem.vec3(air + AIR_TRAJ_START_POS),
                     traj_start_vel=mem.vec3(air + AIR_TRAJ_START_VEL),
                     traj_offset=mem.vec3(air + AIR_TRAJ_OFFSET),
                     is_traj_valid=bool(mem.u8(air + AIR_IS_TRAJ_VALID)),
                     deck_pos=deck_pos,
                     skel_pos=skel_pos,
                     physout_ptr=chain.physout,
                     frames_since_reset=mem.i32(st + STATE_FRAMES_SINCE_RESET))
    return node, tele


def derive_event(latch):
    """Most-recent trick event from the scorable latch (for display)."""
    best, best_age = -1, 1 << 30
    for i in range(1, 9):
        value, age = latch[i]
        if value != SCORABLE_INVALID and age < best_age:
            best, best_age = i, age
    if best < 0 or best_age > 240:
        return "idle"
    value, age = latch[best]
    verb = STARTED_SLOTS.get(best, CLUSTER_LABELS[best] + " ")
    return f"{verb}  ·  id {value}   ({age}f ago)"


# --- GUI ----------------------------------------------------------------------
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REFRESH_MS = 60          # ~16 Hz GUI refresh
SPEED_MAX  = 60.0
SPIN_MAX   = 8.0

COL_GREEN  = "#2fa572"
COL_BLUE   = "#3b8ed0"
COL_AMBER  = "#c7892f"
COL_RED    = "#d64b4b"
COL_DIM    = "gray55"
COL_BRIGHT = "gray95"
CARD       = "#2d2d2d"
TILE_OFF   = "#1f1f1f"

STATE_COLORS = {100: COL_GREEN, 200: COL_BLUE, 500: COL_AMBER}


def _enable_high_res_timer():
    try:
        ctypes.windll.winmm.timeBeginPeriod(1)
    except Exception:
        pass


def _disable_high_res_timer():
    try:
        ctypes.windll.winmm.timeEndPeriod(1)
    except Exception:
        pass


class RecorderApp(ctk.CTk):
    def __init__(self):
        super().__init__()
        self.title("Skate 3 AIPath Recorder")
        self.geometry("580x860")
        self.minsize(540, 540)

        self.f_title   = ctk.CTkFont(size=18, weight="bold")
        self.f_huge    = ctk.CTkFont(size=30, weight="bold")
        self.f_big     = ctk.CTkFont(size=16, weight="bold")
        self.f_tile    = ctk.CTkFont(size=13, weight="bold")
        self.f_label   = ctk.CTkFont(size=12)
        self.f_section = ctk.CTkFont(size=11, weight="bold")
        self.f_small   = ctk.CTkFont(size=10)
        self.f_mono    = ctk.CTkFont(family="Consolas", size=14)

        self._snap = None
        self._stop = threading.Event()
        self._rec_lock = threading.Lock()
        self._recording = False
        self._paused    = False              # PAUSE button (only meaningful while recording)
        # Multi-path recording: every detected engine reset (respawn / retry /
        # cutscene teleport) closes the current path and opens a new one. PAUSE
        # also closes the current path so the resumed segment becomes its own
        # sub-path (clean cut, no interpolation across the pause gap). The whole
        # session lands in one .bin (AIPNODE3 format).
        self._paths = [[]]                   # list[list[Node]]
        self._restart_pending = False        # set by _toggle_record on RECORD press
        # 3D canvas buffers (poll-thread writer, UI-thread reader; protected by
        # _canvas_lock). Live path = last N emitted positions; arcs = list of
        # sampled trajectory curves drawn as polylines.
        self._canvas_lock      = threading.Lock()
        self._live_xyz         = deque(maxlen=CANVAS_LIVE_POINTS)
        self._live_arcs        = deque(maxlen=CANVAS_ARC_HISTORY)
        self._current_arc      = None        # (launch_t, p0, v0) while airborne
        # File-level metadata (user-editable in the SESSION SETTINGS card).
        # Defaults match stock-DLC conventions so the user can just hit RECORD.
        self._meta = {
            "allowed_skaters": DEFAULT_ALLOWED_SKATERS,
            "skill_level":     DEFAULT_SKILL_LEVEL,
            "is_loop":         DEFAULT_IS_LOOP,
            "name_stem":       DEFAULT_NAME_STEM,
        }

        _enable_high_res_timer()

        self.body = ctk.CTkScrollableFrame(self, fg_color="transparent")
        self.body.pack(fill="both", expand=True)

        self._build_header()
        self._build_telemetry()
        self._build_position()
        self._build_canvas()
        self._build_flags()
        self._build_air()
        self._build_scorables()
        self._build_recording()

        self.protocol("WM_DELETE_WINDOW", self._on_close)
        self._thread = threading.Thread(target=self._poll, daemon=True)
        self._thread.start()
        self.after(REFRESH_MS, self._refresh)

    # -- widget construction --------------------------------------------------
    def _card(self, title):
        wrap = ctk.CTkFrame(self.body, fg_color="transparent")
        wrap.pack(fill="x", padx=14, pady=(2, 4))
        if title:
            ctk.CTkLabel(wrap, text=title, font=self.f_section,
                         text_color=COL_DIM, anchor="w").pack(fill="x", padx=4)
        card = ctk.CTkFrame(wrap, fg_color=CARD, corner_radius=12)
        card.pack(fill="x", pady=(2, 0))
        return card

    def _build_header(self):
        hdr = ctk.CTkFrame(self.body, fg_color="transparent")
        hdr.pack(fill="x", padx=16, pady=(12, 6))
        ctk.CTkLabel(hdr, text="SKATE 3  ·  AIPATH RECORDER",
                     font=self.f_title).pack(side="left")
        box = ctk.CTkFrame(hdr, fg_color="transparent")
        box.pack(side="right")
        self.dot = ctk.CTkLabel(box, text="●", font=self.f_big, text_color=COL_DIM)
        self.dot.pack(side="left", padx=(0, 5))
        self.status_lbl = ctk.CTkLabel(box, text="starting …",
                                       font=self.f_label, text_color=COL_DIM)
        self.status_lbl.pack(side="left")

    def _build_telemetry(self):
        card = self._card("TELEMETRY")
        card.grid_columnconfigure((0, 1), weight=1, uniform="t")

        speed = ctk.CTkFrame(card, fg_color="transparent")
        speed.grid(row=0, column=0, sticky="ew", padx=16, pady=14)
        ctk.CTkLabel(speed, text="SPEED", font=self.f_section,
                     text_color=COL_DIM).pack(anchor="w")
        line = ctk.CTkFrame(speed, fg_color="transparent")
        line.pack(anchor="w", fill="x")
        self.speed_val = ctk.CTkLabel(line, text="0.0", font=self.f_huge)
        self.speed_val.pack(side="left")
        ctk.CTkLabel(line, text=" u/s", font=self.f_label,
                     text_color=COL_DIM).pack(side="left", pady=(12, 0))
        self.speed_bar = ctk.CTkProgressBar(speed, height=8,
                                            progress_color=COL_GREEN, fg_color=TILE_OFF)
        self.speed_bar.set(0)
        self.speed_bar.pack(fill="x", pady=(8, 0))

        state = ctk.CTkFrame(card, fg_color="transparent")
        state.grid(row=0, column=1, sticky="ew", padx=16, pady=14)
        ctk.CTkLabel(state, text="STATE", font=self.f_section,
                     text_color=COL_DIM).pack(anchor="w")
        self.state_val = ctk.CTkLabel(state, text="—", font=self.f_big)
        self.state_val.pack(anchor="w", pady=(8, 0))
        self.fine_val = ctk.CTkLabel(state, text="", font=self.f_small,
                                     text_color=COL_DIM)
        self.fine_val.pack(anchor="w")

    def _build_position(self):
        card = self._card("POSITION  (world XYZ)")
        wrap = ctk.CTkFrame(card, fg_color="transparent")
        wrap.pack(fill="x", padx=16, pady=(12, 6))
        ctk.CTkLabel(wrap, text="DECK", width=58, font=self.f_section,
                     text_color=COL_DIM, anchor="w").pack(side="left")
        self.pos_val = ctk.CTkLabel(wrap, text="—", font=self.f_mono, anchor="w")
        self.pos_val.pack(side="left", fill="x", expand=True)

        wrap2 = ctk.CTkFrame(card, fg_color="transparent")
        wrap2.pack(fill="x", padx=16, pady=(0, 6))
        ctk.CTkLabel(wrap2, text="SKEL", width=58, font=self.f_section,
                     text_color=COL_DIM, anchor="w").pack(side="left")
        self.skel_pos_val = ctk.CTkLabel(wrap2, text="—", font=self.f_mono,
                                         anchor="w")
        self.skel_pos_val.pack(side="left", fill="x", expand=True)

        wrap3 = ctk.CTkFrame(card, fg_color="transparent")
        wrap3.pack(fill="x", padx=16, pady=(0, 12))
        ctk.CTkLabel(wrap3, text="PHYS", width=58, font=self.f_section,
                     text_color=COL_DIM, anchor="w").pack(side="left")
        self.physout_val = ctk.CTkLabel(wrap3, text="—", font=self.f_small,
                                        text_color=COL_DIM, anchor="w")
        self.physout_val.pack(side="left", fill="x", expand=True)

    def _build_canvas(self):
        card = self._card(f"PATH PREVIEW  ·  last {CANVAS_LIVE_POINTS} nodes + recent trajectories  ·  iso XYZ")
        # tkinter Canvas hosted inside the CTkFrame; bg matches CARD color
        # (CARD constant is hex like "#1f1f1f"). highlightthickness=0 hides the
        # default focus border.
        self.canvas = tk.Canvas(card, width=CANVAS_W, height=CANVAS_H,
                                bg=CARD, highlightthickness=0,
                                borderwidth=0)
        self.canvas.pack(fill="x", padx=16, pady=(8, 12))
        # Single-line readout below the canvas: live bbox extent.
        self.canvas_info = ctk.CTkLabel(card, text="—", font=self.f_small,
                                        text_color=COL_DIM, anchor="w")
        self.canvas_info.pack(fill="x", padx=18, pady=(0, 8))

    def _build_flags(self):
        card = self._card("STATE FLAGS")
        card.grid_columnconfigure((0, 1, 2, 3), weight=1, uniform="f")
        self.flag_tiles = {}
        for i, name in enumerate(["airborne", "crouched", "fakie", "off-board"]):
            tile = ctk.CTkLabel(card, text=name.upper(), font=self.f_tile,
                                fg_color=TILE_OFF, corner_radius=8, height=46,
                                text_color=COL_DIM)
            tile.grid(row=0, column=i, sticky="ew", padx=6, pady=12)
            self.flag_tiles[name] = tile

    def _build_air(self):
        card = self._card("AIR  /  TRICK")
        inner = ctk.CTkFrame(card, fg_color="transparent")
        inner.pack(fill="x", padx=16, pady=(14, 6))
        inner.grid_columnconfigure((0, 1), weight=1, uniform="a")

        spin = ctk.CTkFrame(inner, fg_color="transparent")
        spin.grid(row=0, column=0, sticky="ew")
        ctk.CTkLabel(spin, text="SPIN  (half-turns)", font=self.f_section,
                     text_color=COL_DIM).pack(anchor="w")
        self.spin_val = ctk.CTkLabel(spin, text="0", font=self.f_huge)
        self.spin_val.pack(anchor="w")
        self.spin_bar = ctk.CTkProgressBar(spin, height=8,
                                           progress_color=COL_BLUE, fg_color=TILE_OFF)
        self.spin_bar.set(0)
        self.spin_bar.pack(fill="x", padx=(0, 16), pady=(6, 0))

        flips = ctk.CTkFrame(inner, fg_color="transparent")
        flips.grid(row=0, column=1, sticky="ew")
        ctk.CTkLabel(flips, text="FLIPS", font=self.f_section,
                     text_color=COL_DIM).pack(anchor="w")
        self.flips_val = ctk.CTkLabel(flips, text="0", font=self.f_huge)
        self.flips_val.pack(anchor="w")

        ctk.CTkLabel(card, text="LAST TRICK EVENT", font=self.f_section,
                     text_color=COL_DIM).pack(anchor="w", padx=16, pady=(4, 0))
        self.trick_val = ctk.CTkLabel(card, text="idle", font=self.f_big,
                                      text_color=COL_BRIGHT)
        self.trick_val.pack(anchor="w", padx=16, pady=(0, 14))

    def _build_scorables(self):
        card = self._card("SCORABLES")
        grid = ctk.CTkFrame(card, fg_color="transparent")
        grid.pack(fill="x", padx=6, pady=4)
        for c in range(9):
            grid.grid_columnconfigure(c, weight=1, uniform="s")
        self.score_tiles = []
        # 9 slots in a single row. Row 0 = column header (label), row 1 =
        # value tile that lights up. Headers come from CLUSTER_LABELS.
        for i in range(9):
            ctk.CTkLabel(grid, text=CLUSTER_LABELS[i], font=self.f_small,
                         text_color=COL_DIM, anchor="center").grid(
                row=0, column=i, sticky="ew", padx=2, pady=(2, 0))
            tile = ctk.CTkLabel(grid, text="—",
                                font=self.f_small, fg_color=TILE_OFF,
                                corner_radius=6, height=22, text_color=COL_DIM)
            tile.grid(row=1, column=i, sticky="ew", padx=2, pady=(0, 2))
            self.score_tiles.append(tile)

    def _build_recording(self):
        card = self._card("RECORDING   ·   engine-frame sync  /  Sk2 ShouldOutputNode (adaptive)")
        row = ctk.CTkFrame(card, fg_color="transparent")
        row.pack(fill="x", padx=16, pady=(14, 4))

        left = ctk.CTkFrame(row, fg_color="transparent")
        left.pack(side="left")
        ctk.CTkLabel(left, text="NODES CAPTURED", font=self.f_section,
                     text_color=COL_DIM).pack(anchor="w")
        self.nodes_val = ctk.CTkLabel(left, text="0", font=self.f_huge)
        self.nodes_val.pack(anchor="w")
        self.paths_val = ctk.CTkLabel(left, text="0 paths  ·  0 in current",
                                      font=self.f_small, text_color=COL_DIM)
        self.paths_val.pack(anchor="w")
        self.last_emit_lbl = ctk.CTkLabel(left, text="", font=self.f_small,
                                          text_color=COL_DIM)
        self.last_emit_lbl.pack(anchor="w")

        self.rec_btn = ctk.CTkButton(row, text="● RECORD", font=self.f_big,
                                     width=150, height=50, corner_radius=10,
                                     fg_color=COL_GREEN, hover_color="#268a5f",
                                     command=self._toggle_record)
        self.rec_btn.pack(side="right")

        # PAUSE -- only effective while recording. Closes the current path on
        # pause so the resumed segment opens as a fresh sub-path (same flow as
        # respawn-driven path splitting). Disabled visually when not recording.
        self.pause_btn = ctk.CTkButton(row, text="❚❚ PAUSE", font=self.f_big,
                                       width=130, height=50, corner_radius=10,
                                       fg_color=TILE_OFF, hover_color="#3a3a3a",
                                       text_color=COL_DIM, state="disabled",
                                       command=self._toggle_pause)
        self.pause_btn.pack(side="right", padx=(0, 10))

        # Respawn / reset indicator -- lights up red for RESET_HOLD_S after the
        # poll loop spots a sustained position discontinuity (= teleport).
        self.reset_pill = ctk.CTkLabel(card,
                                       text="● no reset detected",
                                       font=self.f_tile,
                                       fg_color=TILE_OFF, corner_radius=8,
                                       text_color=COL_DIM, height=36,
                                       anchor="w")
        self.reset_pill.pack(fill="x", padx=16, pady=(8, 0))
        # Live detector diagnostic readout (per-frame numbers feeding the gate)
        self.reset_diag = ctk.CTkLabel(card, text="", font=self.f_small,
                                       text_color=COL_DIM, anchor="w")
        self.reset_diag.pack(fill="x", padx=18, pady=(2, 0))

        self.save_lbl = ctk.CTkLabel(card, text="", font=self.f_small,
                                     text_color=COL_DIM, anchor="w")
        self.save_lbl.pack(fill="x", padx=16, pady=(0, 12))

    # -- poll thread ----------------------------------------------------------
    def _poll(self):
        """Engine-frame-synchronised poll loop.

        We never block on a fixed-rate timer. Instead we cheaply probe a small
        15-byte 'signature' (deck pos + a few state bytes) at up to ~1 kHz and
        only run the full capture / event / emit pipeline when that signature
        changes -- i.e. when the engine has actually written new state. One
        processed iteration = one engine frame, so `m_uiFramesSinceLastNode`,
        the rolling-speed window, and the snapshot's fps readout all refer to
        real game frames regardless of whether RPCS3 is running at 30 / 60 /
        180 fps.
        """
        mem = chain = None
        prev_emit_node = None             # last EMITTED Node object (patched retroactively)
        pos_window     = deque()          # (t, pos) samples for the rolling speed readout
        prev_bf        = 0
        # Airborne debounce state machine. confirmed_airborne flips only
        # after AIR_CONFIRM_FRAMES consecutive same-state samples; raw bit
        # chatter (wall touch, micro-bounce) gets filtered out.
        confirmed_airborne = False
        air_change_streak  = 0
        # Snapshot taken at the FIRST raw 0->1 sample so a delayed-confirmed
        # launch still reports the original launch position / velocity /
        # timestamp -- not the position 3 frames later.
        candidate_launch_pos  = None
        candidate_launch_traj = None
        candidate_launch_t    = None
        # Sk2 trajectory placement (sk82_na_zd.xex @ 0x82ac4220
        # PhysOutModule_PathRecording::Update + @ 0x8273c2d0 Node::AddTrajectoryData):
        #   - On airborne edge 0->1, snapshot the launch frame's trajectory params
        #     (TrajectoryStartPos/StartVel/Offset) and stash a reference to the
        #     emitted launch node.
        #   - On airborne edge 1->0 (land), retroactively patch the LAUNCH node's
        #     ext-data with the trajectory snapshot + the now-known spin/flips
        #     (Scoring2.mAirFinishedData -- ported as Node::UpdateAirData).
        #   - Promote launch event-type: StartTrick keeps StartTrick (trick fired
        #     at takeoff), everything else -> IncidentalAir. Land node never
        #     carries the ext blob and never gets tagged IncidentalAir.
        pending_launch_node = None
        pending_launch_traj = None
        latch = [[SCORABLE_INVALID, 1 << 30] for _ in range(9)]
        frames_since_emit = 0
        frames_total = 0
        last_sig = None
        poll_t0  = time.perf_counter()
        last_refresh_t  = poll_t0
        last_emit_reason = ""
        # Respawn detection -- ONLY the engine's per-respawn counter
        # (State.mFramesSinceReset @ STATE_FRAMES_SINCE_RESET). Increments
        # every game frame; zeroed when the engine processes a teleport
        # (respawn / retry / dev reset / scene cutscene). A drop in the value
        # = a reset just fired this frame.
        # prev_chain_physout filters out frames where the SkaterManager's
        # local-skater slot flickered to a different actor for one frame --
        # that other actor has its own mFramesSinceReset, and reading it
        # produces a spurious "drop" relative to the player's counter.
        prev_frames_since_reset = -1
        prev_chain_physout      = 0
        last_reset_at           = -1e9
        reset_count             = 0
        last_fire_fsr           = -1
        last_fire_prev          = -1
        # Pending-reset window: when fsr drops below prev, we capture the
        # high-water and count how many subsequent frames stay below it.
        # On 3+ stay-low frames we confirm; if it bounces back above the
        # high-water within the window, we discard (was a spurious blip).
        pending_high_water      = -1
        pending_stay_low        = 0

        while not self._stop.is_set():
            if mem is None:
                try:
                    mem = Sk3Mem()
                    chain = Sk3Chain(mem)
                except pymem.exception.ProcessNotFound:
                    self._snap = Snapshot(False, "waiting for rpcs3.exe …")
                    time.sleep(1.0)
                    continue
                except Exception as exc:                       # noqa: BLE001
                    self._snap = Snapshot(False, f"attach failed: {exc}")
                    time.sleep(1.0)
                    continue

            try:
                if not chain.walk():
                    self._snap = Snapshot(False, "waiting for an in-game skater …")
                    prev_emit_node = None
                    pos_window.clear()
                    last_sig = None
                    prev_frames_since_reset = -1
                    prev_chain_physout = 0
                    pending_high_water = -1
                    pending_stay_low = 0
                    pending_launch_node = None
                    pending_launch_traj = None
                    confirmed_airborne = False
                    air_change_streak  = 0
                    candidate_launch_pos  = None
                    candidate_launch_traj = None
                    candidate_launch_t    = None
                    with self._canvas_lock:
                        self._live_xyz.clear()
                        self._live_arcs.clear()
                    self._current_arc = None
                    time.sleep(0.3)
                    continue

                # honor a RECORD-press restart: start the recording with a clean
                # first-node-at-press emit (no inheritance from the pre-press path).
                if self._restart_pending:
                    self._restart_pending = False
                    prev_emit_node = None
                    pos_window.clear()
                    frames_since_emit = 0
                    last_emit_reason = "record start"
                    pending_launch_node = None
                    pending_launch_traj = None
                    confirmed_airborne = False
                    air_change_streak  = 0
                    candidate_launch_pos  = None
                    candidate_launch_traj = None
                    candidate_launch_t    = None
                    with self._canvas_lock:
                        self._live_xyz.clear()
                        self._live_arcs.clear()
                    self._current_arc = None

                # cheap change-detect: 12 B deck pos + 12 B skel root pos + 3 B
                # state flag bytes. The skel pos is in the signature too because
                # when the player is off-board the deck stops updating, and we'd
                # otherwise skip every off-board frame (including the post-respawn
                # ones where only the skeleton has moved).
                sr_addr   = chain.module("SkateboardReckoning")
                int_addr  = chain.module("Intents")
                air_addr  = chain.module("Air")
                skel_addr = chain.module("Skeleton")
                sig = (mem.rd(sr_addr   + SR_DECK_POSITION, 12)
                       + mem.rd(skel_addr + SKEL_EFF_ROOT_MATRIX + MAT_WAXIS, 12)
                       + bytes([mem.u8(sr_addr  + SR_IS_FLIPPED),
                                mem.u8(int_addr + INT_IS_CROUCHED),
                                mem.u8(air_addr + AIR_IS_AIRBORNE)]))
                now = time.perf_counter()

                if sig == last_sig:
                    # engine hasn't advanced -- keep the GUI alive but skip processing
                    if (now - last_refresh_t) > IDLE_REFRESH_S:
                        last_refresh_t = now
                        prior = self._snap
                        if prior is not None and prior.connected:
                            dt_tot = now - poll_t0
                            fps = frames_total / dt_tot if dt_tot > 0 else 0.0
                            self._snap = Snapshot(
                                True,
                                f"connected  ·  {fps:.0f} fps engine  ·  idle",
                                prior.node, prior.tele, 0.0,
                                prior.latch, prior.recorded,
                                poll_hz=fps, last_emit=prior.last_emit,
                                reset_active=(now - last_reset_at) < RESET_HOLD_S,
                                reset_count=reset_count,
                                fsr_now=prior.fsr_now,
                                fsr_prev=prior.fsr_prev,
                                last_fire_fsr=last_fire_fsr,
                                last_fire_prev=last_fire_prev,
                                paths_count=prior.paths_count,
                                current_path_nodes=prior.current_path_nodes,
                            )
                    time.sleep(IDLE_WAIT_S)
                    continue

                last_sig = sig
                last_refresh_t = now
                frames_total += 1
                frames_since_emit += 1

                # full per-frame capture
                node, tele = capture(mem, chain)

                # Respawn detection -- watch the engine counter at
                # STATE_FRAMES_SINCE_RESET, but a single drop isn't enough on
                # its own (State+0x14 in Sk3 spuriously zeros mid-play and
                # bounces straight back). A REAL respawn produces the pattern
                # "<high> -> 0 -> 1 -> 2 -> 3 -> ..."; a spurious zero gives
                # "<high> -> 0 -> <high+1>". So when a drop happens, we open
                # a pending window with the pre-drop "high water" and require
                # the value to STAY below it for RESET_CONFIRM_FRAMES
                # consecutive frames before we confirm. Spurious bounces fail
                # the check because the next frame is already back above the
                # high-water.
                fsr = tele.frames_since_reset
                chain_stable = (prev_chain_physout != 0
                                and chain.physout == prev_chain_physout)
                fired = False
                if pending_high_water >= 0:
                    if not chain_stable or fsr >= pending_high_water or fsr < 0:
                        # bounced back / chain swapped / bad read -- discard
                        pending_high_water = -1
                        pending_stay_low = 0
                    else:
                        pending_stay_low += 1
                        if pending_stay_low >= RESET_CONFIRM_FRAMES:
                            reset_count   += 1
                            last_reset_at  = now
                            last_fire_fsr  = fsr
                            last_fire_prev = pending_high_water
                            print(f"[reset] #{reset_count}  fsr "
                                  f"{pending_high_water} -> 0 (stayed low for "
                                  f"{pending_stay_low} frames)  "
                                  f"physout=0x{chain.physout:08X}", flush=True)
                            pending_high_water = -1
                            pending_stay_low = 0
                            fired = True
                elif (chain_stable
                      and prev_frames_since_reset >= RESET_FSR_PREV_MIN
                      and 0 <= fsr < prev_frames_since_reset):
                    # drop detected -- open the confirmation window
                    pending_high_water = prev_frames_since_reset
                    pending_stay_low = 1

                if fired:
                    # While recording, close the current path and open a new
                    # one (only if the current path has any nodes -- avoid
                    # creating empty paths from back-to-back resets).
                    with self._rec_lock:
                        if self._recording and self._paths[-1]:
                            self._paths.append([])
                    # Force a "first node" on the next emit so the new path
                    # starts cleanly at the post-respawn position.
                    prev_emit_node = None
                    pos_window.clear()
                    frames_since_emit = 0
                    last_emit_reason = "path split (respawn)"
                    # Drop any in-flight launch: the respawn killed the arc.
                    pending_launch_node = None
                    pending_launch_traj = None
                    # Clear the 3D canvas — post-reset frame is a teleport, the
                    # pre-reset trail bears no relation to where the skater is
                    # now (otherwise the auto-bbox zooms way out).
                    with self._canvas_lock:
                        self._live_xyz.clear()
                        self._live_arcs.clear()
                    self._current_arc = None

                fsr_prev_for_ui = prev_frames_since_reset
                if not chain_stable:
                    prev_frames_since_reset = -1
                else:
                    prev_frames_since_reset = fsr if fsr >= 0 else prev_frames_since_reset
                prev_chain_physout = chain.physout

                # rolling-window speed (still useful as cheap smoothing against
                # the rare double-read / skipped-frame; one frame is one sample)
                pos_window.append((now, node.pos))
                while pos_window and now - pos_window[0][0] > SPEED_WINDOW_S:
                    pos_window.popleft()
                if len(pos_window) >= 2:
                    t0, p0 = pos_window[0]
                    dt = now - t0
                    speed = math.dist(node.pos, p0) / dt if dt > 0 else 0.0
                else:
                    speed = 0.0

                # scorable-cluster latch
                for i, raw in enumerate(tele.scorables):
                    if raw != SCORABLE_INVALID:
                        latch[i][0], latch[i][1] = raw, 0
                    else:
                        latch[i][1] += 1

                # Airborne edge detection with debounce. The PhysOut bit
                # flickers 0/1/0 during ledge edges and wall contacts; the
                # raw "edge" fired multiple times per real ollie and dropped
                # spurious launch/land markers on the canvas + duplicated the
                # trajectory ext on the wrong nodes. We require
                # AIR_CONFIRM_FRAMES consecutive samples of the NEW state
                # before promoting a candidate edge.
                airborne_raw = bool(node.bitflags & BIT_AIRBORNE)
                if airborne_raw == confirmed_airborne:
                    air_change_streak = 0
                else:
                    air_change_streak += 1
                # Snapshot launch pos + v0 + t on the FIRST frame where both
                # airborne AND mIsTrajValid hold -- that's when the engine has
                # published the trajectory struct (sk82_na_zd.xex @0x82ac2880
                # `lbz r10, 0x1A5(r11)` gates UpdateTrajectoryData on this
                # byte). Snapshotting earlier reads the previous arc's stale
                # v0 (which produces the "straight-down" cyan arc bug).
                # Snapshot is reset on every confirmed land, so the next
                # takeoff opens a fresh candidate slot.
                if (airborne_raw and not confirmed_airborne
                        and candidate_launch_traj is None
                        and tele.is_traj_valid):
                    candidate_launch_pos  = node.pos
                    candidate_launch_traj = (tele.traj_start_pos,
                                             tele.traj_start_vel,
                                             tele.traj_offset)
                    candidate_launch_t    = now

                just_launched = False
                just_landed   = False
                landed_pos    = None
                if air_change_streak >= AIR_CONFIRM_FRAMES:
                    if airborne_raw:
                        # Only promote launch if the engine has actually
                        # published a valid trajectory. If still no v0 by
                        # confirmation, hold the candidate and retry next
                        # frame -- can't fire a meaningful launch event yet.
                        if candidate_launch_traj is not None:
                            just_launched = True
                            confirmed_airborne = True
                            air_change_streak  = 0
                    else:
                        just_landed = True
                        landed_pos = node.pos
                        confirmed_airborne = False
                        air_change_streak  = 0
                        # Clear candidate so the next launch opens a fresh
                        # snapshot slot. Without this, the second ollie in
                        # a row would reuse the first ollie's v0.
                        candidate_launch_pos  = None
                        candidate_launch_traj = None
                        candidate_launch_t    = None

                # event derivation -- priority: trick start > trick end > flag-change.
                # Landing no longer attaches ext here; the LAUNCH node's ext is
                # patched retroactively after this node is appended (see below).
                event_type   = EVT_NONE
                ext          = None
                emit_reason  = ""
                for i in STARTED_SLOT_INDICES:
                    if latch[i][1] == 0 and latch[i][0] != SCORABLE_INVALID:
                        event_type = EVT_START_TRICK
                        ext = ExtNodeData(trick_index=latch[i][0])
                        emit_reason = f"trick start ({CLUSTER_LABELS[i]} id {latch[i][0]})"
                        break
                if event_type == EVT_NONE:
                    for i in FINISHED_SLOT_INDICES:
                        if latch[i][1] == 0 and latch[i][0] != SCORABLE_INVALID:
                            event_type = EVT_END_TRICK
                            emit_reason = f"trick end ({CLUSTER_LABELS[i]})"
                            break
                if just_landed:
                    emit_reason = emit_reason or "land"

                bf_changed = (prev_bf ^ node.bitflags)
                if event_type == EVT_NONE and bf_changed != 0 and not emit_reason:
                    bits = []
                    if bf_changed & BIT_AIRBORNE:      bits.append("airborne")
                    if bf_changed & BIT_OFFBOARD:     bits.append("off-board")
                    if bf_changed & BIT_CROUCHED:     bits.append("crouched")
                    if bf_changed & BIT_BOARD_FLIPPED: bits.append("fakie")
                    emit_reason = "transition: " + ", ".join(bits)

                # One node per captured engine frame -- no Sk2 ShouldOutputNode
                # filter. frame_count is always 1 because each emit is exactly one
                # engine frame after the last (the change-detect signature gated us
                # earlier on; if the engine didn't tick, we wouldn't be here).
                node.event_type  = event_type
                node.frame_count = 1
                node.ext         = ext
                if not emit_reason:
                    if prev_emit_node is None:
                        emit_reason = "first node"
                    elif event_type != EVT_NONE:
                        emit_reason = "event"
                    elif bf_changed:
                        emit_reason = "flag change"
                    else:
                        emit_reason = "frame"

                # Sk2 sets the PREVIOUS node's mDirection from the new node, retroactively
                # (Node::UpdateDirection in PhysOutConditioner_PathRecording::Update).
                if prev_emit_node is not None:
                    prev_emit_node.direction = (node.pos[0] - prev_emit_node.pos[0],
                                                node.pos[1] - prev_emit_node.pos[1],
                                                node.pos[2] - prev_emit_node.pos[2])
                node.direction = (0.0, 0.0, 0.0)
                with self._rec_lock:
                    is_paused = self._paused
                    if self._recording and not is_paused:
                        self._paths[-1].append(node)
                    total = sum(len(p) for p in self._paths)
                    npaths = sum(1 for p in self._paths if p)
                    cur_nodes = len(self._paths[-1])
                # When paused, don't advance prev_emit_node -- on resume the
                # _restart_pending flag will null it out anyway, and we don't
                # want the next-appended node to inherit a retroactive direction
                # from a sample we threw away.
                if not is_paused:
                    prev_emit_node = node

                # 3D canvas: live last-N positions; arcs filled on land edge
                # below from the in-flight (_current_arc) tuple.
                with self._canvas_lock:
                    self._live_xyz.append(node.pos)

                # Sk2 trajectory placement (sk82_na_zd.xex):
                #   - 0->1 airborne: snapshot trajectory params + stash launch
                #     node reference. The current `node` IS the launch frame
                #     (it just got appended above).
                #   - 1->0 airborne: retroactively patch the launch node's ext
                #     with trajectory + spin/flips (Node::AddTrajectoryData @
                #     0x8273c2d0 + Node::UpdateAirData @ 0x82723708). Promote
                #     event-type: None -> IncidentalAir, StartTrick stays.
                #     If the recording started mid-air (no launch frame seen),
                #     we silently drop the trajectory -- no node to patch.
                # Canvas arc tracking. Uses the SNAPSHOTTED candidate state
                # (taken at the first raw airborne frame), so the arc is
                # anchored to the actual takeoff position even though
                # confirmation happens AIR_CONFIRM_FRAMES later. The land
                # marker uses the current node's position so it sits on the
                # path -- not the ballistic-end of an idealised arc.
                if just_launched and candidate_launch_pos is not None:
                    self._current_arc = (candidate_launch_t,
                                         candidate_launch_pos,
                                         candidate_launch_traj[1])
                if just_landed and self._current_arc is not None:
                    launch_t, p0c, v0c = self._current_arc
                    T = max(0.05, min(4.0, now - launch_t))
                    arc_pts = []
                    for k in range(CANVAS_ARC_SAMPLES):
                        t = T * k / CANVAS_ARC_SAMPLES
                        arc_pts.append((
                            p0c[0] + v0c[0] * t,
                            p0c[1] + v0c[1] * t - 0.5 * GRAVITY_MPS2 * t * t,
                            p0c[2] + v0c[2] * t,
                        ))
                    # Snap the final sample to the ACTUAL landing position
                    # so the red marker sits on the recorded path, not in
                    # space where the ballistic solution would have landed.
                    arc_pts.append(landed_pos)
                    with self._canvas_lock:
                        self._live_arcs.append(arc_pts)
                    self._current_arc = None

                if not is_paused and self._recording:
                    if just_launched and candidate_launch_pos is not None:
                        pending_launch_node = node
                        pending_launch_traj = candidate_launch_traj
                    if just_landed and pending_launch_node is not None:
                        s2 = chain.module("Scoring2")
                        spin  = mem.i32(s2 + SC2_FIN_AIR_SPIN)
                        flips = mem.i32(s2 + SC2_FIN_AIR_FLIPS)
                        p0, v0, off = pending_launch_traj
                        ef = EXT_HAS_TRAJECTORY
                        if flips > 0:  ef |= EXT_HAS_FRONTFLIP
                        if flips < 0:  ef |= EXT_HAS_BACKFLIP
                        # Preserve trick_index if the launch was a trick-start
                        # (Sk2 UpdateTrajectoryData only touches trajectory
                        # fields; SetTrickScorable's value stays put).
                        existing_trick = (pending_launch_node.ext.trick_index
                                          if pending_launch_node.ext is not None
                                          else -1)
                        pending_launch_node.ext = ExtNodeData(
                            traj_start_pos=p0, traj_start_vel=v0,
                            traj_offset=off,
                            trick_index=existing_trick,
                            air_spin_180=spin,
                            flags=ef)
                        if pending_launch_node.event_type != EVT_START_TRICK:
                            pending_launch_node.event_type = EVT_INCIDENTAL_AIR
                        pending_launch_node = None
                        pending_launch_traj = None

                frames_since_emit = 0
                last_emit_reason = "paused" if is_paused else emit_reason

                prev_bf       = node.bitflags
                # confirmed_airborne is maintained inline by the debounce
                # state machine above; no per-frame mirror needed.

                dt_total = now - poll_t0
                fps      = frames_total / dt_total if dt_total > 0 else 0.0

                self._snap = Snapshot(
                    True,
                    f"connected  ·  {fps:.0f} fps engine  ·  every-frame",
                    node, tele, speed,
                    tuple(tuple(s) for s in latch), total,
                    poll_hz=fps, last_emit=last_emit_reason,
                    reset_active=(now - last_reset_at) < RESET_HOLD_S,
                    reset_count=reset_count,
                    fsr_now=fsr if fsr >= 0 else -1,
                    fsr_prev=fsr_prev_for_ui if fsr_prev_for_ui >= 0 else -1,
                    last_fire_fsr=last_fire_fsr,
                    last_fire_prev=last_fire_prev,
                    paths_count=npaths,
                    current_path_nodes=cur_nodes,
                )
            except pymem.exception.MemoryReadError:
                prev_emit_node = None
                pos_window.clear()
                last_sig = None
                prev_frames_since_reset = -1
                prev_chain_physout = 0
                pending_high_water = -1
                pending_stay_low = 0
                pending_launch_node = None
                pending_launch_traj = None
                confirmed_airborne = False
                air_change_streak  = 0
                candidate_launch_pos  = None
                candidate_launch_traj = None
                candidate_launch_t    = None
            except Exception:                                  # noqa: BLE001
                mem = chain = None
                self._snap = Snapshot(False, "lost rpcs3.exe — reattaching …")
                time.sleep(1.0)

    # -- GUI refresh ----------------------------------------------------------
    def _refresh(self):
        try:
            self._apply(self._snap)
            self._draw_canvas()
        except Exception:                                      # noqa: BLE001
            pass
        if not self._stop.is_set():
            self.after(REFRESH_MS, self._refresh)

    @staticmethod
    def _project_iso(p, yaw, pitch):
        """Project world-(X,Y,Z) -> screen-(sx, sy). Y is up.
        Yaw rotates around vertical (Y), pitch tilts the view down.
        Returns (sx, sy) in world units; caller scales to canvas px."""
        x, y, z = p
        ca, sa = math.cos(yaw), math.sin(yaw)
        cb, sb = math.cos(pitch), math.sin(pitch)
        # Rotate around Y first (yaw).
        xr = x * ca + z * sa
        zr = -x * sa + z * ca
        # Tilt around X (pitch). Canvas-Y goes down → negate sy.
        sx = xr
        sy = -(y * cb - zr * sb)
        return sx, sy

    def _draw_canvas(self):
        if not hasattr(self, "canvas"):
            return
        # Snapshot under lock so the poll thread can't mutate mid-draw.
        with self._canvas_lock:
            pts = list(self._live_xyz)
            arcs = [list(a) for a in self._live_arcs]
            cur = self._current_arc

        # Live in-flight arc, sampled from launch to "now" using ballistics.
        if cur is not None:
            launch_t, p0c, v0c = cur
            T = max(0.05, min(4.0, time.perf_counter() - launch_t))
            partial = []
            for k in range(CANVAS_ARC_SAMPLES + 1):
                t = T * k / CANVAS_ARC_SAMPLES
                partial.append((
                    p0c[0] + v0c[0] * t,
                    p0c[1] + v0c[1] * t - 0.5 * GRAVITY_MPS2 * t * t,
                    p0c[2] + v0c[2] * t,
                ))
            arcs.append(partial)

        c = self.canvas
        c.delete("all")

        if not pts and not arcs:
            c.create_text(CANVAS_W // 2, CANVAS_H // 2,
                          text="(waiting for first node)",
                          fill=COL_DIM, font=self.f_small)
            self.canvas_info.configure(text="—")
            return

        # Project path + arcs. Scale is FIXED (CANVAS_SCALE_PX_PER_M), so
        # one metre of world always renders as the same pixel distance —
        # the path "scrolls" through the canvas as the skater moves rather
        # than zooming in/out. Camera is anchored to the latest emitted
        # node so the head stays near the canvas centre.
        proj_pts  = [self._project_iso(p, CANVAS_YAW, CANVAS_PITCH) for p in pts]
        proj_arcs = [[self._project_iso(p, CANVAS_YAW, CANVAS_PITCH) for p in a]
                     for a in arcs]

        step  = CANVAS_GRID_STEP_M
        nx = ny = nz = CANVAS_GRID_CELLS

        # Grid is BOLTED to a fixed canvas pixel — the origin corner is
        # pinned in screen space so the frame never moves no matter where
        # the skater goes. Path points project relative to the head; the
        # head sits at its natural offset from origin (down-right at
        # +X/Z/Y=0 inside the floor square), and older path nodes scroll
        # out of frame as the skater moves.
        head_world = pts[-1] if pts else (
            arcs[-1][-1] if arcs and arcs[-1] else (0.0, 0.0, 0.0))
        half = (nx * step) * 0.5
        # Grid origin world coord = head minus half-frame XZ + 0 in Y. NO
        # floor-snap, so the grid origin moves smoothly with the head — but
        # since the camera offset is computed FROM the grid origin (below),
        # the origin still lands at exactly the same canvas pixel each
        # frame. Path renders relative to head_world via shared `scale`.
        ox_w = head_world[0] - half
        oz_w = head_world[2] - half
        oy_w = head_world[1]
        origin_w = (ox_w, oy_w, oz_w)
        x_end_w  = (ox_w + nx * step, oy_w, oz_w)
        y_end_w  = (ox_w, oy_w + ny * step, oz_w)
        z_end_w  = (ox_w, oy_w, oz_w + nz * step)

        # Canvas pixel where the grid origin is pinned. Frame extents at
        # scale 22, 10m cells, yaw -0.6, pitch 0.45:
        #   +X end: (+182 px right, +54 px down)
        #   +Y end: (    0,         -198 px up)
        #   +Z end: (-124 px left,  +79 px down)
        # Origin is pinned so the frame fits inside the canvas with margin
        # on every side AND the head — which projects ~5m * (1.3, 3.02) px
        # at scale 22 down-right of origin — lands in the upper half of
        # the visible frame.
        ORIGIN_CANVAS_X = CANVAS_PAD + 124       # leave room for -Z extent left
        ORIGIN_CANVAS_Y = CANVAS_H - CANVAS_PAD - 100   # leave room for +Z extent down
        scale = CANVAS_SCALE_PX_PER_M
        origin_sx, origin_sy = self._project_iso(
            origin_w, CANVAS_YAW, CANVAS_PITCH)
        ox = ORIGIN_CANVAS_X - origin_sx * scale
        oy = ORIGIN_CANVAS_Y - origin_sy * scale

        def to_px(sx, sy):
            return ox + sx * scale, oy + sy * scale

        def world_to_px(p):
            sx, sy = self._project_iso(p, CANVAS_YAW, CANVAS_PITCH)
            return to_px(sx, sy)

        # --- XYZ frame: single-octant L-corner (three coordinate planes
        # meeting at one origin, three axes radiating along +X +Y +Z).
        # Layout matches the standard textbook diagram: X right, Y up,
        # Z forward-left toward viewer.

        GRID_COL = "#5a5a6a"
        AXIS_COL = "#d6d6d6"

        # XY plane (back wall, at Z = oz_w): horizontal X lines + vertical Y lines.
        for j in range(0, ny + 1):
            a = world_to_px((ox_w,            oy_w + j * step, oz_w))
            b = world_to_px((ox_w + nx * step, oy_w + j * step, oz_w))
            c.create_line(a[0], a[1], b[0], b[1], fill=GRID_COL, width=1)
        for i in range(0, nx + 1):
            a = world_to_px((ox_w + i * step, oy_w,            oz_w))
            b = world_to_px((ox_w + i * step, oy_w + ny * step, oz_w))
            c.create_line(a[0], a[1], b[0], b[1], fill=GRID_COL, width=1)

        # YZ plane (side wall, at X = ox_w): Y lines + Z lines.
        for j in range(0, ny + 1):
            a = world_to_px((ox_w, oy_w + j * step, oz_w))
            b = world_to_px((ox_w, oy_w + j * step, oz_w + nz * step))
            c.create_line(a[0], a[1], b[0], b[1], fill=GRID_COL, width=1)
        for k in range(0, nz + 1):
            a = world_to_px((ox_w, oy_w,            oz_w + k * step))
            b = world_to_px((ox_w, oy_w + ny * step, oz_w + k * step))
            c.create_line(a[0], a[1], b[0], b[1], fill=GRID_COL, width=1)

        # XZ plane (floor, at Y = oy_w): X lines + Z lines.
        for k in range(0, nz + 1):
            a = world_to_px((ox_w,            oy_w, oz_w + k * step))
            b = world_to_px((ox_w + nx * step, oy_w, oz_w + k * step))
            c.create_line(a[0], a[1], b[0], b[1], fill=GRID_COL, width=1)
        for i in range(0, nx + 1):
            a = world_to_px((ox_w + i * step, oy_w, oz_w))
            b = world_to_px((ox_w + i * step, oy_w, oz_w + nz * step))
            c.create_line(a[0], a[1], b[0], b[1], fill=GRID_COL, width=1)

        # Heavy axes from origin along +X +Y +Z, with arrowheads + tip labels.
        opx = world_to_px(origin_w)
        xpx = world_to_px(x_end_w)
        ypx = world_to_px(y_end_w)
        zpx = world_to_px(z_end_w)
        for end_px, label in ((xpx, "X"), (ypx, "Y"), (zpx, "Z")):
            c.create_line(opx[0], opx[1], end_px[0], end_px[1],
                          fill=AXIS_COL, width=2,
                          arrow="last", arrowshape=(10, 12, 4))
            c.create_text(end_px[0] + 8, end_px[1] - 4, text=label,
                          fill=AXIS_COL, font=self.f_section, anchor="w")

        # Numeric tick labels at each integer step on each axis.
        for i in range(0, nx + 1):
            px = world_to_px((ox_w + i * step, oy_w, oz_w))
            c.create_text(px[0], px[1] + 10, text=f"{i}",
                          fill=COL_DIM, font=self.f_small)
        for j in range(0, ny + 1):
            px = world_to_px((ox_w, oy_w + j * step, oz_w))
            c.create_text(px[0] - 10, px[1], text=f"{j}",
                          fill=COL_DIM, font=self.f_small, anchor="e")
        for k in range(0, nz + 1):
            px = world_to_px((ox_w, oy_w, oz_w + k * step))
            c.create_text(px[0] - 8, px[1] + 6, text=f"{k}",
                          fill=COL_DIM, font=self.f_small, anchor="e")

        # Grid step readout (top-left).
        c.create_text(8, 8, text=f"1 unit = {step:.2g} m",
                      fill=COL_DIM, font=self.f_small, anchor="nw")

        # --- Path: faded older → bright newer, single polyline + dots. -------
        if len(proj_pts) >= 2:
            n = len(proj_pts)
            for i in range(1, n):
                a = to_px(*proj_pts[i - 1])
                b = to_px(*proj_pts[i])
                # Older segments dim, newer bright. Cheap linear ramp.
                age = i / n           # 0..1 (1 = newest)
                grey = int(60 + 140 * age)
                col = f"#{grey:02x}{grey:02x}{grey + 30:02x}"
                c.create_line(a[0], a[1], b[0], b[1], fill=col, width=1)

        if proj_pts:
            head = to_px(*proj_pts[-1])
            c.create_oval(head[0] - 3, head[1] - 3, head[0] + 3, head[1] + 3,
                          fill="#ffffff", outline="")

        # --- Trajectory arcs: cyan for landed, orange for in-flight. ---------
        for idx, arc in enumerate(proj_arcs):
            in_flight = (cur is not None and idx == len(proj_arcs) - 1)
            col = "#ffb347" if in_flight else "#5fd1d6"
            for i in range(1, len(arc)):
                a = to_px(*arc[i - 1])
                b = to_px(*arc[i])
                c.create_line(a[0], a[1], b[0], b[1], fill=col, width=2)
            if arc:
                p0px = to_px(*arc[0])
                pNpx = to_px(*arc[-1])
                c.create_oval(p0px[0] - 3, p0px[1] - 3,
                              p0px[0] + 3, p0px[1] + 3,
                              fill="#7fff7f", outline="")              # launch
                c.create_oval(pNpx[0] - 3, pNpx[1] - 3,
                              pNpx[0] + 3, pNpx[1] + 3,
                              fill="#ff7f7f", outline="")              # land

        # --- Legend overlay (top-right corner). Drawn last so it sits on top
        # of grid + path + arcs. Order matches "what overlaps what" so the
        # newest data (current, in-flight) is at the top of the key.
        legend = [
            ("#ffffff", "current"),
            ("#a0a0c0", "path"),
            ("#ffb347", "arc (live)"),
            ("#5fd1d6", "arc (landed)"),
            ("#7fff7f", "launch"),
            ("#ff7f7f", "land"),
        ]
        sw = 10                                      # swatch size
        line_h = 13
        text_w = 70                                  # label column width
        box_w = sw + 6 + text_w
        box_h = line_h * len(legend) + 8
        bx2 = CANVAS_W - 6
        by1 = 6
        bx1 = bx2 - box_w
        by2 = by1 + box_h
        # Translucent-looking backdrop (filled rect a touch lighter than CARD).
        c.create_rectangle(bx1, by1, bx2, by2,
                           fill="#1f1f2a", outline="#3a3a44", width=1)
        for i, (col, label) in enumerate(legend):
            row_y = by1 + 6 + i * line_h
            c.create_rectangle(bx1 + 6, row_y,
                               bx1 + 6 + sw, row_y + sw,
                               fill=col, outline="")
            c.create_text(bx1 + 6 + sw + 5, row_y + sw // 2,
                          text=label, fill="#cfcfd6",
                          font=self.f_small, anchor="w")

        # Bottom readout: world bbox extents in metres (untransformed).
        if pts:
            wx = [p[0] for p in pts]; wy = [p[1] for p in pts]; wz = [p[2] for p in pts]
            self.canvas_info.configure(
                text=f"{len(pts)} pts  ·  X {max(wx)-min(wx):.1f}m  "
                     f"Y {max(wy)-min(wy):.1f}m  Z {max(wz)-min(wz):.1f}m  "
                     f"·  arcs {len(self._live_arcs)}")
        else:
            self.canvas_info.configure(text=f"arcs only · {len(self._live_arcs)} captured")

    def _apply(self, snap):
        if snap is None:
            return
        if not snap.connected:
            self.dot.configure(text_color=COL_AMBER)
            self.status_lbl.configure(text=snap.status)
            return

        self.dot.configure(text_color=COL_GREEN)
        self.status_lbl.configure(text=snap.status)
        node, tele = snap.node, snap.tele

        self.speed_val.configure(text=f"{snap.speed:.1f}")
        self.speed_bar.set(min(snap.speed / SPEED_MAX, 1.0))

        self.state_val.configure(
            text=STATE_NAMES.get(tele.category, f"state {tele.category}"),
            text_color=STATE_COLORS.get(tele.category, COL_BRIGHT))
        self.fine_val.configure(text=f"category {tele.category}  ·  fine {tele.fine_state}")

        dx, dy, dz = tele.deck_pos
        sx, sy, sz = tele.skel_pos
        self.pos_val.configure(text=f"{dx:10.2f}{dy:11.2f}{dz:11.2f}")
        self.skel_pos_val.configure(text=f"{sx:10.2f}{sy:11.2f}{sz:11.2f}")
        self.physout_val.configure(
            text=f"PhysOut* 0x{tele.physout_ptr:08X}")

        bf = node.bitflags
        self._set_flag("airborne",  bf & BIT_AIRBORNE)
        self._set_flag("crouched",  bf & BIT_CROUCHED)
        self._set_flag("fakie",     bf & BIT_BOARD_FLIPPED)
        self._set_flag("off-board", bf & BIT_OFFBOARD)

        self.spin_val.configure(text=str(tele.air_spin))
        self.spin_bar.set(min(abs(tele.air_spin) / SPIN_MAX, 1.0))
        self.flips_val.configure(text=str(tele.air_flips))
        self.trick_val.configure(text=derive_event(snap.latch))

        for i, tile in enumerate(self.score_tiles):
            value, age = snap.latch[i]
            if value == SCORABLE_INVALID:
                tile.configure(text="—",
                               fg_color=TILE_OFF, text_color=COL_DIM)
            else:
                hot = age < 90
                tile.configure(text=str(value),
                               fg_color=COL_AMBER if hot else TILE_OFF,
                               text_color="white" if hot else COL_BRIGHT)

        self.nodes_val.configure(text=str(snap.recorded))
        self.paths_val.configure(
            text=f"{snap.paths_count} path(s)  ·  {snap.current_path_nodes} in current")
        if snap.last_emit:
            self.last_emit_lbl.configure(text=f"last emit: {snap.last_emit}")

        if snap.reset_active:
            self.reset_pill.configure(
                text=f"  ⚠  RESET DETECTED   ·   #{snap.reset_count}",
                fg_color=COL_RED, text_color="white")
        elif snap.reset_count:
            self.reset_pill.configure(
                text=f"  ●  {snap.reset_count} reset(s) since launch",
                fg_color=TILE_OFF, text_color=COL_DIM)
        else:
            self.reset_pill.configure(text="  ●  no reset detected",
                                      fg_color=TILE_OFF, text_color=COL_DIM)
        # Engine counter live + the trigger values from the most recent fire.
        last_fire = (f"last fire: {snap.last_fire_prev} → {snap.last_fire_fsr}"
                     if snap.last_fire_fsr >= 0
                     else "last fire: —")
        self.reset_diag.configure(
            text=(f"fsr = {snap.fsr_now}  (prev {snap.fsr_prev})   ·   "
                  f"{last_fire}   ·   gate: prev≥{RESET_FSR_PREV_MIN}, "
                  f"stay-low {RESET_CONFIRM_FRAMES}f"))

    def _set_flag(self, name, active):
        self.flag_tiles[name].configure(
            fg_color=COL_GREEN if active else TILE_OFF,
            text_color="white" if active else COL_DIM)

    # -- recording ------------------------------------------------------------
    def _toggle_record(self):
        with self._rec_lock:
            if self._recording:
                # STOP: hand the captured paths to the saver and clear state.
                paths, self._paths, self._recording = self._paths, [[]], False
                self._paused = False
            else:
                # RECORD: reset path buffer. Session metadata is hardcoded
                # at construction (self._meta) -- no UI for it.
                self._paths, self._recording, paths = [[]], True, None
                self._paused = False
                self._restart_pending = True       # clean first-node-at-press behaviour

        if paths is None:
            self.rec_btn.configure(text="■ STOP", fg_color=COL_RED,
                                   hover_color="#b03b3b")
            self.pause_btn.configure(text="❚❚ PAUSE", state="normal",
                                     fg_color=COL_GREEN, hover_color="#268a5f",
                                     text_color="white")
            self.save_lbl.configure(
                text=(f"recording … name_stem='{self._meta['name_stem']}'  ·  "
                      f"allowed=0x{self._meta['allowed_skaters']:016X}  ·  "
                      f"skill={self._meta['skill_level']}  ·  "
                      f"loop={self._meta['is_loop']}  ·  press STOP to save"),
                text_color=COL_RED)
        else:
            self.rec_btn.configure(text="● RECORD", fg_color=COL_GREEN,
                                   hover_color="#268a5f")
            self.pause_btn.configure(text="❚❚ PAUSE", state="disabled",
                                     fg_color=TILE_OFF, hover_color="#3a3a3a",
                                     text_color=COL_DIM)
            self._save(paths)

    def _toggle_pause(self):
        """Pause/resume node capture. Does NOT affect engine polling or respawn
        detection; only gates whether captured frames get appended to the
        current path. Resuming opens a fresh sub-path so there's no interpolation
        across the pause gap (matches the respawn-driven path-split flow)."""
        with self._rec_lock:
            if not self._recording:
                return
            self._paused = not self._paused
            if self._paused:
                # Pause: nothing to do beyond the flag. The poll loop checks
                # self._paused inside the same lock before appending.
                pass
            else:
                # Resume: close the current path (if non-empty) so the resumed
                # segment lands in its own sub-path. Force a "first node" on
                # the next emit so the new sub-path starts cleanly.
                if self._paths and self._paths[-1]:
                    self._paths.append([])
                self._restart_pending = True
            paused_now = self._paused

        if paused_now:
            self.pause_btn.configure(text="▶ RESUME", fg_color=COL_RED,
                                     hover_color="#b03b3b", text_color="white")
        else:
            self.pause_btn.configure(text="❚❚ PAUSE", fg_color=COL_GREEN,
                                     hover_color="#268a5f", text_color="white")

    def _save(self, paths):
        non_empty = [p for p in paths if p]
        if not non_empty:
            self.save_lbl.configure(text="nothing recorded", text_color=COL_DIM)
            return
        rec_dir = os.path.join(SCRIPT_DIR, "recordings")
        os.makedirs(rec_dir, exist_ok=True)
        stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
        out_path = os.path.join(rec_dir, f"aipath_{stamp}.bin")
        name_stem = self._meta["name_stem"].encode("utf-8")

        # AIPNODE3 layout -- see file header at top.
        with open(out_path, "wb") as fh:
            fh.write(AIPNODE_MAGIC)
            fh.write(struct.pack("<I", AIPNODE_VERSION))
            fh.write(struct.pack("<Q", self._meta["allowed_skaters"]))
            fh.write(struct.pack("<B", self._meta["skill_level"]))
            fh.write(struct.pack("<B", self._meta["is_loop"]))
            fh.write(b"\x00" * 6)                                  # reserved
            fh.write(struct.pack("<H", len(name_stem)))
            fh.write(name_stem)
            fh.write(struct.pack("<I", len(non_empty)))
            for nodes in non_empty:
                fh.write(struct.pack("<I", len(nodes)))
                for node in nodes:
                    fh.write(node.to_bytes())
                    if node.ext is not None:
                        fh.write(b"\x01")
                        fh.write(node.ext.to_bytes())
                    else:
                        fh.write(b"\x00")

        total_nodes = sum(len(p) for p in non_empty)
        ext_count   = sum(1 for p in non_empty for n in p if n.ext is not None)
        self.save_lbl.configure(
            text=(f"saved {len(non_empty)} path(s)  ·  {total_nodes} nodes  "
                  f"({ext_count} with ext)  →  recordings/"
                  f"{os.path.basename(out_path)}"),
            text_color=COL_GREEN)

    def _on_close(self):
        self._stop.set()
        _disable_high_res_timer()
        self.after(120, self.destroy)


def main():
    ctk.set_appearance_mode("Dark")
    ctk.set_default_color_theme("dark-blue")
    RecorderApp().mainloop()


if __name__ == "__main__":
    main()
