"""Keep chapter and checkpoint selection in campaign data."""
import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class ZoneAudioTest(unittest.TestCase):
    def test_no_chapter_or_cue_list_in_zone_warmup(self):
        session = (ROOT / "src/vita/me_sp01_vita.cpp").read_text(encoding="utf-8")
        runtime = (ROOT / "src/core/audio_runtime.cpp").read_text(encoding="utf-8")
        cook = (ROOT / "tools/me_cook_audio.cpp").read_text(encoding="utf-8")
        campaign = (ROOT / "src/core/me_campaign.cpp").read_text(encoding="utf-8")
        names = re.findall(r'\bs\.(?:id|title|persistent) = "([^"]+)"', campaign)
        self.assertTrue(names)
        names = {name.lower() for name in names}
        self.assertNotIn("warm_flight", session.lower())
        regions = (
            (ROOT / "src/core/me_audio_start.h").read_text(encoding="utf-8"),
            session[session.index("void warm_legacy_bank"):session.index("void Sp01VitaSession::prepare_chapter_content")],
            session[session.index("if (edge()) story_->prepare"):session.index("if (options.hud)")],
            session[session.index("if (!story_->resume_checkpoint"):session.index("if (story_->streaming->level_loaded(")],
            runtime[runtime.index("bool AudioRuntime::preload_zone"):runtime.index("bool AudioRuntime::warm_bank")],
            cook[cook.index("void add_zone_plans"):cook.index("Totals convert")],
        )
        for region in regions:
            self.assertTrue(region.strip())
            for value in re.findall(r'"([^"\n]*)"', region):
                self.assertNotIn(value.lower(), names)
                self.assertNotRegex(value, r"(?i)SP\d\d|Escape_|Edge_|Stormdrain_|^[\w-]+\.A_")
            self.assertNotRegex(region, r"\bzone\s*[!=]=\s*[1-9]")
        # The cook knows what plays in a zone: no level names its sounds in the game.
        story = (ROOT / "src/core/me_sp01.cpp").read_text(encoding="utf-8")
        world = (ROOT / "src/core/me_world.cpp").read_text(encoding="utf-8")
        for source in (session, story, runtime, world):
            self.assertNotRegex(source, r'(?m)^\s*"[\w-]+\.A_\w+\.[^"]+",$')
            self.assertNotRegex(source, r'(?m)^\s*"A_\w+\.[^"]+"[,}]')


if __name__ == "__main__":
    unittest.main()
