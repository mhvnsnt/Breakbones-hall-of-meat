"""Exercise the actual CMake configuration in a disposable source tree."""
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
FORMAT_005 = "871534f6ccadad56fed1280c1feb86eadcddb70c75e27a37e2d88ea1e29a9ed7"
RETENTION_005 = "3e63c792b44608b700774019d29cf3a849e0d61cdebbe4ed5c4536cb7758c93d"
REVISION_003 = "b6ccb7521dc31c44a1e5b564dfb0df7f024695b9fc10913ebd7d51d679c15f71"

# These names overlap the format families but do not define the cached bytes.
EXCLUDED = {
    # Runtime contacts, poses, rigid bodies, particles and shadows.
    "src/core/actor_collision.cpp", "src/core/actor_collision.h",
    "src/core/me_body.cpp", "src/core/me_body.h",
    "src/core/me_body_pairs.cpp", "src/core/me_body_pairs.h",
    "src/core/me_rigid_body.cpp", "src/core/me_rigid_body.h",
    "src/core/particle_collision.cpp", "src/core/particle_collision.h",
    "src/vita/body_shadow.cpp", "src/vita/body_shadow.h",
    # Other formats. Native retention has its own additional CMake input.
    "src/host/amr_bundle_cook.cpp", "src/host/amr_native_retention_cook.cpp",
    "src/host/amr_particle_cook.cpp", "src/host/particle_cook.cpp", "src/host/particle_cook.h",
    "tools/amr_uicook.py", "tools/cook_activation_bundles.py",
    "tools/me_cook_audio.cpp", "tools/me_cook_captions.cpp", "tools/me_cook_films.py",
    "tools/me_cook_loading_film.cpp", "tools/me_cook_menus.cpp", "tools/me_cook_particles.cpp",
    "tools/me_cook_ui.cpp", "tools/me_flare_cook.h",
    # Drivers, probes and reports. The invoked serializers are tracked separately.
    "src/host/amr_collision.cpp", "tools/bsp_judge/alc_cases.cpp",
    "tools/console/compare_console_cooks.py", "tools/cook_check/cook_check.py",
    "tools/cook_level_collision.py", "tools/cook_w1_combat_scene.py", "tools/cook_w1_spawn_scene.py",
    "tools/deploy/level_pack.py", "tools/deploy/recipes/chapter-cook.sh",
    "tools/deploy/recipes/cook.sh", "tools/deploy/trial_cook.py",
    "tools/level_collision_probe.cpp", "tools/me_run_cook.py", "tools/pc_function_bench/host_collision.cpp",
    "tools/pc_function_bench/cases_bodies.py", "tools/pc_function_bench/host_bodies.cpp",
    "tools/me_sp01_audit.cpp", "tools/pc_function_bench/sweep/host_scene.cpp",
    "tools/cook_check/sp00/compare.py", "tools/cook_check/sp00/ev.py",
    "tools/cook_check/sp00/upk.py", "tools/cook_check/sp00/vsc.py",
    "tools/user_setup/tutorial_scene.py", "tools/user_setup/package_macos.py", "tools/user_setup/audit_macos.py",
    "tools/cook_check/README.md", "tools/cook_check/known.tsv",
    *(f"tools/cook_check/known-sp0{i}.tsv" for i in range(2, 10)),
    # Callers and validators. These use the key without specifying the layout.
    "src/core/checkpoint_runtime.cpp", "src/core/scenario.cpp", "src/core/movement.cpp",
    "src/vita/me_main.cpp", "src/vita/updater/CMakeLists.txt", "tools/deploy/recipes/signed.py",
    # VTX1 upload paths and host diagnostics. The format is defined in core/texture.*.
    "src/vita/me_hud_gxm.cpp", "src/vita/render.cpp", "tools/cw_face_render.cpp",
    "tools/amr_stage_pack.py", "tools/console/driver.py", "tools/console/session.py",
    "tools/console/headless.py", "tools/console/scene_session.py",
    "tools/deploy/quick_console.py", "tools/deploy/recipes/complete.py",
    "tools/me_sp01_graph.py", "tools/scene_cull.py", "tools/vtex2png.py",
}


