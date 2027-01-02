"""Offline player setup. The legacy command-line tools use sibling imports."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / 'tools'
sys.path[:0] = [str(TOOLS / 'deploy'), str(TOOLS)]
TITLE_ID = 'MEDGE0001'
APP_DATA = 'data/MirrorsEdge'


def tr(lang, en, fr):
    return fr if lang == 'fr' else en
