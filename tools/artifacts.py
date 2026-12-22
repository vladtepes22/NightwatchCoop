"""Where the headless game runs put their logs, captures and dumps (qa.py, smoke-game.py, smoke-coop.py)."""
import os
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
MACHINE = Path(r'C:\project-artifacts\BloodborneSeamless')  # the maintainer's PC; also area_check.py's


def artifact_root():
    """BB_ARTIFACT_ROOT when its drive exists, else the maintainer's folder, else work/artifacts in this tree."""
    chosen = Path(os.environ.get('BB_ARTIFACT_ROOT', ''))
    if chosen.anchor and Path(chosen.anchor).exists():
        return chosen
    return MACHINE if MACHINE.parent.is_dir() else REPO / 'work' / 'artifacts'