# Keep these roots independent of the hash list. Include extra translation units
# from the targets too (e.g. scene_batch.cpp is not a textual include).
COOKERS = {
    "amr_body_cook", "amr_meshes", "amr_native_retention_cook", "amr_scene_lod_build",
    "me_cook_assets", "me_cook_characters", "me_cook_collision", "me_cook_scene",
    "me_mirror_pack", "me_pack_container", "me_pack_textures", "me_sp01_cook",
    "me_stream_cook", "me_stream_pack", "me_strip_upk",
}

# Exact paths only. Still descend through these files to check their includes.
INCLUDE_EXCEPTIONS = {
    # Has a separate digest derived from this one (AMR_NATIVE_RETENTION_REVISION).
    "src/host/amr_native_retention_cook.cpp",
    # Character meshes, cast lists, skinning and visibility. The mixed character
    # cooker and its texture/material inputs stay in the hash for VTX1.
    "src/host/vsk_write.cpp", "src/host/vsk_write.h", "src/vita/alice_file.cpp",
    "src/vita/alice_file.h", "src/vita/me_characters.cpp", "src/vita/me_characters.h",
    "src/vita/me_skin.h", "src/vita/npc_cull.cpp", "src/vita/npc_cull.h",
    "src/vita/skin_kernel.h", "src/vita/skin_neon.h", "src/vita/skin_workers.h",
    "tools/me_cast_clip.h", "tools/me_cast_rows.h",
    # HUD, menus, profile and UI state exposed by the live world.
    "src/core/me_hud.h", "src/core/me_language.h", "src/core/me_menus.h",
    "src/core/me_popup.h", "src/core/me_save.h", "src/core/me_texts.h",
    "src/core/ui_bridge.h", "src/core/ui_runtime.h", "src/core/ui/shelf.h",
    "src/core/ui/ui.h", "src/core/ui/widget_column.h",
    # Separate audio outputs of the chapter cooker and playback.
    "src/core/audio_data.h", "src/core/audio_echo.h", "src/core/audio_limit.h",
    "src/core/audio_prefetch.h", "src/core/audio_runtime.h", "src/core/audio_stream.h",
    "src/core/me_voice.h", "src/core/scripted_sound.h", "src/core/sound_nodes.h",
    "src/core/zone_ambience.h", "third_party/stb_vorbis.c",
    # Particle simulation and its own images. Scene material extraction uses particle_source.h.
    "src/core/particle_collision.h", "src/core/particle_image.h", "src/core/particle_life.h",
    "src/core/particle_look.h", "src/core/particle_program.h", "src/core/particle_visual.h",
    # Runtime contacts, player actions, bots and navigation reached via the game state.
    "src/core/actor_collision.h", "src/core/ai_arrival.h", "src/core/clock_bomb.h",
    "src/core/crowd.h", "src/core/live_camera.h", "src/core/me_ai.h", "src/core/me_bot_motion.h",
    "src/core/me_force_field.h", "src/core/me_helicopter.h", "src/core/me_ladder.h",
    "src/core/me_native_gaps.h", "src/core/me_nav_octree.h", "src/core/me_navigation.h",
    "src/core/me_parkour.h", "src/core/me_rigid_body.h", "src/core/me_runner_vision.h",
    "src/core/me_swing.h", "src/core/me_training.h", "src/core/me_weapon_tick.h",
    "src/core/movement.h", "src/core/natives_engine.h", "src/core/natives_gfx.h",
    "src/core/natives_kynapse.h", "src/core/npc_notifies.h", "src/core/npc_projectile.h",
    "src/core/player.h", "src/core/projectile.h", "src/core/sphinx/world_service.h",
    "src/core/weapon_contact.h",
    # Other images (activation bundles, outfits, flares) and live drawing state.
    "src/core/activation_bundle.h", "src/core/alice_outfit.h", "src/core/me_flare.h",
    "src/core/character_light.h", "src/core/me_decal_marks.h",
    # Playback, transitions, checkpoint state and frame diagnostics, not offline records.
    "src/core/activation_timing.h", "src/core/arrival_timing.h", "src/core/checkpoint.h",
    "src/core/checkpoint_reflection.h", "src/core/checkpoint_store.h", "src/core/component_time.h",
    "src/core/decode_ahead.h", "src/core/departures.h", "src/core/engine_clock.h",
    "src/core/exit_step.h", "src/core/face_anim.h", "src/core/frame_timers.h",
    "src/core/host_checks.h", "src/core/me_fade.h", "src/core/native_thread.h",
    "src/core/perf.h", "src/core/pose_blocks.h", "src/core/pose_plan.h",
    "src/core/screen_film.h", "src/core/screen_ink.h", "src/core/script_profile.h",
    "src/core/step_watch.h", "src/core/test_switch.h", "src/core/thread_layout.h",
    "src/core/work_counts.h", "src/core/game.h", "src/core/streaming.h",
}

