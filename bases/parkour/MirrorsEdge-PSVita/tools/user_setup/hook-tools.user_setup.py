"""PyInstaller hook. Bundle only the public inputs read by the converters."""
import json
from pathlib import Path

root = Path(__file__).resolve().parents[2]
hiddenimports = ['me_chapter_table', 'me_campaign_survey', 'me_cook_films', 'me_screen_frames']
resources = {
    'tools/me_sp01_graph.py', 'tools/me_chapter_table.py', 'tools/me_campaign_survey.py',
    'tools/me_screen_frames.py', 'tools/me_languages.py', 'tools/me_cook_films.py',
    'tools/deploy/level_pack.py', 'tools/deploy/recipes/complete.py', 'tools/deploy/recipes/signed.py',
    # complete.py tests for these features in the source of the matching release.
    'tools/me_animation_pack.h', 'tools/me_cook_menus.cpp', 'src/vita/draw_reach.h',
    'tools/me_cook_particles.cpp', 'tools/me_screens.h', 'tools/me_spread_layer.h',
    'tools/me_cook_characters.cpp', 'src/host/me_view_material.h',
}
for path in (root / 'games').glob('mirrors-edge*.json'):
    resources.add(path.relative_to(root).as_posix())
    for pack in json.loads(path.read_text(encoding='utf-8'))['packs'].values():
        resources.add(pack['ahead'])
        if 'row_file' in pack:
            resources.add(pack['row_file'])
datas = [(str(root / name), str(Path(name).parent)) for name in sorted(resources)]
