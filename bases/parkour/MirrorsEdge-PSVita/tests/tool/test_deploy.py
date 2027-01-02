#!/usr/bin/env python3
"""Release and install scripts, with a small recipe and a console in memory."""
import contextlib
import ftplib
import functools
import hashlib
import io
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "deploy"))
import accept  # noqa: E402
import card  # noqa: E402
import install  # noqa: E402
import release  # noqa: E402
from gates import opened  # noqa: E402


class FakeFtp:
    def __init__(self):
        self.files, self.folders, self.writes, self.fail_after = {}, {"ux0:/data/MirrorsEdge", "ux0:/app/X"}, [], None

    def retrlines(self, command, add):
        root = command[5:]
        if root not in self.folders:
            raise ftplib.error_perm("550")
        for f in self.folders:
            if f.rpartition("/")[0] == root:
                add(f"drwxr-xr-x 1 vita vita 0 Jan 1 2020 {f.rpartition('/')[2]}")
        for f, data in self.files.items():
            if f.rpartition("/")[0] == root:
                add(f"-rw-r--r-- 1 vita vita {len(data)} Jan 1 2020 {f.rpartition('/')[2]}")

    def retrbinary(self, command, add, blocksize):
        add(self.files[command[5:]])

    def storbinary(self, command, stream, blocksize):
        path = command[5:]
        assert path.rpartition("/")[0] in self.folders, path
        if self.fail_after is not None and len(self.writes) >= self.fail_after:
            self.files[path] = b"half"
            raise OSError("cable")
        self.writes.append(path)
        self.files[path] = stream.read()

    def close(self):
        pass

    def size(self, path):
        if path not in self.files:
            raise ftplib.error_perm("550")
        return len(self.files[path])

    def delete(self, path):
        del self.files[path]

    def mkd(self, path):
        assert path.rpartition("/")[0] in self.folders, path
        self.folders.add(path)


@functools.lru_cache(maxsize=1)
def boot_writer():
    """Exercise the actual POSIX card stream with the collectors' in-memory console."""
    tmp = tempfile.TemporaryDirectory()
    unittest.addModuleCleanup(tmp.cleanup)
    src = Path(__file__).resolve().parents[2] / "src"
    writer = Path(tmp.name) / "write"
    subprocess.run(["c++", "-std=c++17", "-pthread", "-I", src, src / "core/card_writer.cpp",
                    "-x", "c++", "-", "-o", writer], check=True, text=True, input="""
        #include "core/card_writer.h"
        int main() {
            auto* log = amr::open_boot_log("boot.log", false);
            if (!log) return 1;
            char block[16384];
            while (const auto n = std::fread(block, 1, sizeof block, stdin))
                if (std::fwrite(block, 1, n, log) != n) return 2;
            return std::fclose(log) || std::ferror(stdin);
        }
    """)
    return writer


def rotated_log(prefix, tail, segments):
    cap = 2 << 20
    repeat = prefix + f"boot continuation bytes={len(prefix)}\n".encode()
    first = prefix + b"x" * (cap - len(prefix))
    continuation = b"y" * (cap - len(repeat))
    if os.name == "nt":
        # Native Windows streams do not rotate. Exercise the same parser
        # on a pair of segments in the format emitted by the POSIX writer.
        return (first if segments == 2 else repeat + continuation), repeat + tail
    log = first + continuation * (segments - 2) + tail
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([boot_writer()], cwd=tmp, input=log, check=True)
        return (Path(tmp) / "boot.log.prev").read_bytes(), (Path(tmp) / "boot.log").read_bytes()


class BootLog(unittest.TestCase):
    def test_long_bounded_launch(self):
        prefix = (b"MEDGE0001 boot v536/43 log=bounded\nbuild receipt: 123\n"
                  b"frame probe: ux0:data/MirrorsEdge/frames/123.bin\nFlight window Office frames=1800\n")
        tail = b"z" * (700 << 10) + b"\nFlight window complete\n"
        for segments in (2, 3, 4, 10):
            previous, log = rotated_log(prefix, tail, segments)
            files = {"boot.log.prev": previous, "boot.log": log}
            card = unittest.mock.Mock(get=files.get)
            result = install.launch_log(card, 623 << 20)
            self.assertTrue(result.startswith(prefix) and result.endswith(tail))
            self.assertEqual(result.count(b"MEDGE0001 boot"), 1)
            self.assertEqual(result.count(b"frame probe:"), 1)
            self.assertNotIn(b"boot continuation", result)
            self.assertEqual(len(result), (2 << 20) + len(tail) -
                             (0 if segments == 2 else len(f"boot continuation bytes={len(prefix)}\n")))
            files["boot.log.prev"] = previous.replace(b"123.bin", b"456.bin")
            with self.assertRaisesRegex(release.Refused, "mismatched"):
                install.launch_log(card)

    def test_collection_handles_new_and_legacy_launches(self):
        header = b"MEDGE0001 boot v536/43 log=bounded\n"
        files = {"boot.log": header + b"script error: bad input\nend\n"}
        class MemoryCard:
            get = files.get

        # A large legacy log was present when the trial was armed.
        original = files["boot.log"]
        self.assertEqual(install.launch_log(MemoryCard(), 623 << 20), original)
        files["boot.log.prev"], files["boot.log"] = original[:-9], original[-9:]
        self.assertEqual(install.launch_log(MemoryCard(), 5), original)
        files["boot.log.prev"] = b"partial"
        with self.assertRaisesRegex(release.Refused, "incomplete boot log"):
            install.launch_log(MemoryCard())
        legacy = b"MEDGE0001 boot v1\nend\n"
        files["boot.log"] = original + legacy
        self.assertEqual(install.launch_log(MemoryCard(), len(original)), legacy)