# Do not infer a link to the script, animation graph or cinematic players
# from their declarations. A textual include of any of these still counts.
RUNTIME_IMPLEMENTATIONS = {
    "src/core/vm.cpp", "src/core/animtree.cpp", "src/core/kismet.cpp",
    "src/core/matinee.cpp", "src/core/me_matinee.cpp",
}


def cooker_sources(root):
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    commands = re.findall(r"\b(add_executable|target_sources)\s*\(\s*(\w+)\s+([^)]*)\)", cmake)
    missing = COOKERS - {target for cmd, target, _ in commands if cmd == "add_executable"}
    if missing:
        raise AssertionError(f"missing cooker definitions: {sorted(missing)}")
    for _, target, args in commands:
        if target not in COOKERS:
            continue
        for name in args.split():
            if name in ("PRIVATE", "PUBLIC", "INTERFACE"):
                continue
            if not (root / name).is_file():
                raise AssertionError(f"unresolved source for {target}: {name}")
            yield name


def local_includes(root, name):
    # Check all branches, including platform-specific includes absent on the CI host.
    source = (root / name).read_text(encoding="utf-8").replace("\\\n", "")
    # Comments can also precede the # or separate it from the directive.
    source = re.sub(r'("(?:\\.|[^"\\\n])*")|//[^\n]*|/\*.*?\*/',
                    lambda match: match[1] or " ", source, flags=re.DOTALL)
    for directive in re.findall(r"^\s*#\s*include\b(.*)", source, re.MULTILINE):
        match = re.match(r'\s*(?:"([^"]+)"|<([^>]+)>)', directive)
        if not match:
            raise AssertionError(f"{name}: unsupported #include{directive}")
        quoted, system = match.groups()
        dirs = [(root / name).parent, root / "src"] if quoted else [root / "src"]
        for directory in dirs:
            path = directory / (quoted or system)
            if path.is_file():
                yield path.resolve().relative_to(root).as_posix()
                break
        else:
            if quoted == "collision_revision.h":
                yield "src/core/collision_revision.h.in"
            elif quoted:
                raise AssertionError(f"{name}: unresolved local include {quoted}")


def dependencies(root, roots):
    root = root.resolve()
    pending = list(roots)
    seen = set()
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen.add(name)
        pending.extend(local_includes(root, name))
        # Core is linked as one library. Check matching implementations too:
        # e.g. anim.h declares the decoder whose native_start is stored in ANP1.
        if name.startswith("src/core/") and name.endswith(".h") and name not in INCLUDE_EXCEPTIONS:
            impl = name[:-2] + ".cpp"
            if (root / impl).is_file() and impl not in RUNTIME_IMPLEMENTATIONS:
                pending.append(impl)
    return seen


def check_dependencies(root, hashed, sources):
    roots = set(sources)
    roots.update(name for name in hashed if name.endswith((".h", ".cpp", ".h.in")))
    required = dependencies(root, roots)
    unknown = required - hashed - INCLUDE_EXCEPTIONS
    if unknown:
        raise AssertionError(f"unclassified cooker dependencies: {sorted(unknown)}")
    if hashed & INCLUDE_EXCEPTIONS:
        raise AssertionError(f"hashed exceptions: {sorted(hashed & INCLUDE_EXCEPTIONS)}")
    return required


