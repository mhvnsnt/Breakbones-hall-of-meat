#!/usr/bin/env python3
"""One tolerant parser for the Vita console log (`ux0:data/amr/amr.log`).

Every console session between att9 and att14 grew its own copy of these
patterns and two of those copies rejected a valid run: att9 08:41 when BY
appended `; normal word on N of M row-frames (...)` to the NPC skin line, and
att11 when the GPU window lines gained `submit_to_vertex_done`.  This module
keeps all of them in one place and follows two rules:

* **a known line may grow a suffix.**  Each pattern describes the prefix that
  carries the fields; anything after it is captured as `tail` and reported as
  an `extra`, never as a failure.
* **an unknown line is reported, not fatal.**  `parse_log` returns every line
  no pattern matched in `unknown`, and the driver records the count and the
  first few in the row.  A new diagnostic line therefore never strands a slot.

`parse_log` is pure host code: no device, no sockets, no clock.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple

__all__ = ["parse_log", "parse_line", "Parsed", "Line", "RULES", "families"]


def _rule(pattern: str) -> "re.Pattern[str]":
    """Compile a prefix pattern; the rest of the line becomes the `tail` group."""
    pattern = pattern.rstrip("$")
    return re.compile("^" + pattern + r"(?P<tail>.*)$", re.M)


# Ordered: the first rule that matches a line names it.  Bulk per-frame lines
# come first so they never fall through to a structured family by accident.
RULES: List[Tuple[str, "re.Pattern[str]"]] = [
    ("bits", _rule(r"bits f(\d+) ")),
    ("pose_frame", _rule(r"pose frame (\d+) t ([\d.]+) loc \(([^)]*)\) "
                         r"vel \(([^)]*)\) speed ([\d.]+) acc \(([^)]*)\)")),
    ("render_pose", _rule(r"render pose f(\d+) pawn \(([^)]*)\) camera \(([^)]*)\) "
                          r"yaw/pitch \(([^)]*)\) fovy ([\d.]+) near/far ([\d.]+)/([\d.]+)")),
    ("anim", _rule(r"anim f(\d+) t=(\d+)ms move=(\S+) speed=([\d.]+) leaves: (.*)")),
    ("stream", _rule(r"stream f(\d+) (\S+) loaded (\d+) visible (\d+) actors (\d+)")),
    ("audio_event", _rule(r"audio f(\d+) (start|empty|stop|finish) cue=(\S+)(?: wave=(\S+))?")),

    # ---- startup banner and clocks -----------------------------------------
    ("banner", _rule(r"amr vita world")),
    ("build", _rule(r"build (.*)")),
    ("heap", _rule(r"heap (before|after_game) arena (\d+) used (\d+) free (\d+)")),
    ("heap_new", _rule(r"heap newlib_request_bytes (\d+) main_stack_bytes (\d+)")),
    ("log_path", _rule(r"log (\S+)")),
    ("memory", _rule(r"memory before user_free (\d+) cdram_free (\d+) phycont_free (\d+) rc (\d+)")),
    ("clock", _rule(r"clock (before|set|after)(?: rc)? arm (\d+) bus (\d+) gpu (\d+) "
                    r"gpu_xbar (-?\d+)")),
    ("package_list", _rule(r"package list (\d+) entries")),
    ("run_config", _rule(r"run config (\S+): ticks (\d+), dt (\S+), every (\d+), input (\S+)")),
    ("run_mode", _rule(r"run mode (\S+)")),
    ("read_window", _rule(r"package read window (\d+) B, block (\d+) B "
                          r"\((default|run\.cfg read_window)\)")),
    ("audio_port", _rule(r"audio port config: len (\d+) freq (\d+) mode (\d+) volume (\d+)/(\d+) "
                         r"rc (-?\d+)")),
    ("audio_out_open", _rule(r"audio out: port (\d+), (\d+) Hz stereo, grain (\d+) frames "
                             r"\(([\d.]+) ms\), ring (\d+) frames")),
    ("scale_cfg", _rule(r"game: render_scale ([\d.]+) from (\S+) "
                        r"\(GPU A/B only; overlay stays full size\)")),
    ("game_mode", _rule(r"game mode: (.*)")),
    ("scene", _rule(r"game scene (\S+): (\d+) vertices, (\d+) indices, (\d+) draws, "
                    r"(\d+) textures")),
    ("audit", _rule(r"render: render_audit (normal|diffuse|light|white) "
                    r"scene_cull (0|1) scene_cull_flip (0|1)")),
    ("grade_mode", _rule(r"render: grade_mode (\S+)")),
    ("scale", _rule(r"render: render scale ([\d.]+), scene target (\d+)x(\d+) "
                    r"\((\d+) B colour, (\d+) B depth\+stencil\), display (\d+)x(\d+), "
                    r"overlay at display resolution; linear upscale")),
    ("scale_display", _rule(r"render: render scale ([\d.]+), drawing straight to the "
                            r"(\d+)x(\d+) display \(no scene target, no upscale\)")),
    ("gxm_init", _rule(r"render: gxm init (\d+)x(\d+), cdram (\d+) B, user (\d+) B")),
    ("observer", _rule(r"render: GPU notification observer (enabled|disabled)")),
    ("shader", _rule(r"render: shader (\S+)\s+(\d+) B, discard (yes|no)")),
    ("uniform_blocks", _rule(r"render: default uniform blocks vertex (\d+) B, fragment (\d+) B")),
    ("textures", _rule(r"render: textures (\d+) loaded, (\d+) B (?:base )?levels, (\d+) B arena, "
                       r"(\d+) missing")),
    ("scene_chain", _rule(r"render: scene texture chain (\d+) levels, (\d+) B uploaded, "
                          r"(\d+) B base, (\d+) B containers, (\d+) base-level")),
    ("scene_mips", _rule(r"render: scene_mips (\d) \(([^)]*)\)")),
    ("probes", _rule(r"render: character probes (\S+): (\d+) samples, (\d+) occupied cells, "
                     r"cell ([\d.]+) uu, (\d+) B")),
    ("probes_none", _rule(r"render: character probes none \(([^)]*)\); characters stay unlit")),
    ("scene_upload", _rule(r"render: scene upload vertices (\d+) B, indices (\d+) B, "
                           r"draws (\d+), triangles (\d+)")),
    ("skin_start", _rule(r"game skin: (\d+) participants \(main included\), synchronous")),
    ("bisect", _rule(r"render bisect (\S+) (\S+) \(([^)]*)\)")),

    # ---- package loads and phases ------------------------------------------
    ("package", _rule(r"package (\S+)\s+file_size (\d+) load_us (\d+) v(\d+)/(\d+) "
                      r"engine (\d+) cooker (\d+) names (\d+)")),
    ("phase", _rule(r"phase (\S+)\s+([\d.]+) ms, heap arena (\d+) used (\d+) free (\d+)")),
    ("io", _rule(r"io (\S+)\s+(\d+) reads\s+([\d.]+) MB card,\s+([\d.]+) MB served\s+"
                 r"\(\s*([\d.]+)% of card\),\s+([\d.]+) ms in read\s+\(\s*([\d.]+) MB/s\),\s+"
                 r"(\d+) hits (\d+) jumps; sizes (.+)")),
    ("io_bodies", _rule(r"io bodies (\S+)\s+(\d+) prefixes\s+([\d.]+) MB of\s+([\d.]+) MB "
                        r"serial\s+\(\s*([\d.]+) B each\),\s+(\d+) whole\s+([\d.]+) MB")),
    ("instantiate_sub", _rule(r"instantiate sub: passes struct defaults ([\d.]+) / "
                              r"class defaults ([\d.]+) / level objects ([\d.]+) ms; inside: "
                              r"object setup ([\d.]+), body parse ([\d.]+), tagged list ([\d.]+), "
                              r"buffer reset ([\d.]+), deep copy ([\d.]+), "
                              r"struct defaults ([\d.]+) ms \(nested perf sums, (\d+) clock reads\)")),
    ("body_fetch", _rule(r"instantiate body: ([\d.]+) ms of body parse is the body fetch "
                         r"\(([\d.]+)% of it\), of which ([\d.]+) ms in the read calls; "
                         r"(\d+) fetches")),
    ("config", _rule(r"config (\S+): (\d+) keys, (\d+) properties applied, (\d+).*")),
    ("level_actors", _rule(r"level actors (\d+), WorldInfo (\S+)")),
    ("checkpoint_start", _rule(r"checkpoint start (\S+) (\S+) saved \(([^)]*)\) yaw (-?[\d.]+)")),
    ("checkpoint_restore", _rule(r"checkpoint restore (\S+) (\S+) saved \(([^)]*)\) yaw (-?[\d.]+)")),
    ("collision_identity", _rule(r"collision identity: (.*)")),
    ("collision", _rule(r"collision: (.*)")),
    ("collision_sub", _rule(r"collision sub: cache decode ([\d.]+) ms = open ([\d.]+) \+ "
                            r"card read ([\d.]+) \(([\d.]+) MB, ([\d.]+) MB/s\) \+ hash ([\d.]+) "
                            r"\+ alloc ([\d.]+) \+ lz4 ([\d.]+) \(([\d.]+) MB decode\) \+ "
                            r"deplane ([\d.]+) \(([\d.]+) MB\) \+ groups ([\d.]+) \+ "
                            r"verify ([\d.]+) \+ adopt ([\d.]+); identity check ([\d.]+) ms; "
                            r"fallback build ([\d.]+) ms")),
    ("seq_event", _rule(r"\s+t f(\d+) (event|out|activate) (\S+) (\S+) \[(\S+)\]")),
    ("collision_worlds", _rule(r"collision worlds: traces (\d+) triangles \(([\d.]+) MB\), "
                               r"movement (\d+) triangles \(([\d.]+) MB\), (\d+) BVH nodes")),
    ("final_frame", _rule(r"final frame (\d+) t ([\d.]+) loc \(([^)]*)\)")),
    ("startup", _rule(r"startup: ([\d.]+) ms, (\d+) steps, (\d+) actors live, "
                       r"(\d+) steps recorded")),
    ("startup_tree", _rule(r"\s+\| (.*)")),
    ("route_start", _rule(r"route (\S+): start (\S+) \(([^)]*)\) from the checkpoint")),
    ("route_stop", _rule(r"route (\S+) stop (\d+)/(\d+) (.*) at \(([^)]*)\)")),
    ("route_context", _rule(r"route (\S+) stop (\S+) (\S+): context press accepted")),

    # ---- world identity ----------------------------------------------------
    ("game_class", _rule(r"game class (\S+)")),
    ("worldinfo", _rule(r"WorldInfo.Game (\S+)")),
    ("controller", _rule(r"player controller (\S+)")),
    ("local_player", _rule(r"local player (\S+): input (\S+)")),
    ("pawn", _rule(r"pawn (\S+) \(class (\S+)\)")),
    ("pawn_speed", _rule(r"pawn ground speed ([\d.]+), accel rate ([\d.]+), "
                         r"rotation rate \(([^)]*)\), physics (\d+)")),
    ("player_start", _rule(r"player start (\S+) at (.*) location \(([^)]*)\)")),

    # ---- Alice, outfit, NPC ------------------------------------------------
    ("alice_costume", _rule(r"game alice costume (\w+): bInLondon (\d), AliceArcheTypeID (-?\d+)")),
    ("london_file", _rule(r"game alice London file: (\d+) vertices, (\d+) indices, "
                          r"(\d+) sections, (\d+) textures")),
    ("outfit_upload", _rule(r"render: outfit upload pieces (\d+), .*textures (\d+) \(\d+ B\)")),
    ("alice_outfit", _rule(r"game alice outfit: (\d+) pieces, (\d+) vertices, (\d+) triangles")),
    ("alice_upload", _rule(r"render: alice upload .*textures (\d+) \(\d+ B\), "
                           r"textured materials \d+, missing (\d+)")),
    ("alice_pose", _rule(r"game alice pose source animtree: (\S+), idles (loaded|no), "
                         r"runs (loaded|no), (\d+) vertices, (\d+) indices, (\d+) materials")),
    ("npc_manifest", _rule(r"game npc: manifest (\d+) rows \((\d+) skipped\), (\d+) meshes, "
                           r"(\d+) clips, (\d+) vertices, (\d+) triangles")),
    ("npc_upload", _rule(r"render: npc upload meshes (\d+), instances (\d+), indices (\d+) B, "
                         r"vertices (\d+) B, textures (\d+) \((\d+) B\)")),
    ("npc_bind", _rule(r"game npc: (\d+)/(\d+) actors bound at frame (\d+)")),
    ("npc_skin", _rule(r"game npc skin: (\d+) frames, skinned/frame ([\d.]+) "
                       r"\(median (\d+), min (\d+), max (\d+)\), culled/frame ([\d.]+) "
                       r"\(median (\d+), max (\d+)\), (\d+) rows, (\d+) lanes"
                       r"(?:; normal word on (\d+) of (\d+) row-frames[^;\n]*)?"
                       r"(?:; ?(.*))?")),
    ("skin_split", _rule(r"game skin split: (\d+) frames, body\+outfits ([\d.]+) "
                         r"vertices/frame, rows ([\d.]+) vertices/frame, (\d+) lanes, "
                         r"one dispatch per frame \(Alice chunks \+ whole rows on one "
                         r"least-loaded assignment\); lane spread mean ([\d.]+), "
                         r"max ([\d.]+) vertices")),

    # ---- per-frame summaries and exit --------------------------------------
    ("window", _rule(r"game frames (\d+)\.\.(\d+): tick ms ([\d.]+)/([\d.]+)/([\d.]+) "
                     r"skin ([\d.]+)/([\d.]+)/([\d.]+) submit ([\d.]+)/([\d.]+)/([\d.]+) "
                     r"gpu wait ([\d.]+)/([\d.]+)/([\d.]+) frame ([\d.]+)/([\d.]+)/([\d.]+) "
                     r"\(min/median/p99\)(?:, ([\d.]+) fps)?")),
    ("frame_summary", _rule(r"game frames (\d+) in ([\d.]+) s \(([\d.]+) fps from the median "
                            r"frame\); tick ms ([\d.]+)/([\d.]+)/([\d.]+) "
                            r"skin ([\d.]+)/([\d.]+)/([\d.]+) submit ([\d.]+)/([\d.]+)/([\d.]+) "
                            r"gpu wait ([\d.]+)/([\d.]+)/([\d.]+) frame ([\d.]+)/([\d.]+)/([\d.]+)")),
    ("gpu", _rule(r"game GPU (window|summary) frames (\d+)\.\.(\d+): display_queue_finish ms "
                  r"(-?[\d.]+)/(-?[\d.]+)/(-?[\d.]+) gxm_finish (-?[\d.]+)/(-?[\d.]+)/(-?[\d.]+) "
                  r"submit_to_vertex_done (-?[\d.]+)/(-?[\d.]+)/(-?[\d.]+) "
                  r"submit_to_fragment_done (-?[\d.]+)/(-?[\d.]+)/(-?[\d.]+)")),
    ("camera_pull", _rule(r"game camera first pull at frame (\d+): t ([\d.]+) at \(([^)]*)\) "
                          r"normal \(([^)]*)\) brush\b")),
    ("camera", _rule(r"game camera: fov (\d+) deg horizontal, offset \(([^)]*)\), "
                     r"last \(([^)]*)\) yaw (-?[\d.]+) pitch (-?[\d.]+) deg")),
    ("pawn_final", _rule(r"game (?:final pawn|pawn final) location \(([^)]*)\) "
                         r"rotation \(([^)]*)\)")),
    ("alice_result", _rule(r"game alice: pose frames animtree (\d+), van (\d+)")),
    ("player_ticks", _rule(r"player ticks (\d+), last frame axes: forward (-?[\d.]+) "
                           r"turn (-?[\d.]+) strafe (-?[\d.]+)")),
    ("ticks_summary", _rule(r"(\d+) ticks of ([\d.]+) s: ([\d.]+) ms total, "
                            r"([\d.]+) ms per tick, (\d+) steps per tick")),
    ("actors", _rule(r"actors (\d+): in a state (\d+), state code pending (\d+), "
                     r"with timers (\d+); game time ([\d.]+) s")),
    ("streaming", _rule(r"streaming (\d+) levels \((\d+) initial\), (\d+) loaded, "
                        r"(\d+) failed; (\d+) requests, (\d+) events")),
    ("script_errors", _rule(r"script error groups (\d+)")),
    ("runtime_notes", _rule(r"runtime notes (\d+)")),
    ("matinee", _rule(r"matinee: (\d+) interp\(s\), (\d+) start\(s\), (\d+) playing, "
                      r"(\d+) completed, (\d+) reversed")),
    ("route_kismet", _rule(r"route (\S+) kismet: (\d+) touch firings, "
                           r"(\d+) event activations, (\d+) op activations")),
    ("kismet_count", _rule(r"\s+(e|k)\s+(\d+) (\S+)")),
    ("route_reached", _rule(r"route (\S+): (\d+)/(\d+) stops reached")),
    ("route_actions", _rule(r"route (\S+) actions: (\d+) attempted, (\d+) accepted, "
                            r"(\d+) observed started, (\d+) synchronous events")),
    ("vm_lines", _rule(r"vm log lines (\d+)")),
    ("result", _rule(r"game result ok \(exit 0\), frames (\d+), ([\d.]+) fps, "
                     r"pose frames animtree (\d+) van (\d+)")),
    ("audio_final", _rule(r"audio out final: (.*)")),
    ("audio_cues", _rule(r"audio cues (\d+) nodes (\d+) assets (\d+); requests (\d+) "
                         r"ambient (\d+) finishes (\d+) stops (\d+) native (\d+) errors (\d+)")),
    ("mix", _rule(r"audio mix: (\d+) frames in ([\d.]+) ms \(([\d.]+) ms per tick\), "
                  r"encoded resident (\d+) B, vorbis streams (\d+)")),
    ("mix_vorbis", _rule(r"audio vorbis: refills (\d+) source frames (\d+) inline (\d+), "
                         r"decode ([\d.]+) ms cpu, voice render ([\d.]+) ms cpu")),
    ("mix_voices", _rule(r"audio mix voices: (\d+) output frames, (\d+) of them a silent "
                         r"voice's \((\d+) voice-frames, ([\d.]+)% mixed\); ima blocks (\d+)")),
    ("audio_out_final", _rule(r"audio out: opened (\d+) port (\d+) grain (\d+), "
                              r"pushed (\d+) frames, played (\d+), overruns (\d+), "
                              r"underruns (\d+), errors (\d+)")),
    ("autoexit", _rule(r"autoexit file present, exiting without START")),
    ("exit_other", _rule(r"(START pressed|tick cap reached|exiting)")),
]

COMPILED = RULES


def families() -> List[str]:
    """The names a caller may look for, in rule order."""
    return [name for name, _ in RULES]


@dataclass
class Line:
    """One parsed line: its family, the raw text and the regex match."""
    name: str
    text: str
    match: "re.Match[str]"
    tail: str = ""

    def group(self, index: int) -> str:
        return self.match.group(index)

    @property
    def extra(self) -> str:
        """The tolerated suffix after the known prefix ('' when none)."""
        return self.tail.strip(" ;")


def parse_line(text: str) -> Optional[Line]:
    for name, pattern in COMPILED:
        m = pattern.match(text)
        if m:
            return Line(name, text, m, m.group("tail") or "")
    return None


@dataclass
class Parsed:
    """Everything the driver reads out of one log, plus what it could not name."""
    text: str = ""
    records: List[Line] = field(default_factory=list)
    unknown: List[str] = field(default_factory=list)
    extras: List[Line] = field(default_factory=list)

    # -- convenience ------------------------------------------------------
    def first(self, name: str) -> Optional[Line]:
        return next((r for r in self.records if r.name == name), None)

    def all(self, name: str) -> List[Line]:
        return [r for r in self.records if r.name == name]

    def count(self, name: str) -> int:
        return sum(1 for r in self.records if r.name == name)

    def has(self, name: str) -> bool:
        return any(r.name == name for r in self.records)

    # -- structured views -------------------------------------------------
    @property
    def bit_rows(self) -> List[str]:
        return [r.text for r in self.all("bits")]

    @property
    def last_frame(self) -> Optional[int]:
        frame = None
        for r in self.records:
            if r.name == "bits":
                frame = int(r.group(1))
            elif r.name == "render_pose":
                frame = int(r.group(1))
        return frame

    @property
    def summary(self) -> Optional[dict]:
        r = self.first("frame_summary")
        if not r:
            return None
        v = [float(x) for x in r.match.groups()[:18]]
        out = {"frames": int(v[0]), "seconds": v[1], "fps": v[2]}
        for i, key in enumerate(("tick", "skin", "submit", "gpu_wait", "frame")):
            out[key + "_min"], out[key + "_median"], out[key + "_p99"] = v[3 + 3 * i:6 + 3 * i]
        return out

    @property
    def windows(self) -> List[dict]:
        out = []
        for r in self.all("window"):
            v = [float(x) for x in r.match.groups()[:18]]
            entry = {"from": int(v[0]), "to": int(v[1])}
            for i, key in enumerate(("tick", "skin", "submit", "gpu_wait", "frame")):
                entry[key + "_min"], entry[key + "_median"], entry[key + "_p99"] = \
                    v[2 + 3 * i:5 + 3 * i]
            fps = r.group(19)
            entry["fps"] = float(fps) if fps else None
            out.append(entry)
        return out

    @property
    def gpu(self) -> dict:
        out = {"windows": [], "summary": None}
        for r in self.all("gpu"):
            v = [float(x) for x in r.match.groups()[2:14]]
            entry = {"from": int(r.group(2)), "to": int(r.group(3))}
            for i, key in enumerate(("display_queue_finish", "gxm_finish",
                                     "submit_to_vertex_done", "submit_to_fragment_done")):
                entry[key + "_min"], entry[key + "_median"], entry[key + "_p99"] = \
                    v[3 * i:3 * i + 3]
            for key in ("display_queue_finish", "gxm_finish",
                        "submit_to_vertex_done", "submit_to_fragment_done"):
                series = (entry[key + "_min"], entry[key + "_median"], entry[key + "_p99"])
                entry[key + "_unavailable"] = all(x == -1.0 for x in series)
            if r.group(1) == "window":
                out["windows"].append(entry)
            else:
                out["summary"] = entry
        return out

    @property
    def shaders(self) -> Dict[str, dict]:
        return {r.group(1): {"bytes": int(r.group(2)), "discard": r.group(3) == "yes",
                             "extra": r.extra}
                for r in self.all("shader")}

    @property
    def phases(self) -> Dict[str, float]:
        return {r.group(1): float(r.group(2)) for r in self.all("phase")}

    @property
    def io(self) -> Dict[str, dict]:
        out = {}
        for r in self.all("io"):
            out[r.group(1)] = {
                "reads": int(r.group(2)), "card_mb": float(r.group(3)),
                "served_mb": float(r.group(4)), "served_pct": float(r.group(5)),
                "read_ms": float(r.group(6)), "mb_per_s": float(r.group(7)),
                "hits": int(r.group(8)), "jumps": int(r.group(9)),
                "sizes": r.group(10).strip()}
        return out

    @property
    def io_bodies(self) -> Dict[str, dict]:
        return {r.group(1): {"prefixes": int(r.group(2)), "prefix_mb": float(r.group(3)),
                             "serial_mb": float(r.group(4)), "bytes_each": float(r.group(5)),
                             "whole": int(r.group(6)), "whole_mb": float(r.group(7))}
                for r in self.all("io_bodies")}

    @property
    def npc(self) -> dict:
        out = {}
        m = self.first("npc_manifest")
        if m:
            out["manifest"] = {"rows": int(m.group(1)), "skipped": int(m.group(2)),
                               "meshes": int(m.group(3)), "clips": int(m.group(4)),
                               "vertices": int(m.group(5)), "triangles": int(m.group(6))}
        u = self.first("npc_upload")
        if u:
            out["upload"] = {"meshes": int(u.group(1)), "instances": int(u.group(2)),
                             "index_bytes": int(u.group(3)), "vertex_bytes": int(u.group(4)),
                             "textures": int(u.group(5)), "texture_bytes": int(u.group(6))}
        b = self.first("npc_bind")
        if b:
            out["bind"] = {"bound": int(b.group(1)), "of": int(b.group(2)),
                           "frame": int(b.group(3))}
        s = self.first("npc_skin")
        if s:
            out["skin"] = {"frames": int(s.group(1)), "skinned_mean": float(s.group(2)),
                           "skinned_median": int(s.group(3)), "skinned_min": int(s.group(4)),
                           "skinned_max": int(s.group(5)), "culled_mean": float(s.group(6)),
                           "culled_median": int(s.group(7)), "culled_max": int(s.group(8)),
                           "rows": int(s.group(9)), "lanes": int(s.group(10)),
                           "normal_word_on": (int(s.group(11)) if s.group(11) else None),
                           "normal_word_of": (int(s.group(12)) if s.group(12) else None),
                           "suffix": s.group(13)}
        return out

    @property
    def skin_split(self) -> Optional[dict]:
        r = self.first("skin_split")
        if not r:
            return None
        return {"frames": int(r.group(1)), "body_outfit_vertices": float(r.group(2)),
                "row_vertices": float(r.group(3)), "lanes": int(r.group(4)),
                "spread_mean": float(r.group(5)), "spread_max": float(r.group(6))}

    @property
    def audio(self) -> dict:
        out = {}
        m = self.first("mix")
        if m:
            out["mix"] = {"frames": int(m.group(1)), "total_ms": float(m.group(2)),
                          "ms_per_tick": float(m.group(3)),
                          "resident_bytes": int(m.group(4)),
                          "vorbis_streams": int(m.group(5))}
        v = self.first("mix_voices")
        if v:
            voice = int(v.group(3))
            out["voices"] = {"frames": int(v.group(1)), "silent_frames": int(v.group(2)),
                             "voice_frames": voice, "mixed_pct": float(v.group(4)),
                             "ima_blocks": int(v.group(5))}
            if voice:
                out["voices"]["silent_pct"] = round(100.0 * int(v.group(2)) / voice, 1)
        return out

    @property
    def probes(self) -> Optional[dict]:
        r = self.first("probes")
        if r:
            return {"path": r.group(1), "samples": int(r.group(2)),
                    "occupied": int(r.group(3)), "cell": float(r.group(4)),
                    "dense_bytes": int(r.group(5))}
        if self.has("probes_none"):
            return {"path": None, "reason": self.first("probes_none").group(1)}
        return None

    @property
    def audit(self) -> Optional[dict]:
        r = self.first("audit")
        if not r:
            return None
        return {"mode": r.group(1), "scene_cull": int(r.group(2)),
                "scene_cull_flip": int(r.group(3)), "line": r.text}

    @property
    def grade_mode(self) -> Optional[str]:
        r = self.first("grade_mode")
        return r.group(1) if r else None

    @property
    def scale(self) -> Optional[dict]:
        r = self.first("scale")
        if r:
            return {"scale": float(r.group(1)),
                    "target": [int(r.group(2)), int(r.group(3))],
                    "colour_bytes": int(r.group(4)),
                    "depth_stencil_bytes": int(r.group(5)),
                    "display": [int(r.group(6)), int(r.group(7))], "upscale": True}
        d = self.first("scale_display")
        if d:
            return {"scale": float(d.group(1)), "target": None, "colour_bytes": 0,
                    "depth_stencil_bytes": 0,
                    "display": [int(d.group(2)), int(d.group(3))], "upscale": False}
        return None

    @property
    def bisect(self) -> Dict[str, str]:
        return {r.group(1): r.group(2) for r in self.all("bisect")}

    @property
    def read_window(self) -> Optional[dict]:
        r = self.first("read_window")
        return ({"bytes": int(r.group(1)), "block": int(r.group(2)),
                 "source": r.group(3)} if r else None)

    @property
    def result(self) -> Optional[dict]:
        r = self.first("result")
        if not r:
            return None
        return {"frames": int(r.group(1)), "fps": float(r.group(2)),
                "pose_animtree": int(r.group(3)), "pose_van": int(r.group(4))}

    @property
    def route_stops(self) -> List[dict]:
        out = []
        for r in self.all("route_stop"):
            out.append({"route": r.group(1), "index": int(r.group(2)),
                        "of": int(r.group(3)), "what": r.group(4).strip(),
                        "position": r.group(5)})
        return out

    @property
    def scene(self) -> Optional[dict]:
        r = self.first("scene")
        if not r:
            return None
        return {"path": r.group(1), "vertices": int(r.group(2)),
                "indices": int(r.group(3)), "draws": int(r.group(4)),
                "textures": int(r.group(5))}

    @property
    def scene_upload(self) -> Optional[dict]:
        r = self.first("scene_upload")
        if not r:
            return None
        return {"vertex_bytes": int(r.group(1)), "index_bytes": int(r.group(2)),
                "draws": int(r.group(3)), "triangles": int(r.group(4))}

    @property
    def textures(self) -> Optional[dict]:
        r = self.first("textures")
        if not r:
            return None
        out = {"loaded": int(r.group(1)), "base_bytes": int(r.group(2)),
               "arena_bytes": int(r.group(3)), "missing": int(r.group(4))}
        # Since CH/CK the line ends with the filter state; a log from before the
        # level chains has no suffix and the key stays absent.
        mip = re.search(r"mip filter (\S+)", r.tail or "")
        if mip:
            out["mip_filter"] = mip.group(1)
        return out

    @property
    def scene_chain(self) -> Optional[dict]:
        """The level-chain upload: levels, bytes uploaded, base bytes, files."""
        r = self.first("scene_chain")
        if not r:
            return None
        return {"levels": int(r.group(1)), "uploaded_bytes": int(r.group(2)),
                "base_bytes": int(r.group(3)), "container_bytes": int(r.group(4)),
                "base_only": int(r.group(5)), "line": r.text}

    @property
    def scene_mips(self) -> Optional[dict]:
        """`render: scene_mips 1 (...)`: 1 is the default, 0 is the A/B."""
        r = self.first("scene_mips")
        if not r:
            return None
        return {"value": int(r.group(1)), "note": r.group(2), "line": r.text}

    @property
    def collision(self) -> Optional[dict]:
        r = self.first("collision")
        if not r:
            return None
        text = r.group(1)
        out = {"line": r.text}
        m = re.search(r"path (cooked|built|fallback)", text)
        if m:
            out["path"] = m.group(1)
        m = re.search(r"(\d+) triangles \(", text)
        if m:
            out["triangles"] = int(m.group(1))
        return out


def parse_log(text: str) -> Parsed:
    """Parse a whole log.  Never raises on an unexpected line."""
    parsed = Parsed(text=text)
    for raw in text.splitlines():
        if not raw.strip():
            continue
        line = parse_line(raw)
        if line is None:
            parsed.unknown.append(raw)
            continue
        parsed.records.append(line)
        if line.extra:
            parsed.extras.append(line)
    return parsed


def _selftest() -> None:  # pragma: no cover - convenience for `python -m`
    import sys
    for path in sys.argv[1:]:
        p = parse_log(open(path, errors="replace").read())
        print("%s: %d lines, %d unknown, %d with a tolerated suffix" %
              (path, len(p.records) + len(p.unknown), len(p.unknown), len(p.extras)))
        for line in p.unknown[:10]:
            print("  unknown:", line[:120])


if __name__ == "__main__":  # pragma: no cover
    _selftest()
