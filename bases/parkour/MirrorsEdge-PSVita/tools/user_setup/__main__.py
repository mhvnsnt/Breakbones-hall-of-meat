"""Entry point for python -m and the one-file Windows distribution."""
import runpy
import sys

from tools.user_setup import TOOLS
from tools.user_setup.app import main
from tools.user_setup.pipeline import HELPERS

if __name__ == '__main__':
    if getattr(sys, 'frozen', False) and len(sys.argv) >= 3 and sys.argv[1] == '--helper' and sys.argv[2] in HELPERS:
        script = TOOLS / (sys.argv[2] + '.py')
        sys.argv = [str(script), *sys.argv[3:]]
        runpy.run_path(str(script), run_name='__main__')
    else:
        sys.exit(main())