def candidates(root):
    family = re.compile(r"collision|body|bodies|physics|cook|(?:^|[/_])(?:alc|amb)(?:[0-9_./]|$)"
                        r"|vsc|vtx|vlp|level_pack|scene_file|texture_pack")
    # Catch new entry points even when the file has an unrelated name.
    contract = re.compile(
        rb"""["'](?:ACC1|ALC[13]|AMB1|ANP1|VSC1|VTX1|VLP[123]|VMR4|VDR1|VSL[12]|VTP1)["']|"""
        rb"AMR_COLLISION_REVISION|\b(?:body_blob_revision|body_cook_package|"
        rb"sealed_stream_core_revision|save_level_instanced|cook_level_instanced|"
        rb"save_level_cooked|save_cooked|LevelCollisionSourceHashes::append_sample)\s*\(")
    for folder in ("src", "tools"):
        for path in (root / folder).rglob("*"):
            name = path.relative_to(root).as_posix()
            if not path.is_file() or "__pycache__" in path.parts:
                continue
            if family.search(name.lower()) or contract.search(path.read_bytes()):
                yield name


def inputs(root):
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"set\(AMR_CACHE_INPUTS\s+([^)]*)\)", cmake)
    if not match:
        raise AssertionError("expected explicit AMR_CACHE_INPUTS")
    return match[1].split()


def expected(root):
    digest = hashlib.sha256()
    for name in inputs(root):
        content = hashlib.sha256((root / name).read_bytes()).hexdigest()
        digest.update(f"{name}:{content}\n".encode())
    cooker = hashlib.sha256((root / "src/host/amr_native_retention_cook.cpp").read_bytes()).hexdigest()
    if digest.hexdigest() == FORMAT_005 and cooker == RETENTION_005:
        return REVISION_003
    return digest.hexdigest()