class Deploy(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        repo = self.root / "repo"
        repo.mkdir()
        self.git("init", "-q")
        (repo / "source.txt").write_text("one")
        (repo / "game.json").write_text('{"programs": {}, "images": [], "gates": ["gate"]}')
        self.commit()
        # Forward slashes: the recipe runs in bash on every system.
        self.config = dict(
            repo=str(repo), game="game.json", work=(self.root / "work").as_posix(), out=(self.root / "out").as_posix(),
            build=[dict(name="build", run='cp "$SRC/source.txt" "$WORK/tool"')],
            cook=dict(tools=[(self.root / "work/tool").as_posix()],
                      run='rm -rf "$OUT"; mkdir -p "$OUT/sp/deep"; cp "$WORK/tool" "$OUT/sp/deep/a.amb"; '
                          'echo cooked >> "$WORK/cooks"'),
            pack='cp "$SRC/source.txt" "$OUT/eboot.bin"; echo x > "$OUT/list.csv"',
            gates=[dict(name="gate", run='! grep -q bad "$OUT/eboot.bin"')],
            data="ux0:/data/MirrorsEdge", app="ux0:/app/X", protect=["save"], host_only=[".csv"], chapters=[])
        self.ftp = FakeFtp()
        self.ftp.folders.add("ux0:/data/MirrorsEdge/save")
        self.ftp.files["ux0:/data/MirrorsEdge/save/profile.sav"] = b"mine"

    def git(self, *args):
        subprocess.run(["git", "-C", str(self.root / "repo"), "-c", "user.name=t", "-c", "user.email=t@t", *args],
                       check=True, capture_output=True)

    def commit(self, text=None):
        if text:
            (self.root / "repo/source.txt").write_text(text)
        self.git("add", "-A")
        self.git("commit", "-qm", "c")

    def release(self):
        with contextlib.redirect_stdout(io.StringIO()):
            return release.release(self.config, "HEAD")

    def console(self):
        console = install.Console.__new__(install.Console)
        console.config, console.ftp, console.listed = self.config, self.ftp, {}
        return console

    def install(self, **kw):
        with contextlib.redirect_stdout(io.StringIO()):
            install.install(self.console(), self.config, **kw)
            if not kw:
                install.verify(self.console(), self.config)

    def flight(self):
        checker = self.root / "repo/checker"
        checker.write_text("""#!/bin/bash
set -eu
test "$1" = --check && test "$3" = --stage && test "$4" = SP01b || exit 2
echo checked >> "$(dirname "$0")/checks"
cmp "$2" "$5/E0/scene/Escape_p.vsc"
""", encoding="utf-8")
        self.commit()
        self.config["build"][0]["run"] += (
            '; cp "$SRC/checker" "$WORK/me_stream_pack"; chmod +x "$WORK/me_stream_pack"')
        self.config["cook"]["tools"].append((self.root / "work/me_stream_pack").as_posix())
        self.config["pack"] += ('; mkdir -p "$OUT/sp01b/E0/scene"; echo a > "$OUT/sp01b/E0/scene/Escape_p.vsc"; '
                                'echo a > "$OUT/sp01b/levels.vlp"')
        self.config["chapters"] = ["sp01b"]

    def test_a_table_that_the_program_reads_is_sent_and_a_report_beside_it_is_not(self):
        self.config["host_only"] = HOST_ONLY
        self.config["pack"] += '; mkdir "$OUT/particles"; for f in looks left; do echo $f > "$OUT/particles/$f.tsv"; done'
        self.release()
        self.install()
        held = {n.removeprefix("ux0:/data/MirrorsEdge/") for n in self.ftp.files if n.endswith((".tsv", ".csv"))}
        self.assertEqual(held, {"particles/looks.tsv"})
        del self.ftp.files["ux0:/data/MirrorsEdge/particles/looks.tsv"]
        with self.assertRaisesRegex(release.Refused, "1 files differ: particles/looks.tsv"):
            install.verify(self.console(), self.config)

    def test_a_file_that_the_program_opens_and_the_install_keeps_back_stops_the_release(self):
        (self.root / "repo/src").mkdir()
        (self.root / "repo/src/app.cpp").write_text('load(ROOT "/list.csv");')
        (self.root / "repo/game.json").write_text(json.dumps(dict(
            programs={}, images=[], gates=["gate"], opens=dict(root=["ROOT"], sources=["src"], kinds=["csv"]))))
        self.commit()
        with self.assertRaisesRegex(release.Refused, "opened-not-packed"):  # the pack makes it
            self.release()
        self.config["host_only"] = []
        self.release()

    def test_a_planned_gate_that_is_not_in_the_recipe_refuses_the_receipt(self):
        (self.root / "repo/game.json").write_text('{"programs": {}, "images": [], "gates": ["gate", "other"]}')
        self.commit()
        with self.assertRaisesRegex(release.Refused, "gate-absent: 1"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())

    def test_a_game_with_a_table_of_needs_is_not_released_without_it(self):
        (self.root / "repo/game.json").write_text('{"programs": {}, "images": [], "gates": ["gate"], "needs": true}')
        self.commit()
        with self.assertRaisesRegex(release.Refused, "needs-absent"):
            self.release()

    def test_a_need_accepted_by_name_is_written_in_the_receipt_and_covers_nothing_else(self):
        """The needs of the release are a made-up verdict; what is accepted, and for which commit, is the real code."""
        def found(*items):
            verdict = release.commit_gate.Verdict()
            for item in items:
                verdict.red("native-without-rule", item, "no row gives a reason")
            return verdict

        def refused(why, *items):
            with needs(*items), self.assertRaisesRegex(release.Refused, why):
                self.release()
            self.assertFalse((self.root / "work/receipt.json").exists())

        def needs(*items):
            return unittest.mock.patch.multiple(release.needs_gate, check=lambda *a: found(*items), Data=lambda *a: None)

        head = subprocess.run(["git", "-C", self.config["repo"], "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
        entry = dict(commit=head, code="native-without-rule", item="Menu.Sound", detail="no row gives a reason",
                     reason="the menus are off", repair="me/menus", by="owner", date="2026-12-24")
        (self.root / "parent.json").write_text(json.dumps(dict(commit=head)))
        self.config["needs"] = dict(data=str(self.root), parent=head, parent_receipt=str(self.root / "parent.json"), accepted=[entry])
        with needs("Menu.Sound"):
            receipt = self.release()
        self.assertEqual(receipt["accepted_by_name"], [entry])
        self.assertEqual(json.loads((self.root / "work/receipt.json").read_text())["accepted_by_name"], receipt["accepted_by_name"])
        self.assertNotIn("Menu.Sound", json.dumps(receipt["grey"]))
        (self.root / "work/tool").unlink()
        refused("^before the build: native-without-rule: 1$", "Menu.Sound", "Menu.Focus")
        refused("^before the build: acceptance-unused: 1$")
        self.assertFalse((self.root / "work/tool").exists())
        (self.root / "repo/game.json").write_text('{"programs": {}, "images": [], "gates": ["gate", "other"]}')
        self.commit()
        refused("acceptance-other-commit: 1; native-without-rule: 1", "Menu.Sound")
        entry.update(code="gate-absent", item="other", commit=subprocess.run(
            ["git", "-C", self.config["repo"], "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip())
        refused("acceptance-unused: 1")

    def test_a_gate_that_needs_no_build_is_judged_before_it(self):
        self.config["gates"] += [dict(name="register", run="echo no entry; exit 1", early=True), dict(name="names", run="exit 1", early=True)]
        with self.assertRaisesRegex(release.Refused, "^before the build: step register .*; step names "):
            self.release()
        self.assertFalse((self.root / "work/tool").exists())
        for gate in self.config["gates"][1:]:
            gate["run"] = "true"
        self.assertEqual([g["name"] for g in self.release()["gates"]], ["register", "names", "gate"])

    def test_a_release_needs_its_game_and_declared_paths_before_it_builds(self):
        self.config["gates"][0]["run"] += "; cat /home/someone/old/list"
        with self.assertRaisesRegex(release.Refused, "path-outside /home/someone/old/list"):
            self.release()
        self.config["external"] = [dict(name="OLD", path="/home/someone/old")]
        del self.config["game"]
        with self.assertRaisesRegex(release.Refused, "no game file"):
            self.release()
        self.assertFalse((self.root / "work/tool").exists())

    def test_the_card_file_names_what_was_installed_and_a_release_that_lacks_it_is_not_built(self):
        self.config["card"] = (self.root / "card.json").as_posix()
        with self.assertRaisesRegex(release.Refused, "card-unknown"):  # nothing was installed with this file yet
            self.release()
        head = subprocess.run(["git", "-C", self.config["repo"], "rev-parse", "HEAD"], check=True, capture_output=True, text=True).stdout.strip()
        (self.root / "card.json").write_text(json.dumps({"commit": head}))
        self.release()
        (self.root / "card.json").write_text("{}")
        self.install()
        self.assertEqual(json.loads((self.root / "card.json").read_text())["commit"], head)
        self.commit("two")
        self.release()
        self.install()
        self.git("reset", "-q", "--hard", "HEAD~1")
        self.git("commit", "-q", "--allow-empty", "-m", "another way")
        with self.assertRaisesRegex(release.Refused, "lineage .*: on the card and not in this commit: c"):
            self.release()

    def test_a_switch_that_the_program_does_not_read_is_refused(self):
        self.config["switches"] = {"fast.flag": ""}
        with self.assertRaisesRegex(release.Refused, "switch-unknown fast.flag"):
            self.release()
        self.assertFalse((self.root / "work/tool").exists())
        (self.root / "repo/src").mkdir()
        (self.root / "repo/src/main.cpp").write_text('there("/fast.flag");')
        self.commit()
        self.assertEqual(self.release()["switches"], ["fast.flag"])
        self.config["cook"]["run"] += '; f=late; touch "$OUT/$f.flag"'  # a name that only the files show
        with self.assertRaisesRegex(release.Refused, "switch-unknown: 1"):
            self.release()

    def test_flight_pack_is_checked_before_receipt_and_again_before_install(self):
        self.flight()
        self.release()
        self.release()  # cached cook
        self.install()
        checks = self.root / "work/checks"
        self.assertEqual(len(checks.read_text(encoding="utf-8").splitlines()), 4)
        self.ftp.writes.clear()
        (self.root / "out/sp01b/E0/scene/Escape_p.vsc").write_bytes(b"stale")
        with self.assertRaisesRegex(release.Refused, "level pack check of sp01b failed"):
            self.install(override="without a receipt")
        self.assertEqual(self.ftp.writes, [])
        self.config["pack"] += '; echo stale > "$OUT/sp01b/levels.vlp"'
        with self.assertRaisesRegex(release.Refused, "level pack check of sp01b failed"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())

    def test_prepare_uses_the_receipted_route_and_refuses_a_failed_recook_offline(self):
        import quick
        main = self.root / "repo/src/vita/me_main.cpp"
        main.parent.mkdir(parents=True)
        main.write_text("Flight window complete", encoding="utf-8")
        self.commit()
        self.config["build"][0]["run"] += " # -DME_AUTO_PLAYER=ON"
        self.config["pack"] += (
            '; mkdir "$OUT/plain"; printf "AMB1\\002\\000\\000\\000" >"$OUT/plain/Core.amb"; '
            'printf "%064d" 0 >>"$OUT/plain/Core.amb"; '
            'printf "check Start 1\\ncheck Office 5\\ncheck Plaza 12\\n" >"$OUT/flight.route"')
        rec = self.release()
        cfg = self.root / "recipe.json"
        cfg.write_text(json.dumps(self.config), encoding="utf-8")
        args = unittest.mock.Mock(config=cfg, commit="HEAD", data=None, minutes=1, checkpoint="Office", option=[],
                                  test=["route_"])
        work = self.root / "candidate"
        work.mkdir()
        with unittest.mock.patch.object(quick, "build") as build, contextlib.redirect_stdout(io.StringIO()):
            build.side_effect = release.Refused("ALC payload changed")
            with self.assertRaisesRegex(release.Refused, "ALC payload"):
                quick.prepare(work, args)
            self.assertFalse((work / "plan.json").exists())
            build.side_effect = None
            program = release.TRIAL_MARKER + b"0"*64 + b" current=" + b"b"*64
            build.return_value = ({"AMB1": 1, "ALC": 1, "indices": 1}, "b"*64, {"eboot.bin": program})
            quick.prepare(work, args)
            self.assertEqual(build.call_args.args[1], b"0"*64)
        self.assertEqual(quick.qa.read(work / "plan.json")["base"], rec)
        self.assertEqual((work / "flight.route").read_bytes(),
                         b"window Office 60\n" + (self.root / "out/flight.route").read_bytes())
        self.assertFalse(self.ftp.writes)

    def test_trial_build_checks_the_loose_program_against_the_real_zip_path(self):
        import quick
        rev = b"a"*64
        for side in ("host", "vita"):
            folder = self.root / side / "generated"
            folder.mkdir(parents=True)
            (folder / "collision_revision.h").write_bytes(
                b'#define AMR_COLLISION_REVISION "' + rev + b'"\n#define ME_TRIAL_REVISION "' + rev + b'"\n')
        program = release.TRIAL_MARKER + rev + b" current=" + rev
        loose = self.root / "vita/eboot.bin"
        loose.write_bytes(program)
        with zipfile.ZipFile(self.root / "vita/me_vita.vpk", "w") as package:
            package.writestr("eboot.bin", program)
            package.writestr("shaders/test.gxp", b"shader")
        with unittest.mock.patch.object(quick, "run"), unittest.mock.patch.object(quick.trial_cook, "check"):
            args = (self.root, rev, self.root, self.root, ["route_"])
            self.assertEqual(quick.build(*args)[2]["shaders/test.gxp"], b"shader")
            loose.write_bytes(b"stale")
            with self.assertRaisesRegex(release.Refused, "differs"):
                quick.build(*args)

    def trial_fixture(self):
        import quick_console as quick
        rec = self.release()
        self.install()
        self.ftp.writes.clear()
        work = self.root / "trial"
        work.mkdir()
        plan = dict(base=rec, installed="a"*64, current="b"*64, checkpoint="Office", frames=1800,
                    proof={"AMB1": 2, "ALC": 1, "indices": 1}, tests=["route_"])
        app = {"eboot.bin": release.TRIAL_MARKER + b"a"*64 + b" current=" + b"b"*64}
        quick.package(work, plan, {"eboot.bin": b"one"}, app, b"window Office 60\ncheck Office 5\n")
        return quick, work, plan

    def test_trial_dry_run_and_recovery(self):
        quick, work, plan = self.trial_fixture()
        self.assertEqual(list(plan["changed"]), ["eboot.bin"])
        self.assertFalse(self.ftp.writes)
        path = "ux0:/data/MirrorsEdge/"
        self.ftp.files[path + "flight.route"] = b"old"
        before = dict(self.ftp.files)
        quick.arm(self.console(), work, plan, "base")
        self.assertFalse(any("/app/" in p for p in self.ftp.writes))
        self.assertNotIn(path + "build.receipt", self.ftp.files)
        with self.assertRaises(release.Refused):
            quick.arm(self.console(), work, plan, "trial")
        quick.restore(self.console(), work, plan)
        self.assertEqual(self.ftp.files, before)

    def test_trial_refuses_a_base_with_an_unlisted_zone(self):
        self.chapter("sp01b")
        quick, work, plan = self.trial_fixture()
        self.console().put("sp01b/E1/zone.levels", b"stale")
        before = dict(self.ftp.files)
        with self.assertRaisesRegex(release.Refused, "sp01b/E1/zone.levels"):
            quick.arm(self.console(), work, plan, "base")
        self.assertEqual(self.ftp.files, before)
        self.assertFalse((work / "active.json").exists())

    def play_trial(self, quick, work, plan, side, flags=(), values=b"", segments=0):
        """Arm, a launch of 1800 frames that ends well, collect."""
        fp = quick.frame_probe
        path = "ux0:/data/MirrorsEdge/"
        self.ftp.folders.add(path + "frames")
        quick.arm(self.console(), work, plan, side, flags)
        marker = quick.marker(plan) if side == "trial" else b""
        self.ftp.files[path + "boot.log"] = self.ftp.files.get(path + "boot.log", b"") + (
            b"MEDGE0001 boot\n" + values + marker + b"\nframe probe: ux0:data/MirrorsEdge/frames/123.bin\n"
            b"Flight window Office frames=1800\nFlight window complete\n")
        if segments:
            start = (b"MEDGE0001 boot v536/43 log=bounded\n" + values + marker +
                     b"\nframe probe: ux0:data/MirrorsEdge/frames/123.bin\nFlight window Office frames=1800\n")
            self.ftp.files[path + "boot.log.prev"], self.ftp.files[path + "boot.log"] = rotated_log(
                start, b"\nFlight window complete\n", segments)
        self.ftp.files[path + "flight.tsv"] = (
            b"checkpoint\tframe\tdeaths\tresult\nOffice\t0\t0\trunning\nChase\t1800\t1\twindow\n")
        frame = list(fp.RECORD.unpack(bytes(fp.RECORD.size)))
        probe = fp.HEADER.pack(b"MEFP", fp.VERSION, fp.RECORD.size, 1800, 0, b"Escape_p.vsc", b"Office")
        for gap in (200000, 200001, 99999):
            frame[1] = gap
            probe += fp.RECORD.pack(*frame)
        frame[1] = 100000
        self.ftp.files[path + "frames/123.bin"] = probe + fp.RECORD.pack(*frame) * 1797
        quick.collect(self.console(), work, plan, side)

    def test_trial_collects_a_long_bounded_launch(self):
        quick, work, plan = self.trial_fixture()
        self.play_trial(quick, work, plan, "base", segments=4)
        self.play_trial(quick, work, plan, "trial", segments=10)
        for side in ("base", "trial"):
            result = quick.read(work / "runs" / plan["id"] / side / "numbers.json")
            self.assertEqual(result["result"], "window")

    def test_trial_is_not_read_while_the_program_closes(self):
        quick, _, plan = self.trial_fixture()
        plan["frames"] = 2250
        self.assertEqual(quick.closing(plan, 1000, 1010), 235)
        self.assertEqual(quick.closing(plan, 1000, 1300), 0)

    def test_trial_waits_for_the_last_file_of_a_program_that_writes_it(self):
        quick, work, plan = self.trial_fixture()
        quick.write(work / "active.json", dict(side="trial", armed=1000))
        path, now, asked = "ux0:/data/MirrorsEdge/flight.done", [1000.0], []

        def connect():
            asked.append(now[0])
            return self.console()

        def wait(appears):
            now[0] = 1000.0
            asked.clear()
            self.ftp.files.pop(path, None)

            def sleep(seconds):
                now[0] += seconds
                if now[0] >= appears:
                    self.ftp.files[path] = b""
            quick.wait_closed(connect, work, plan, lambda: now[0], sleep)
            return now[0]

        self.assertEqual(wait(1e9), 1230)  # the fixed time, no question
        self.assertFalse(asked)
        (work / "trial" / "eboot.bin").write_bytes(b"flight.done")
        self.assertAlmostEqual(wait(1160), 1085 + 1800 / 27 + 10 + 15)
        self.assertEqual([round(t) for t in asked], [1152, 1162])
        with self.assertRaises(release.Refused):
            wait(1e9)

    def test_trial_collects_both_probes_and_restores_just_the_changed_app(self):
        quick, work, plan = self.trial_fixture()
        path, app = "ux0:/data/MirrorsEdge/", "ux0:/app/X/"
        self.ftp.files[path + "flight.tsv"] = b"previous"
        original = dict(self.ftp.files)
        for side in ("base", "trial"):
            self.play_trial(quick, work, plan, side)
            stats = quick.read(work / "runs" / plan["id"] / side / "numbers.json")
            self.assertAlmostEqual(stats["fps"], 1800e6 / 180200000)
            self.assertEqual((stats["freezes"], stats["deaths"]), (1, 1))
        quick.restore(self.console(), work, plan)
        self.assertEqual([p for p in self.ftp.writes if p.startswith(app)], [app + "eboot.bin"] * 2)
        self.assertEqual(original, {k: self.ftp.files[k] for k in original})
        self.assertNotIn(path + "flight.route", self.ftp.files)
        self.assertEqual(self.ftp.writes[-1], path + "build.receipt")

    def test_a_run_with_a_script_error_is_a_failure(self):
        quick, work, plan = self.trial_fixture()
        self.play_trial(quick, work, plan, "base")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.play_trial(quick, work, plan, "trial", (), b"script error: native not implemented: A.B.C\n" * 2)
        stats = quick.read(work / "runs" / plan["id"] / "trial" / "numbers.json")
        self.assertEqual(stats["result"], "script")
        self.assertEqual(stats["script_errors"], ["native not implemented: A.B.C"])
        self.assertIn("FAILED trial: script error: native not implemented: A.B.C\n", out.getvalue())
        self.assertIn("Do not count", out.getvalue())

    def test_trial_switches_leave_with_the_run_that_asked_for_them(self):
        quick, work, plan = self.trial_fixture()
        path = "ux0:/data/MirrorsEdge/"
        original = dict(self.ftp.files)
        with self.assertRaisesRegex(release.Refused, "no switches"):
            quick.arm(self.console(), work, plan, "base", ["cores"])
        self.play_trial(quick, work, plan, "base")
        self.play_trial(quick, work, plan, "trial", ["cores"], b"ME experiments: audio_low=0 cores=1\n")
        self.assertIn(path + "cores.flag", self.ftp.files)
        both = b"ME pose_chain=1\nME experiments: cores=1\n"
        self.play_trial(quick, work, plan, "trial", ["pose_chain", "cores"], both)
        self.play_trial(quick, work, plan, "trial", (), both.replace(b"=1", b"=0"))
        self.assertFalse([f for f in self.ftp.files if f.endswith(".flag")])
        with self.assertRaisesRegex(release.Refused, "another value for pose_chain"):
            self.play_trial(quick, work, plan, "trial", ["cores"], both)
        self.ftp.files[path + "boot.log"] = b""
        quick.restore(self.console(), work, plan)
        self.assertFalse([f for f in self.ftp.files if f.endswith(".flag")])
        self.assertEqual({**original, path + "boot.log": b""}, {k: self.ftp.files[k] for k in {*original, path + "boot.log"}})
        runs = {p.name for p in (work / "runs" / plan["id"]).iterdir()}
        self.assertEqual(runs, {"base", "trial", "trial+cores", "trial+cores+pose_chain", "trial+cores.2"})

    def test_trial_can_start_without_a_run_of_the_base(self):
        quick, work, plan = self.trial_fixture()
        original = dict(self.ftp.files)
        quick.arm(self.console(), work, plan, "trial", ["cores"], alone=True)
        self.assertIn(release.TRIAL_MARKER, self.ftp.files["ux0:/app/X/eboot.bin"])
        self.assertNotIn("ux0:/data/MirrorsEdge/build.receipt", self.ftp.files)
        with self.assertRaisesRegex(release.Refused, "restore the active trial"):
            quick.arm(self.console(), work, plan, "trial", alone=True)
        quick.restore(self.console(), work, plan)
        self.assertEqual(original, self.ftp.files)

    def test_trial_leaves_a_switch_that_was_already_there(self):
        quick, work, plan = self.trial_fixture()
        self.console().put("cores.flag", b"")
        self.play_trial(quick, work, plan, "base")
        with self.assertRaisesRegex(release.Refused, "already on the console"):
            quick.arm(self.console(), work, plan, "trial", ["cores"])
        quick.restore(self.console(), work, plan)
        self.assertIn("ux0:/data/MirrorsEdge/cores.flag", self.ftp.files)

    def test_trial_lost_connection_during_app_transfer_can_restore(self):
        quick, work, plan = self.trial_fixture()
        original = dict(self.ftp.files)
        quick.arm(self.console(), work, plan, "base")
        # Stop exactly at the first app upload following collection.
        state = quick.read(work / "active.json")
        state["completed"] = "base"
        quick.write(work / "active.json", state)
        self.ftp.fail_after = len(self.ftp.writes)
        with self.assertRaises(OSError):
            quick.arm(self.console(), work, plan, "trial")
        self.assertEqual(self.ftp.files["ux0:/app/X/eboot.bin"], b"half")
        self.assertNotIn("ux0:/data/MirrorsEdge/build.receipt", self.ftp.files)
        self.ftp.fail_after = None
        quick.restore(self.console(), work, plan)
        self.assertEqual(self.ftp.files, original)

    def test_trial_refuses_wrong_console_or_changed_program(self):
        quick, work, plan = self.trial_fixture()
        path = "ux0:/data/MirrorsEdge/build.receipt"
        receipt = self.ftp.files.pop(path)
        with self.assertRaises(release.Refused):
            quick.arm(self.console(), work, plan, "base")
        self.ftp.files[path] = receipt
        self.ftp.files["ux0:/data/MirrorsEdge/sp/deep/a.amb"] = b"cut short"
        with self.assertRaisesRegex(release.Refused, "base data differs"):
            quick.arm(self.console(), work, plan, "base")
        self.ftp.files["ux0:/data/MirrorsEdge/sp/deep/a.amb"] = b"one"
        (work / "trial/eboot.bin").write_bytes(b"edited")
        with self.assertRaises(release.Refused):
            quick.arm(self.console(), work, plan, "base")
        self.assertFalse(self.ftp.writes)

    def test_trial_program_can_never_receive_a_release_receipt(self):
        self.release()
        self.commit("fake SELF ME_TRIAL_ONLY_V1 trial installed=" + "a" * 64)
        with self.assertRaisesRegex(release.Refused, "trial"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())
        with self.assertRaisesRegex(release.Refused, "trial"):
            self.install(override="no escape via override")
        self.assertFalse(self.ftp.writes)

    def test_flight_checker_and_files_are_required(self):
        self.flight()
        self.release()
        self.config["host_only"].append(".vsc")
        with self.assertRaisesRegex(release.Refused, "would omit"):
            self.install()
        tool = self.root / "work/me_stream_pack"
        tool.write_bytes(b"other")
        with self.assertRaisesRegex(release.Refused, "differs from"):
            self.install()
        tool.unlink()
        with self.assertRaisesRegex(release.Refused, "cook.tools"):
            self.install(override="try without tool")
        self.assertEqual(self.ftp.writes, [])

    def test_a_checker_that_answers_in_another_encoding_is_refused_with_its_words(self):
        self.flight()
        self.release()
        words = "Il n\u2019y a pas assez de m\u00e9moire".encode("utf-16-le")
        done = subprocess.run
        def run(command, **options):
            if "--check" not in command:
                return done(command, **options)
            return done([sys.executable, "-c", f"import sys; sys.stdout.buffer.write({words!r} + b'\\xe9'); sys.exit(3)"], **options)
        with unittest.mock.patch.object(release.subprocess, "run", run):
            with self.assertRaisesRegex(release.Refused, "level pack check of sp01b failed, code 3: Il n.*y a pas assez de m"):
                self.install()
        self.assertEqual(self.ftp.writes, [])

    def test_the_pack_of_any_chapter_is_checked_with_its_own_table_and_room(self):
        self.flight()
        checker = self.root / "repo/checker"
        checker.write_text('#!/bin/bash\necho "$*" >> "$(dirname "$0")/asked"\n', encoding="utf-8")
        (self.root / "repo/game.json").write_text(json.dumps({"programs": {}, "images": [], "gates": ["gate"], "packs": {
            "sp01b": {"id": "SP01b"}, "sp02": {"id": "SP02", "free": [3, 2, 1]}}}))
        self.config["pack"] += '; mkdir -p "$OUT/sp02/E0/scene"; echo a | tee "$OUT/sp02/levels.vlp" > "$OUT/sp02/chapter.tsv"'
        self.config["chapters"].append("sp02")
        self.commit()
        self.release()
        out = self.config["out"]
        self.assertEqual(sorted((self.root / "work/asked").read_text().splitlines()), [
            f"--chapters {out}/sp02/chapter.tsv --check {out}/sp02/levels.vlp --stage SP02 {out}/sp02 --free 3 2 1 --cap 83886080",
            f"--check {out}/sp01b/levels.vlp --stage SP01b {out}/sp01b --cap 83886080"])
        self.assertEqual(install.shipped(dict.fromkeys(["sp02/chapter.tsv", "sp02/E0/scene/reach.tsv"], "1"),
                                         dict(self.config, host_only=[".tsv"])), ["sp02/chapter.tsv"])
        self.config["host_only"].append("levels.vlp")
        with self.assertRaisesRegex(release.Refused, "would omit sp0"):
            self.install()
        self.config["pack"] += '; mkdir "$OUT/sp03"; echo a > "$OUT/sp03/levels.vlp"'
        with self.assertRaisesRegex(release.Refused, "sp03/levels.vlp: the game file describes no level pack"):
            self.release()

    def test_a_package_of_one_chapter_goes_on_top_of_its_release_and_has_its_own_receipt(self):
        (self.root / "repo/chapter.json").write_text('{"on_top": true, "programs": {}, "images": [], "gates": ["gate"]}')
        self.commit()
        self.release()
        base = self.config
        self.config = dict(base, work=(self.root / "work2").as_posix(), out=(self.root / "out2").as_posix(), package="sp02",
                           game="chapter.json", base=base["work"], chapters=["sp02"], gates=[dict(name="gate", run="true")],
                           cook=dict(tools=[(self.root / "work2/tool").as_posix()],
                                     run='rm -rf "$OUT"; mkdir -p "$OUT/sp02/E0"; cp "$WORK/tool" "$OUT/sp02/E0/a.upk"'), pack="true")
        chapter = self.config
        first = self.release()
        self.assertEqual(first["base"], json.loads((self.root / "work/receipt.json").read_text())["id"])
        with self.assertRaisesRegex(release.Refused, "goes on top of"):  # the release is not on the console yet
            self.install()
        self.assertEqual(self.ftp.writes, [])
        self.config = base
        self.install()
        there = dict(self.ftp.files)
        self.config = chapter
        self.install()
        added = {k for k in self.ftp.files if self.ftp.files[k] != there.get(k)}
        self.assertEqual(added, {"ux0:/data/MirrorsEdge/" + n for n in ("sp02/E0/a.upk", "sp02.receipt", "sp02.manifest")})
        self.assertEqual({k: self.ftp.files[k] for k in there}, there)
        # The release changes: the chapter of the old one is named, and its package no longer fits.
        self.commit("two")
        self.config = base
        self.release()
        shown = io.StringIO()
        with contextlib.redirect_stdout(shown):
            install.install(self.console(), self.config)
        self.assertIn("LEFT OF ANOTHER RELEASE: sp02", shown.getvalue())
        self.assertIn("ux0:/data/MirrorsEdge/sp02/E0/a.upk", self.ftp.files)
        self.config = chapter
        with self.assertRaisesRegex(release.Refused, "goes on top of"):
            self.install()
        (self.root / "repo/tools").mkdir(exist_ok=True)  # a new tool leaves the program as it is
        (self.root / "repo/tools/new.py").write_text("1")
        self.commit("two")
        self.assertEqual(self.release()["base"], json.loads((self.root / "work/receipt.json").read_text())["id"])
        (self.root / "repo/src").mkdir(exist_ok=True)
        (self.root / "repo/src/new.cpp").write_text("1")
        self.commit("two")
        with self.assertRaisesRegex(release.Refused, "no green receipt of"):
            with contextlib.redirect_stdout(io.StringIO()):
                release.release(self.config, "HEAD")
        del self.config["base"]
        with self.assertRaisesRegex(release.Refused, "has \"package\" and \"base\""):
            self.release()

    def test_rollback_removes_unlisted_zone_files_even_with_a_matching_receipt(self):
        self.config["pack"] += ('; mkdir -p "$OUT/sp01b/E0"; echo live > "$OUT/sp01b/E0/zone.levels"; '
                                'echo index > "$OUT/sp01b/E0/alc3.sources"')
        self.config["chapters"] = ["sp01b"]
        self.release()
        self.install()
        root = "ux0:/data/MirrorsEdge/"
        self.ftp.folders.add(root + "sp01b/E1")
        for name in ("sp01b/E1/zone.levels", "sp01b/E1/alc3.sources"):
            self.ftp.files[root + name] = b"old trial"
        with self.assertRaisesRegex(release.Refused, "sp01b/E1/zone.levels"):
            install.verify(self.console(), self.config)
        stale = ["sp01b/E1/zone.levels", "sp01b/E1/alc3.sources", "sp01b/levels.vlp",
                 "sp01b/E0/stream-ahead.txt", "sp01b/E0/stream-ahead.first.txt", "sp01b/E0/stream-units.txt",
                 "sp01b/E1/scene/Escape_p.vsc", "sp01b/E1/scene/Escape_p.vsc.vsl"]
        keep = ["sp01b/E1/alc3.strict", "sp01b/E1/player.sav", "sp01b/E1/stream.flag", "sp01b/E1/notes.txt",
                "sp01b/E1/plain/data.upk", "sp01b/E1/scene/player.txt", "sp01b/levels_user.flag",
                "sp01b/Extra/zone.levels", "save/zone.levels", "player/E1/alc3.sources", "stream-ahead.txt",
                "sp01b/qa.pad", "sp01b/E1/save/zone.levels", "sp01b/E1old/zone.levels", "sp99/E1/zone.levels"]
        for name in stale + keep:
            self.console().put(name, b"old trial")
        before = dict(self.ftp.files)
        self.ftp.writes.clear()
        with self.assertRaises(release.Refused) as refused:
            install.verify(self.console(), self.config, full=True)
        with self.assertRaisesRegex(release.Refused, "sp01b/E1/alc3.sources"):
            install.adopt(self.console(), self.config)
        plan = self.plan()
        for name in stale:
            self.assertIn(name, str(refused.exception))
            self.assertIn("would remove " + name, plan)
        self.assertEqual(self.ftp.files, before)
        self.assertFalse(self.ftp.writes)
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            install.install(self.console(), self.config)
            install.verify(self.console(), self.config)
        for name in stale:
            self.assertIn("removed " + name, output.getvalue())
            del before[root + name]
        self.assertEqual(self.ftp.files, before)
        self.assertNotIn("would remove", self.plan())

    def chapter(self, *names):
        """Recipe and configuration of a release that holds these chapters."""
        for name in names:
            self.config["pack"] += f'; mkdir -p "$OUT/{name}/E0"; echo live > "$OUT/{name}/E0/zone.levels"'
        self.config["chapters"] = list(names)

    def test_a_release_leaves_the_chapters_that_it_does_not_hold(self):
        self.chapter("sp02")
        self.release()
        other = ["sp01b/levels.vlp", "sp01b/E1/zone.levels", "sp01b/E0/stream-units.txt", "sp03/levels.vlp"]
        for name in (*other, "sp02/E1/zone.levels"):
            self.console().put(name, b"other release")
        plan = self.plan()
        self.assertIn("would remove sp02/E1/zone.levels", plan)
        self.assertNotIn("would remove sp01b", plan)
        self.assertIn("left alone: sp01b, sp03", plan)
        self.install()
        self.assertNotIn("ux0:/data/MirrorsEdge/sp02/E1/zone.levels", self.ftp.files)
        for name in other:
            self.assertEqual(self.ftp.files["ux0:/data/MirrorsEdge/" + name], b"other release")

    def test_a_chapter_goes_only_when_asked_and_the_plan_prints_each_file(self):
        self.chapter("sp02")
        self.release()
        self.console().put("sp01b/levels.vlp", b"other release")
        self.config["remove_chapters"] = ["sp01b"]
        self.assertIn("would remove sp01b/levels.vlp", self.plan())
        self.install()
        self.assertNotIn("ux0:/data/MirrorsEdge/sp01b/levels.vlp", self.ftp.files)
        self.config["remove_chapters"] = ["sp02"]
        with self.assertRaisesRegex(release.Refused, "sp02 is in the release and in remove_chapters"):
            self.install()

    def test_the_configuration_names_the_chapters_that_the_release_holds(self):
        self.chapter("sp02")
        self.release()
        self.install()
        before = dict(self.ftp.files)
        for named, message in ((None, "names no chapters"), (["sp01b", "sp02"], "sp01b is named and the release holds none of it"),
                               ([], "sp02 is in the release and the configuration does not name it"), (["sp02", "save"], "unknown chapter save")):
            self.config["chapters"] = named
            with self.assertRaisesRegex(release.Refused, message):
                self.install()
        self.assertEqual(self.ftp.files, before)

    def test_cleanup_only_matches_known_zone_paths(self):
        self.release()
        self.install()
        self.config["remove_chapters"] = ["sp00", "sp01_z0", "sp01_z2", "sp01b", "sp02"]
        stale = ["sp00/collision/alc3.sources", "sp01_z0/zone2.levels", "sp01_z2/scene/Edge_Pt2.vsc",
                 "sp02/E10/alc3.receipt", "sp02/E10/plain/me-boot.id", "sp02/E10/plain/Core.amb",
                 "sp01b/E0/scene/scene.meta", "sp01b/E0/scene/textures.vtp", "sp01b/E0/scene/textures.vtp.gen",
                 "sp01b/textures/textures.gen", "sp01b/characters/cast.list", "sp01b/characters/weapon-Pkg-1.vsk",
                 "sp01b/characters/weapon-paths.list", "sp01b/characters/cop-swat.vsk", "sp01b/characters/bodies.list", "sp01b/characters/body-ch_a-sk_b.vsk",
                 "sp01b/audio/INT/audio.vap", "sp01b/audio/FRA/audio-manifest.txt"]
        for name in ("sp01b/characters/player.vsk", "sp01b/characters/weapon-Pkg-1.l1.vsk",
                     "sp01b/characters/weapon-Pkg-0.vsk", "sp01b/audio/player/audio.vap",
                     "sp01b/E1/plain/notes.txt", "sp01b/E1/scene/other.txt", "sp01b/textures/a.vtex"):
            self.console().put(name, b"keep")
        before = dict(self.ftp.files)
        for name in stale:
            self.console().put(name, b"old")
        self.install()
        self.assertEqual(self.ftp.files, before)

    def test_cleanup_must_succeed_before_receipt_and_can_resume(self):
        self.config["remove_chapters"] = ["sp01b"]
        self.release()
        self.install()
        self.console().put("sp01b/E1/zone.levels", b"old")
        delete = self.ftp.delete

        def ignore_zone(path):
            if not path.endswith("/zone.levels"):
                delete(path)
            self.assertNotIn("ux0:/data/MirrorsEdge/build.receipt", self.ftp.files)

        with unittest.mock.patch.object(self.ftp, "delete", ignore_zone):
            with self.assertRaisesRegex(release.Refused, "still present after removal: sp01b/E1/zone.levels"):
                self.install()
        self.assertNotIn("ux0:/data/MirrorsEdge/build.receipt", self.ftp.files)
        self.install()
        self.assertNotIn("ux0:/data/MirrorsEdge/sp01b/E1/zone.levels", self.ftp.files)

    def test_cleanup_refuses_protected_or_unreadable_zones_before_writing(self):
        self.config["remove_chapters"] = ["sp01b"]
        self.release()
        self.install()
        self.console().put("sp01b/E1/zone.levels", b"old")
        before = dict(self.ftp.files)
        self.config["protect"].append("sp01b/E1")
        with self.assertRaisesRegex(release.Refused, "protected folder: sp01b/E1/zone.levels"):
            self.install()
        self.config["protect"].pop()
        listing = self.ftp.retrlines

        def denied(command, add):
            if command.endswith("/sp01b/E1"):
                raise ftplib.error_perm("550")
            listing(command, add)

        with unittest.mock.patch.object(self.ftp, "retrlines", denied):
            with self.assertRaisesRegex(release.Refused, "cannot list .*sp01b/E1"):
                self.install()
        self.assertEqual(self.ftp.files, before)

    def test_install_sends_the_difference_and_leaves_the_saves(self):
        self.release()
        self.install()
        self.assertEqual(self.ftp.files["ux0:/data/MirrorsEdge/sp/deep/a.amb"], b"one")
        self.assertEqual(self.ftp.writes[-3], "ux0:/app/X/eboot.bin")
        self.assertNotIn("ux0:/data/MirrorsEdge/list.csv", self.ftp.files)
        self.assertEqual(self.ftp.files["ux0:/data/MirrorsEdge/save/profile.sav"], b"mine")
        self.ftp.writes.clear()
        self.install()
        self.assertFalse([w for w in self.ftp.writes if not w.rpartition("/")[2].startswith("build.")])

    def stage_vpk(self, app):
        with zipfile.ZipFile(self.root / "repo/me_vita.vpk", "w", zipfile.ZIP_DEFLATED) as package:
            package.writestr("shaders/", b"")
            package.writestr("sce_sys/param.sfo", b"original")
            for name, data in app.items():
                package.writestr(name, data)
        self.commit()
        self.config["host_only"].append(".vpk")
        self.config["pack"] += '; cp "$SRC/me_vita.vpk" "$OUT/"'

    def test_install_repairs_missing_and_changed_vpk_files(self):
        names = ("tex_beam_v", "tex_beam_f", "tex_beam_noise_f", "tex_add_f")
        shaders = {f"shaders/{name}.gxp": name.encode() for name in names}
        app = {"eboot.bin": b"one", "assets/sub/list.csv": b"keep", **shaders}
        self.stage_vpk(app)
        receipt = self.release()
        root = "ux0:/app/X/"
        self.ftp.files[root + "sce_sys/param.sfo"] = b"promoted"
        self.install()
        self.assertEqual({name for name in shaders if root + name in self.ftp.files}, set(shaders))
        self.assertEqual(receipt["app_files"], {
            name: dict(size=len(data), sha256=hashlib.sha256(data).hexdigest()) for name, data in app.items()})
        self.assertEqual(json.loads(self.ftp.files["ux0:/data/MirrorsEdge/build.receipt"]), receipt)
        self.assertEqual(self.ftp.writes[-3], root + "eboot.bin")
        self.assertEqual(self.ftp.files[root + "sce_sys/param.sfo"], b"promoted")
        self.assertEqual(self.ftp.files[root + "assets/sub/list.csv"], b"keep")
        self.assertNotIn("ux0:/data/MirrorsEdge/me_vita.vpk", self.ftp.files)
        for name in shaders:
            del self.ftp.files[root + name]
        self.ftp.writes.clear()
        plan = self.plan()
        self.assertIn("4 files", plan)
        for name in shaders:
            self.assertIn("app0:/" + name + ": missing", plan)
        with self.assertRaisesRegex(release.Refused, "shaders/tex_beam_v.gxp: missing"):
            install.verify(self.console(), self.config)
        with self.assertRaisesRegex(release.Refused, "shaders/tex_beam_v.gxp: missing"):
            install.adopt(self.console(), self.config)
        self.assertFalse(self.ftp.writes)
        self.install()
        self.assertEqual({path for path in self.ftp.writes if path.startswith(root)}, {root + n for n in shaders})
        changed = root + "shaders/tex_add_f.gxp"
        self.ftp.files[changed] = b"tex_add_F"
        with self.assertRaisesRegex(release.Refused, "shaders/tex_add_f.gxp: SHA-256 differs"):
            install.verify(self.console(), self.config)
        self.ftp.writes.clear()
        self.install()
        self.assertEqual([path for path in self.ftp.writes if path.startswith(root)], [changed])

    def plan(self):
        config = self.root / "config.json"
        config.write_text(json.dumps(self.config), encoding="utf-8")
        output = io.StringIO()
        with (unittest.mock.patch.object(install, "Console", return_value=self.console()),
              unittest.mock.patch.object(sys, "argv", ["install.py", str(config), "plan"]),
              contextlib.redirect_stdout(output)):
            self.assertIsNone(install.main())
        return output.getvalue()

    def test_bad_shader_readback_leaves_no_receipt_and_resumes(self):
        self.stage_vpk({"eboot.bin": b"one", "shaders/a.gxp": b"good"})
        self.release()
        store = self.ftp.storbinary
        shader = "ux0:/app/X/shaders/a.gxp"

        def corrupt(command, stream, blocksize):
            store(command, stream, blocksize)
            if command == "STOR " + shader:
                self.ftp.files[shader] = b"oops"

        with unittest.mock.patch.object(self.ftp, "storbinary", corrupt):
            with self.assertRaisesRegex(release.Refused, "shaders/a.gxp: SHA-256 differs"):
                install.install(self.console(), self.config)
        self.assertNotIn("ux0:/data/MirrorsEdge/build.receipt", self.ftp.files)
        self.ftp.writes.clear()
        self.install()
        self.assertEqual(self.ftp.files[shader], b"good")
        self.assertEqual([path for path in self.ftp.writes if path.startswith("ux0:/app/")], [shader])

    def test_old_receipt_cannot_certify_app_files(self):
        self.stage_vpk({"eboot.bin": b"one", "shaders/a.gxp": b"a"})
        old = self.release()
        self.install()
        del old["app_files"]
        old["version"] = 1
        old["id"] = release.identity(old)
        self.ftp.files["ux0:/data/MirrorsEdge/build.receipt"] = json.dumps(old).encode()
        with self.assertRaisesRegex(release.Refused, "console receipt has no app file list"):
            install.verify(self.console(), self.config)
        self.install()
        self.ftp.writes.clear()
        (self.root / "work/receipt.json").write_text(json.dumps(old), encoding="utf-8")
        with self.assertRaisesRegex(release.Refused, "no app file list: rerun release.py"):
            self.install()
        self.assertFalse(self.ftp.writes)

    def test_vpk_cannot_replace_another_executable_or_write_outside_app(self):
        self.stage_vpk({"eboot.bin": b"two"})
        with self.assertRaisesRegex(release.Refused, "eboot.bin differs"):
            self.release()
        self.stage_vpk({"eboot.bin": b"one", "../bad": b"bad"})
        with self.assertRaisesRegex(release.Refused, "unsafe"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())

    def test_a_wrong_size_is_asked_again_in_a_new_session(self):
        self.release()
        real = self.ftp.size
        self.ftp.size = lambda path: real(path) + 1

        def connect(console):
            self.ftp.size = real
        with unittest.mock.patch.object(install.Console, "connect", connect):
            self.install()
        self.ftp.size = lambda path: real(path) - 1
        with unittest.mock.patch.object(install.Console, "connect"), self.assertRaises(release.Refused):
            self.console().put("short.txt", b"data")

    def test_adopt_reads_every_file_and_sends_none(self):
        self.release()
        self.install()
        files = dict(self.ftp.files)
        for name in (install.MANIFEST, install.RECEIPT):
            del self.ftp.files["ux0:/data/MirrorsEdge/" + name]
        self.ftp.writes.clear()
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            install.adopt(self.console(), self.config)
            install.verify(self.console(), self.config, full=True)
        self.assertEqual(self.ftp.files, files)
        self.assertEqual({w.rpartition("/")[2] for w in self.ftp.writes}, {install.MANIFEST, install.RECEIPT})
        self.assertIn("2 files read back", out.getvalue())
        # The same size with other bytes: only the full read-back sees it, and adopt writes nothing.
        self.ftp.files["ux0:/data/MirrorsEdge/sp/deep/a.amb"] = b"One"
        self.ftp.writes.clear()
        with contextlib.redirect_stdout(io.StringIO()):
            install.verify(self.console(), self.config)
            for check in (lambda: install.adopt(self.console(), self.config),
                          lambda: install.verify(self.console(), self.config, full=True)):
                with self.assertRaises(release.Refused):
                    check()
        self.assertFalse(self.ftp.writes)

    def test_a_package_shared_by_zones_goes_once(self):
        files = {"sp/E2/a.upk": "1", "sp/E3/a.upk": "1", "sp/E3/b.upk": "2", "c.csv": "3"}
        self.config["once"] = ["sp/E*.upk"]
        self.assertEqual(install.shipped(files, self.config), ["sp/E2/a.upk", "sp/E3/b.upk"])
        files["sp/E3/a.upk"] = "other"
        with self.assertRaises(release.Refused):
            install.shipped(files, self.config)

    def test_a_shared_package_is_sent_where_the_loader_reads_it(self):
        self.config["once"] = ["sp0*/[EL]*.upk"]
        shipped = lambda *names: set(install.shipped(dict.fromkeys(names, "1"), self.config))
        # E9 comes before E10 for the loader, and after it as text.
        self.assertEqual(shipped("sp02/E10/plain/a.upk", "sp02/E9/plain/a.upk"), {"sp02/E9/plain/a.upk"})
        # Flight reads its other route, E1, last.
        self.assertEqual(shipped("sp01b/E1/plain/a.upk", "sp01b/E2/plain/a.upk", "sp01b/E8/plain/a.upk"), {"sp01b/E2/plain/a.upk"})
        self.assertEqual(shipped("sp01b/E0/plain/a.upk", "sp01b/E1/plain/a.upk"), {"sp01b/E0/plain/a.upk"})
        # The live sets come after all zones.
        self.assertEqual(shipped("sp02/L0/plain/a.upk", "sp02/E10/plain/a.upk"), {"sp02/E10/plain/a.upk"})
        # A chapter never reads the folders of another one.
        self.assertEqual(shipped("sp01b/E2/plain/a.upk", "sp02/E1/plain/a.upk"), {"sp01b/E2/plain/a.upk", "sp02/E1/plain/a.upk"})

    def test_the_loader_still_has_the_order_that_the_installer_knows(self):
        text = (Path(__file__).resolve().parents[2] / "src/vita/me_sp01_vita.cpp").read_text(encoding="utf-8")
        body = text[text.index("void Sp01VitaSession::prepare_chapter_content()"):]
        body = body[body.index("std::vector<size_t> order;"):body.index("std::vector<std::string> staged")]
        self.assertEqual(" ".join(body.split()), install.LOADER_ORDER)

    def test_uncommitted_edits_are_not_built(self):
        (self.root / "repo/source.txt").write_text("edited")
        self.release()
        self.assertEqual((self.root / "out/eboot.bin").read_text(), "one")

    def test_cook_key_tracks_effective_scene_options(self):
        cooks = self.root / "work/cooks"
        with unittest.mock.patch.dict(os.environ, SCENE_OPTIONS="--srgb-textures"):
            self.release()
            self.config["env"] = {"SCENE_OPTIONS": "--srgb-textures"}
            self.release()
            self.assertEqual(cooks.read_text().count("cooked"), 1)
            self.config["env"]["SCENE_OPTIONS"] = "--srgb-textures --max-diffuse 256"
            self.release()
            self.assertEqual(cooks.read_text().count("cooked"), 2)
            self.config["env"]["SCENE_OPTIONS"] = ""
            self.release()
            self.assertEqual(cooks.read_text().count("cooked"), 3)

    def test_cook_runs_again_only_when_its_tools_or_files_changed(self):
        cooks = self.root / "work/cooks"
        self.release()
        self.release()
        self.assertEqual(cooks.read_text().count("cooked"), 1)
        (self.root / "out/sp/deep/a.amb").write_text("touched")
        self.release()
        self.assertEqual(cooks.read_text().count("cooked"), 2)
        self.commit("two")
        self.release()
        self.assertEqual(cooks.read_text().count("cooked"), 3)

    def test_a_cook_tool_of_another_build_is_never_used(self):
        # Like ninja: an output that exists is up to date.
        self.config["build"][0]["run"] = '[ -f "$WORK/tool" ] || cp "$SRC/source.txt" "$WORK/tool"'
        good = self.release()["tools"]
        (self.root / "work/tool").write_text("old")
        self.assertEqual(self.release()["tools"], good)
        self.assertEqual((self.root / "out/sp/deep/a.amb").read_text(), "one")
        (self.root / "work/tool").write_text("old")
        self.config["build"][0]["run"] = "true"
        with self.assertRaisesRegex(release.Refused, "the build does not make"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())

    def test_an_executable_of_another_build_is_never_packed(self):
        self.config["makes"] = [(self.root / "work/eboot").as_posix()]
        # The recipe hides the failed compiler, and packs what it finds.
        self.config["build"][0]["run"] += '; grep -q broken "$SRC/source.txt" || cp "$SRC/source.txt" "$WORK/eboot"'
        self.config["pack"] = 'cp "$WORK/eboot" "$OUT/eboot.bin"'
        self.release()
        self.commit("broken")
        with self.assertRaisesRegex(release.Refused, "the build does not make .*eboot"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())

    def test_a_failed_step_leaves_no_receipt(self):
        self.release()
        self.commit("bad")
        with self.assertRaises(release.Refused):
            self.release()
        with self.assertRaisesRegex(release.Refused, "no receipt"):
            install.load(self.config)
        self.config["build"][0]["run"] = "false"
        self.commit("good")
        with self.assertRaises(release.Refused):
            self.release()
        with self.assertRaisesRegex(release.Refused, "no receipt"):
            install.load(self.config)

    def test_files_changed_after_the_receipt_are_refused(self):
        self.release()
        (self.root / "out/sp/deep/a.amb").write_text("other")
        with self.assertRaisesRegex(release.Refused, "not the ones"):
            self.install()
        self.assertFalse(self.ftp.writes)
        self.install(override="test of the owner")
        self.assertIn("test of the owner", self.ftp.files["ux0:/data/MirrorsEdge/build.receipt"].decode())

    def test_a_stopped_install_is_visible_and_resumes(self):
        self.release()
        self.install()
        self.commit("two")
        self.release()
        self.ftp.writes.clear()
        self.ftp.fail_after = 2
        with self.assertRaises(OSError):
            self.install()
        self.assertNotIn("ux0:/data/MirrorsEdge/build.receipt", self.ftp.files)
        with self.assertRaises(release.Refused):
            install.verify(self.console(), self.config)
        self.ftp.fail_after = None
        self.install()
        self.assertEqual(self.ftp.files["ux0:/app/X/eboot.bin"], b"two")

    def test_a_foreign_file_on_the_console_is_found(self):
        self.release()
        self.install()
        self.ftp.files["ux0:/app/X/eboot.bin"] = b"xyz"
        with self.assertRaisesRegex(release.Refused, "app0:/eboot.bin: SHA-256 differs"):
            install.verify(self.console(), self.config)

    def mounted(self):
        """A plain folder with the game, as the card of a console that never had a release of these tools."""
        root = self.root / "card"
        for name, data in {"app/X/eboot.bin": b"old", "app/X/sce_sys/param.sfo": b"PSF TITLE_ID X", "data/MirrorsEdge/save/profile.sav": b"mine",
                           "data/MirrorsEdge/flight.route": b"walk", "data/MirrorsEdge/flight.watch": b"look"}.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_bytes(data)
        self.config["pack"] += '; echo walk > "$OUT/flight.route"'
        self.release()
        return root

    def drive(self, action=None, root="card", **kw):
        said = io.StringIO()
        config = json.loads(json.dumps(self.config))
        with contextlib.redirect_stdout(said):
            (action or install.install)(install.Drive(config, str(self.root / root)), config, **kw)
        return said.getvalue()

    def test_the_card_as_a_drive_gets_the_same_install(self):
        root = self.mounted()
        said = self.drive()
        self.assertIn("1 saves copied to", said)
        copy, = (self.root / "work/saves").rglob("profile.sav")
        self.assertEqual((copy.read_bytes(), (root / "data/MirrorsEdge/save/profile.sav").read_bytes()), (b"mine", b"mine"))
        self.drive(install.verify, full=True)
        self.assertEqual((root / "app/X/eboot.bin").read_bytes(), b"one")
        self.assertEqual(sorted(p.name for p in (root / "data/MirrorsEdge").iterdir()), ["build.manifest", "build.receipt", "save", "sp"])
        # The same card over Wi-Fi: the receipt and the files are the ones of that way in.
        self.ftp.files = {"ux0:/" + p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob("*") if p.is_file()}
        self.ftp.folders = {"ux0:/" + p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_dir()}
        self.config["host_only"].append("flight.route")
        with contextlib.redirect_stdout(io.StringIO()):
            install.verify(self.console(), self.config, full=True)

    def test_a_file_that_no_manifest_names_is_read_and_not_sent_again(self):
        root = self.mounted()
        self.drive()
        self.config["pack"] += '; mkdir -p "$OUT/films"; printf same > "$OUT/films/a"; printf good > "$OUT/films/b"'
        self.commit("two")
        self.release()
        (root / "data/MirrorsEdge/films").mkdir()
        (root / "data/MirrorsEdge/films/a").write_bytes(b"same")  # left by an install of another release that was taken back
        (root / "data/MirrorsEdge/films/b").write_bytes(b"evil")
        sent, write = [], card.write
        with unittest.mock.patch.object(card, "write", lambda path, data: (sent.append(path.name), write(path, data))):
            said = self.drive()
        self.assertIn("1 files, 0 MB: already on the console and equal", said)
        self.assertIn("b", sent)
        self.assertNotIn("a", sent)
        self.drive(install.verify, full=True)
        self.assertEqual((root / "data/MirrorsEdge/films/b").read_bytes(), b"good")

    def test_the_route_on_the_card_is_never_accepted(self):
        root = self.mounted()
        self.drive()
        (root / "data/MirrorsEdge/flight.route").write_text("walk")
        with self.assertRaisesRegex(release.Refused, "the automatic player would start: flight.route"):
            self.drive(install.verify)
        self.drive()
        self.assertFalse((root / "data/MirrorsEdge/flight.route").exists())

    def test_a_drive_that_goes_away_leaves_no_receipt_and_the_install_resumes(self):
        root, write, count = self.mounted(), card.write, []
        self.drive()
        self.commit("two")
        self.release()

        def gone(path, data):
            count.append(path)
            if len(count) == 2:
                path.write_bytes(data[:1])
                raise OSError("the cable left")
            write(path, data)
        with unittest.mock.patch.object(card, "write", gone), self.assertRaisesRegex(OSError, "the cable left"):
            self.drive()
        self.assertFalse((root / "data/MirrorsEdge/build.receipt").exists())
        self.drive()
        self.drive(install.verify, full=True)
        self.assertEqual((root / "app/X/eboot.bin").read_bytes(), b"two")

    def test_a_card_that_gives_other_bytes_back_is_refused(self):
        root = self.mounted()
        with unittest.mock.patch.object(card, "pieces", lambda path: iter([b"other"])), self.assertRaisesRegex(release.Refused, "read-back differs"):
            card.write(root / "data/MirrorsEdge/x", b"mine")
        big = bytes(range(256)) * 12345 + b"end"  # more than two blocks, and no whole number of sectors
        card.write(root / "data/MirrorsEdge/x", big)
        self.assertEqual(b"".join(card.pieces(root / "data/MirrorsEdge/x")), big)
        card.write(root / "data/MirrorsEdge/x", b"")
        self.assertEqual(list(card.pieces(root / "data/MirrorsEdge/x")), [])

    def test_only_the_card_with_the_game_is_written(self):
        root = self.mounted()
        before = {p: p.read_bytes() for p in root.rglob("*") if p.is_file()}
        for name, why in (("absent", "does not hold app/X/eboot.bin"), ("work", "does not hold app/X/eboot.bin")):
            with self.assertRaisesRegex(release.Refused, why):
                self.drive(root=name)
        for name in ("C:", "c:\\", Path(self.root.anchor)):
            with self.assertRaisesRegex(release.Refused, "removable|Python of Windows|name a drive"):
                card.root_of(str(name), "app/X", "data/MirrorsEdge")
        with unittest.mock.patch.object(card.shutil, "disk_usage", lambda path: unittest.mock.Mock(free=card.MARGIN)), \
                self.assertRaisesRegex(release.Refused, "MB free on the card"):
            self.drive()
        (root / "app/X/sce_sys/param.sfo").write_bytes(b"PSF TITLE_ID Y")
        with self.assertRaisesRegex(release.Refused, "is not the app X"):
            self.drive()
        (root / "app/X/sce_sys/param.sfo").write_bytes(b"PSF TITLE_ID X")
        self.assertEqual({p: p.read_bytes() for p in root.rglob("*") if p.is_file()}, before)

    @unittest.skipUnless(card.WINDOWS, "asks Windows for its disks")
    def test_the_disk_of_the_pc_is_never_the_usb_device_to_eject(self):
        letter = os.environ["SystemDrive"][0]
        self.assertIsNotNone(card.disk_number(card.kernel(), f"\\\\.\\{letter}:"))
        self.assertIsNone(card.usb_device(card.kernel(), letter))

    def test_a_drive_in_use_for_a_moment_is_asked_again(self):
        for refusals, said in ((3, "USB device of the drive was not found"), (99, "a program still uses the drive")):
            k = unittest.mock.Mock()
            k.DeviceIoControl.side_effect = [0] * refusals + [1]
            with unittest.mock.patch.multiple(card, kernel=lambda: k, opened=lambda *a: 1, usb_device=lambda *a: None), \
                    unittest.mock.patch.object(card.time, "sleep"):
                self.assertIn(said, card.eject("X"))
            self.assertEqual(k.DeviceIoControl.call_count, min(refusals + 1, 30))
            k.CloseHandle.assert_called_once()

    def play(self, folder, build, **fps):
        logs = self.root / folder
        logs.mkdir(exist_ok=True)
        self.config["log_only"] = ["roof", "plaza"]
        self.card(logs)
        for route, speed in fps.items():
            (logs / (route.replace("_", "~") + ".log")).write_text(
                f"build receipt: {build}\nscene frames 900 in 30 s, frame ms p99 40.0 max 50, {speed} fps\n")
        return logs

    def card(self, runs):
        receipt = json.loads((self.root / "work/receipt.json").read_text())
        (runs / "card.json").write_text(json.dumps(dict(receipt=receipt["id"], manifest_sha256=receipt["manifest_sha256"])))

    ROUTE = b"check Start 5\nrun 1 2 3 60 4\n"
    NO_LIST = "no expected.tsv: the films that a run must skip or watch are not judged"

    def fly(self, folder, build, tick=20., colour=60., route=ROUTE, material=0, events="", card=True, name="flight",
            first="ff", device="on"):
        """One run of a route on the console, as it is collected."""
        run = self.root / folder / name
        run.mkdir(parents=True, exist_ok=True)
        if card:
            self.card(run.parent)
        frames = [struct.pack("<Q16I3fI2HI", 0, 33333, int(tick * 1000), *[0] * 14, 0, 0, 0, 0, 500, 0, 0)] * 400
        (run / "frames.bin").write_bytes(struct.pack("<4sIIII64s44s", b"MEFP", 1, len(frames[0]), 400, 0, b"E", b"") + b"".join(frames))
        (run / "flight.tsv").write_text("frame\tzone\tcheckpoint\tresult\n0\t0\tStart\trunning\n399\t0\tStart\tpass\n")
        (run / "film.json").write_text(json.dumps(dict(
            record=hashlib.sha256((run / "frames.bin").read_bytes()).hexdigest(),
            places={f"{i},0,0": [colour, 8., 120.] for i in range(50)})))
        (run / "boot.log").write_text(
            f"build receipt: {build}\nroute file: sha256={hashlib.sha256(route).hexdigest()} bytes={len(route)}\n"
            f"scene_materials zone=E0 frames=400 draws=9000 no_material={material} no_texture=0 first=-\n"
            f"device record: {device}\ndevice part=1 chapter=C1 from=Start\n{events}"
            f"device f=1 ev=- id=- quad=- grid={first * 432} nomat=0 ms=33\n"
            f"device f=30 ev=- id=- quad=- grid={'50' * 432} nomat=0 ms=1000\ndevice lost=0 longest_read_us=9\n"
            "scene frames 400 in 13 s, frame ms p99 40.0 max 50, 30.0 fps\n")
        return run.parent

    def accept(self, logs, first=None):
        with contextlib.redirect_stdout(io.StringIO()):
            return accept.accept(self.config, logs, first)

    def test_a_slower_build_is_not_accepted(self):
        self.config["accepted"] = (self.root / "accepted").as_posix()
        one = self.release()["id"]
        logs = self.play("one", one, roof=30, plaza=29)
        with self.assertRaisesRegex(release.Refused, "--first"):
            self.accept(logs)
        self.accept(logs, "first build with a receipt")
        self.commit("two")
        two = self.release()["id"]
        with self.assertRaisesRegex(release.Refused, "not a log of release"):
            self.accept(logs)
        with self.assertRaisesRegex(release.Refused, "plaza: route not played"):
            self.accept(self.play("short", two, roof=30))
        with self.assertRaisesRegex(release.Refused, "roof: fps 30 -> 28"):
            self.accept(self.play("slow", two, roof=28, plaza=29))
        # One bad pass of three is noise. The refused builds did not replace the reference.
        done = self.accept(self.play("good", two, roof=30, roof_2=25, roof_3=30, plaza=29))
        self.assertEqual(done["reference"], one)
        self.assertEqual((self.root / "accepted/current").read_text(), two)

    def test_an_actor_that_is_not_drawn_is_never_accepted(self):
        self.config["accepted"] = (self.root / "accepted").as_posix()
        logs = self.play("one", self.release()["id"], roof=30)
        with open(logs / "roof.log", "a") as f:
            f.write("SP01 cast not drawn: Office_Paper\n")
        with self.assertRaisesRegex(release.Refused, "not drawn"):
            self.accept(logs, "first")

    def test_a_known_gap_is_accepted(self):
        # The list of the game can be empty, so the test brings its own line.
        gap, other = "SP01 cast not drawn: Office_Paper", "SP01 cast not drawn: Office_Paper_2"
        self.config["accepted"] = (self.root / "accepted").as_posix()
        one = self.release()["id"]

        def played(name, *lines):
            logs = self.play(name, one, roof=30)
            with open(logs / "roof.log", "a") as f:
                f.writelines(line + "\n" for line in lines)
            return logs

        with unittest.mock.patch.object(accept.perf_check, "KNOWN", {}), self.assertRaisesRegex(release.Refused, gap):
            self.accept(played("no list", gap), "first")
        printed = io.StringIO()
        with unittest.mock.patch.object(accept.perf_check, "KNOWN", {gap: "it waits for its picture"}):
            for name, lines in (("other", [other]), ("both", [gap, other])):
                with self.subTest(name), self.assertRaisesRegex(release.Refused, other):
                    self.accept(played(name, *lines), "first")
            with contextlib.redirect_stdout(printed):
                done = accept.accept(self.config, played("known", gap), "first")
        self.assertEqual(done["routes"]["roof"]["known"], [gap])
        self.assertIn(f"KNOWN roof: {gap} (it waits for its picture)", printed.getvalue())

    def routed(self):
        """A release that ships the route file, and is accepted as the first one."""
        self.config["accepted"] = (self.root / "accepted").as_posix()
        self.config["pack"] = 'cp "$SRC/source.txt" "$OUT/eboot.bin"; cp "$SRC/flight.route" "$OUT/flight.route"'
        self.config["device_cells"] = (self.root / "device.tsv").as_posix()
        (self.root / "device.tsv").write_text(
            "id\tside\tkind\tchapter\ttrigger\tbranch\twindow\texpected\n"
            "materials\tconsole\tnomat\tC1\t-\t-\t-\t0\nwhite\tconsole\tcover\tC1\tstart:Start\t-\t0-1\tffffff>=0.94\n")
        (self.root / "repo/flight.route").write_bytes(self.ROUTE)
        self.commit()
        one = self.release()["id"]
        self.accept(self.fly("one", one), "first")
        self.commit("two")
        return one, self.release()["id"]

    def test_a_flight_is_judged_on_its_place_its_scenery_and_its_film(self):
        one, two = self.routed()
        for name, change, why in (
                ("slow", dict(tick=20.6), "Start: tick 20.00 -> 20.60"),
                ("grey", dict(colour=30.), "colour 0.50 of the reference"),
                ("lack", dict(material=9), "9 draws without material"),
                ("dim", dict(first="50"), "cover-absent white: flight: frame 1: at most 0.31"),
                ("other", dict(route=b"check Start 5\n"), "a route file that is not in the release"),
                ("nocard", dict(card=False), "no card.json")):
            with self.subTest(name), self.assertRaisesRegex(release.Refused, why):
                self.accept(self.fly(name, two, **change))
        done = self.accept(self.fly("good", two, tick=20.4))
        self.assertEqual((done["reference"], done["route_files"]), (one, {"flight": "flight.route"}))
        self.assertEqual(done["grey"], [self.NO_LIST])
        kept = self.root / "accepted" / two / "logs/flight"
        self.assertEqual(sorted(p.name for p in kept.iterdir()), ["boot.log", "film.json", "flight.tsv", "frames.bin"])

    def test_a_flight_without_a_record_of_the_screen_is_grey(self):
        _, two = self.routed()
        self.assertEqual(self.accept(self.fly("off", two, first="50", device="off"))["grey"], [
            self.NO_LIST, "flight: the record of the screen was off", "materials: no run of C1", "white: no run of C1"])

    def test_a_flight_without_one_of_its_files_is_refused(self):
        _, two = self.routed()
        for name, why in (("film.json", "no film"), ("frames.bin", "no frame"), ("flight.tsv", "did not finish")):
            with self.subTest(name), self.assertRaisesRegex(release.Refused, why):
                runs = self.fly("no-" + name, two)
                (runs / "flight" / name).unlink()
                self.accept(runs)
        runs = self.fly("alone", two)
        (runs / "roof.log").write_bytes((runs / "flight/boot.log").read_bytes())
        with self.assertRaisesRegex(release.Refused, "roof: a run is a folder"):
            self.accept(runs)

    def test_a_run_is_fetched_once_the_program_has_closed(self):
        self.routed()
        self.install()
        path, now, asked = "ux0:/data/MirrorsEdge/", [0.0], []
        old = b"MEDGE0001 boot v1\nframe probe: ux0:data/MirrorsEdge/frames/1.bin\n"
        self.ftp.folders.add(path + "frames")
        self.ftp.files[path + "frames/2.bin"] = b"probe"
        self.ftp.files[path + "boot.log"] = old + b"MEDGE0001 boot v2\nframe probe: ux0:data/MirrorsEdge/frames/2.bin\nFlight window complete\n"
        runs = self.root / "fetched"

        def connect():
            asked.append(now[0])
            return self.console()

        def fetch(name, appears=1e9):
            now[0] = 0.0
            asked.clear()

            def sleep(seconds):
                now[0] += seconds
                if now[0] >= appears:
                    self.ftp.files[path + "flight.done"] = b""
            with contextlib.redirect_stdout(io.StringIO()):
                accept.collect(self.config, runs, name, connect, lambda: now[0], sleep)

        with self.assertRaisesRegex(release.Refused, "no flight.tsv of this run"):
            fetch("early")
        self.assertFalse((runs / "early").exists())
        self.ftp.files[path + "flight.tsv"] = b"table"
        fetch("flight")
        self.assertEqual(asked, [240])  # no question before the fixed time
        self.assertEqual({p.name: p.read_bytes() for p in (runs / "flight").iterdir()}, {
            "boot.log": self.ftp.files[path + "boot.log"][len(old):], "flight.tsv": b"table", "frames.bin": b"probe"})
        with self.assertRaisesRegex(release.Refused, "is there already"):
            fetch("flight")
        # A program that signs its end: only the size of that file is asked, then 15 seconds more.
        (self.root / "out/eboot.bin").write_bytes(b"flight.done")
        start = b"MEDGE0001 boot v536/43 log=bounded\nframe probe: ux0:data/MirrorsEdge/frames/2.bin\n"
        self.ftp.files[path + "boot.log.prev"], self.ftp.files[path + "boot.log"] = rotated_log(
            start, b"\nFlight window complete\n", 3)
        fetch("flight~2", appears=25)
        self.assertEqual((runs / "flight~2/frames.bin").read_bytes(), b"probe")
        self.assertTrue((runs / "flight~2/boot.log").read_bytes().startswith(start))
        self.assertEqual(asked, [0, 10, 20, 30, 45])
        self.assertNotIn(path + "flight.done", self.ftp.files)
        with self.assertRaisesRegex(release.Refused, "did not close, read nothing"):
            fetch("flight~3")
        self.assertEqual(asked[-1], 360)
        self.assertFalse((runs / "flight~3").exists())

    def test_the_card_of_another_release_is_refused(self):
        self.routed()
        runs = self.fly("runs", json.loads((self.root / "work/receipt.json").read_text())["id"], card=False)
        def read():
            console = self.console()
            with contextlib.redirect_stdout(io.StringIO()), unittest.mock.patch.object(install, "Console", lambda config: console):
                accept.read_card(self.config, runs)
        with self.assertRaises(release.Refused):
            read()  # nothing is installed
        self.assertFalse((runs / "card.json").exists())
        self.install()
        read()
        self.accept(runs)
        self.commit("three")
        three = self.release()["id"]
        runs = self.fly("later", three, card=False)
        (runs / "card.json").write_bytes((self.root / "runs/card.json").read_bytes())
        with self.assertRaisesRegex(release.Refused, "the card holds"):
            self.accept(runs)

    def test_the_films_to_skip_and_to_watch_are_played(self):
        _, two = self.routed()
        def line(frame, event, film="-"):
            return f"device f={frame} ev={event} id={film} quad=- grid=- nomat=0 ms={frame * 33}\n"
        skip = line(10, "skip_input") + line(12, "matinee_seek", "Office.Interp_1") + line(13, "matinee_completed", "Office.Interp_1")
        watch = line(300, "matinee_completed", "Office.Interp_1")
        expected = ("# commit x\nid\tside\tkind\tchapter\ttrigger\tbranch\twindow\texpected\n"
                    "office/skip\tconsole\tseek\tSP01b\tOffice.Interp_1\tskip\t-\tPASS\n"
                    "office/watch\tconsole\tseek\tSP01b\tOffice.Interp_1\twatch\t-\tPASS\n"
                    "office/host\thost\tseek\tSP01b\tOther\tskip\t-\tPASS\n")
        for name, one, other, why in (
                ("none", "", "", "office/skip: no console run did it; office/watch: no console run did it"),
                ("watched", watch, watch, "office/skip: no console run did it$"),
                ("skipped", skip, skip, "office/watch: no console run did it$"),
                ("early", skip, line(12, "matinee_seek", "Office.Interp_1") + watch, "nobody pressed the skip button")):
            runs = self.fly(name, two, events=one)
            self.fly(name, two, events=other, name="flight~2")
            (runs / "expected.tsv").write_text(expected)
            with self.subTest(name), self.assertRaisesRegex(release.Refused, why):
                self.accept(runs)
        runs = self.fly("both", two, events=skip)
        self.fly("both", two, events=watch, name="flight~2")
        (runs / "expected.tsv").write_text(expected)
        self.assertEqual(self.accept(runs)["grey"], [])



# "host_only" of the release configuration, which stays outside the repository.
HOST_ONLY = [".csv", ".tsv", ".vpk", ".sha256", "report.txt", "cast-report.txt"]


class WhatTheProgramOpens(unittest.TestCase):
    """The console program reads some tables whose kind is also the kind of the reports of a cook."""
    REPO = Path(__file__).resolve().parents[2]
    # Each file with such an ending that the sources name, and all the places where a release has it.
    PLACES = {
        "chapter.tsv": ["sp02/chapter.tsv", "sp09/chapter.tsv"],
        "looks.tsv": ["particles/looks.tsv"],
        "shapes.tsv": ["particles/shapes.tsv"],
        "films.tsv": ["films/films.tsv"],
        "marks.tsv": ["sp00/characters/marks.tsv", "sp01_z0/scene/characters/marks.tsv", "sp01_z2/scene/characters/marks.tsv",
                      "sp01b/characters/marks.tsv", "sp02/characters/marks.tsv", "sp09/characters/marks.tsv"],
    }
    WRITTEN = {"flight.tsv"}  # the program makes it

    def named(self):
        """Every text of the program that ends like a file which the install keeps back."""
        rule = json.loads((self.REPO / "games/mirrors-edge.json").read_text(encoding="utf-8"))["opens"]
        names = {}
        for folder in rule["sources"]:
            for path in sorted((self.REPO / folder).rglob("*")):
                where = path.relative_to(self.REPO).as_posix()
                if path.suffix in (".cpp", ".h") and where not in rule["other_sources"]:
                    for text in opened.TOKEN.findall(path.read_text(encoding="utf-8", errors="replace")):
                        if text[0] == '"' and text[1:-1].endswith(tuple(HOST_ONLY)):
                            names.setdefault(re.search(r"[^/ ]*$", text[1:-1])[0], where)
        return names

    def test_each_of_them_is_sent(self):
        names = self.named()
        self.assertLessEqual({"looks.tsv", "marks.tsv", "films.tsv"}, set(names))
        for name, where in sorted(names.items()):
            if name in self.WRITTEN:
                continue
            if (name, where) == ("me_vita.vpk", "src/vita/updater/update.h"):
                # The updater selects a release asset. It must never enter the cooked data.
                self.assertEqual(install.shipped({name: "1"}, {}), [])
                continue
            with self.subTest(name=name, source=where):
                self.assertIn(name, self.PLACES, "a new file: say where a release has it, and let install.RUNTIME pass it")
                places = self.PLACES[name]
                self.assertEqual(install.shipped(dict.fromkeys(places, "1"), dict(host_only=HOST_ONLY)), sorted(places))
        self.assertEqual(set(self.PLACES) - set(names), set(), "no source names these any more")

    def test_a_report_of_the_cook_stays_here(self):
        reports = ["sp02/E0/scene/materials.tsv", "sp02/E0/scene/reach.tsv", "sp02/E0/scene/source-map.csv", "particles/left.tsv",
                   "sp02/characters/report.txt", "sp02/marks.tsv", "looks.tsv", "sp02/E0/chapter.tsv", "sp02/particles/looks.tsv"]
        self.assertEqual(install.shipped(dict.fromkeys(reports, "1"), dict(host_only=HOST_ONLY)), [])


if __name__ == "__main__":
    unittest.main()