class Revision(unittest.TestCase):
    def test_classification(self):
        hashed = inputs(ROOT)
        self.assertEqual(hashed, sorted(set(hashed)))
        self.assertFalse(EXCLUDED.intersection(hashed))
        for name in hashed:
            self.assertFalse(name.startswith(("src/vita/updater/", "src/core/ui/", "src/core/ui_",
                                              "src/core/me_hud", "src/core/me_save", "src/core/me_language",
                                              "src/core/me_menus", "src/core/me_texts")), name)
        found = set(candidates(ROOT))
        self.assertFalse(EXCLUDED - found, sorted(EXCLUDED - found))
        unknown = found - set(hashed) - EXCLUDED
        self.assertFalse(unknown, f"classify in AMR_CACHE_INPUTS or EXCLUDED: {sorted(unknown)}")

    def test_cooker_dependencies(self):
        hashed = set(inputs(ROOT))
        sources = set(cooker_sources(ROOT))
        required = check_dependencies(ROOT, hashed, sources)
        self.assertFalse(INCLUDE_EXCEPTIONS - required, sorted(INCLUDE_EXCEPTIONS - required))
        for name in ("src/vita/scene_batch.cpp", "src/core/anim.cpp", "tools/me_diffuse_material.h",
                     "src/vita/mirror_file.h", "src/vita/draw_reach.h", "tools/me_mirror_pack.cpp"):
            with self.subTest(omitted=name), self.assertRaisesRegex(AssertionError, re.escape(name)):
                check_dependencies(ROOT, hashed - {name}, sources)

    def test_transitive_include_through_exception(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "src/core/detail").mkdir(parents=True)
            (root / "writer.cpp").write_text('#include <core/me_hud.h>\n', encoding="utf-8")
            (root / "src/core/me_hud.h").write_text(
                '/*\n#include "unused.h"\n*/\n# /* local */ include "detail/table.inc"\n', encoding="utf-8")
            table = "src/core/detail/table.inc"
            (root / table).write_text('#include "../me_hud.h"\n', encoding="utf-8")
            with self.assertRaisesRegex(AssertionError, re.escape(table)):
                check_dependencies(root, {"writer.cpp"}, ["writer.cpp"])
            check_dependencies(root, {"writer.cpp", table}, ["writer.cpp"])

    def test_new_files_need_review(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            new = {"src/core/collision_new.cpp", "src/core/body/record.h",
                   "src/host/amr_body_cook2.cpp", "tools/me_cook_new.py", "tools/cookers/new/format.inc"}
            for name in new:
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            (root / "tools/new_writer.cpp").write_bytes(b"body_cook_package(...);")
            new.add("tools/new_writer.cpp")
            (root / "src/core/card_writer.cpp").write_bytes(b'write("AMB1", 4);')
            new.add("src/core/card_writer.cpp")
            self.assertEqual(set(candidates(root)) - EXCLUDED, new)

    def test_configured_revision(self):
        with tempfile.TemporaryDirectory() as work:
            src, build = Path(work) / "tree", Path(work) / "build"
            for folder in ("src", "tools", "third_party", "tests"):
                shutil.copytree(ROOT / folder, src / folder, ignore=shutil.ignore_patterns("__pycache__"))
            shutil.copyfile(ROOT / "CMakeLists.txt", src / "CMakeLists.txt")
            generator = ["-G", "Ninja"] if shutil.which("ninja") else []

            def configure():
                result = subprocess.run(["cmake", "-S", src, "-B", build, *generator], stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True)
                self.assertEqual(result.returncode, 0, result.stdout)
                header = (build / "generated/collision_revision.h").read_text(encoding="utf-8")
                revision = re.search(r'#define AMR_COLLISION_REVISION "([0-9a-f]{64})"', header)[1]
                self.assertEqual(revision, expected(src))
                retention = re.search(r'#define AMR_NATIVE_RETENTION_REVISION "([0-9a-f]{64})"', header)[1]
                cooker = hashlib.sha256((src / "src/host/amr_native_retention_cook.cpp").read_bytes()).hexdigest()
                self.assertEqual(retention, hashlib.sha256((revision + cooker).encode()).hexdigest())
                if revision == REVISION_003:
                    self.assertEqual(retention, "941b705571a75cf6ea18c42f2874db3deea586756d9347717f14280ab6e74fe0")
                return revision

            base = configure()
            stable = ["src/core/" + name for name in (
                "me_hud.cpp", "me_menus.cpp", "ui/base.cpp", "me_language.cpp", "me_save.cpp",
                "card_writer.cpp", "me_parkour.cpp", "me_hud.h", "audio_data.h", "particle_image.h")] + [
                "src/vita/updater/dialog.c", "src/host/vsk_write.h"]
            sensitive = ["src/core/" + name for name in (
                "collision.cpp", "collision_cook.cpp", "collision_instanced.cpp", "collision_solids.cpp",
                "level_collision.cpp", "async_level_loader.cpp", "body_blob.cpp", "body_blob_cook.cpp", "texture.cpp",
                "world_snapshot.cpp", "me_placement.h")] + [
                "src/host/amr_body_cook.cpp", "tools/me_cook_collision.cpp", "tools/me_sp01_cook.cpp",
                "tools/me_scene_writer.h", "src/vita/scene_file.h", "src/vita/level_pack.cpp",
                "tools/me_stream_pack.cpp", "src/vita/scene_batch.cpp", "src/core/anim.cpp",
                "tools/me_diffuse_material.h", "src/vita/mirror_file.h", "src/vita/draw_reach.h",
                "tools/me_mirror_pack.cpp", "src/core/material.cpp", "src/core/object_path_match.h",
                "src/core/package_path.h"]
            if base == REVISION_003:
                sensitive.append("src/host/amr_native_retention_cook.cpp")
            for name in stable + sensitive:
                with self.subTest(name=name):
                    path = src / name
                    original = path.read_bytes()
                    try:
                        path.write_bytes(original + b"\n")
                        self.assertEqual(configure() != base, name in sensitive, name)
                    finally:
                        path.write_bytes(original)
            self.assertEqual(configure(), base)


if __name__ == "__main__":
    unittest.main()
