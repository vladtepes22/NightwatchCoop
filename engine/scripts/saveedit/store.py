"""Find, back up, write and restore character saves for the launcher's save editor.

Rules (docs/superpowers/specs/2026-10-28-save-editor-design.md 4):
  * nothing is written while a game of this install runs (the caller passes `running`, a function that
    returns the running instances; a non-empty result refuses);
  * every write is preceded by a copy of the whole save folder to
    <user>\\save_backups\\<savedata|savedata_party>\\<time>-before-edit (the game's own backup layout, so
    user\\save_backups\\README.txt's restore steps apply); the newest KEEP of those stay;
  * the slot file is written through a temp file and os.replace, read back, parsed again, and compared
    byte for byte with what was meant before it replaces the save;
  * a save the running game writes meanwhile is newer than the edit: it stays, and the edit is refused
    (EditConflict). Nothing is ever copied back over a slot file.
"""
import os
import shutil
import sys
import time
from pathlib import Path

try:
    from .model import SaveModel, SaveFormatError, SLOT_SIZE
except ImportError:  # run with scripts\saveedit on the path
    from model import SaveModel, SaveFormatError, SLOT_SIZE

KINDS = {"solo": "savedata", "party": "savedata_party"}
BACKUPS = "save_backups"
KEEP = 20
INFO = "EDIT.txt"
SIDE_INFO = ("BACKUP_INFO.txt", INFO)


class GameRunning(RuntimeError):
    pass


class EditConflict(RuntimeError):
    pass


def slot_files(user, kind):
    """{slot: path} of the character saves of one kind."""
    root = Path(user) / KINDS[kind]
    out = {}
    for p in sorted(root.glob("*/*/SPRJ0005/userdata000[0-9]")):
        out.setdefault(int(p.name[-1]), p)
    return out


def list_slots(user, kind):
    """[{slot, path, name, level, ng, play_ms, phantom, guest_written}] of the slots that hold a character."""
    rows = []
    for slot, p in slot_files(user, kind).items():
        try:
            m = SaveModel(p.read_bytes())
        except (OSError, SaveFormatError):
            continue
        if m.empty:
            continue
        rows.append(dict(slot=slot, path=p, name=m.name, level=m.level, play_ms=m.play_ms,
                         phantom=m.phantom_mark, guest_written=m.world_empty))
    return rows


def open_slot(user, kind, slot):
    p = slot_files(user, kind).get(slot)
    if p is None:
        raise FileNotFoundError(f"no slot {slot} in {KINDS[kind]}")
    data = p.read_bytes()
    # A save the game wrote as a guest in another world has an empty world-state section, which makes
    # editors read the wrong bytes: edit a copy with minimal blocks in, put the original back on save
    # (scripts/save_editor.py editor_copy / restore_from_editor).
    import save_editor
    try:
        edited, changed = save_editor.editor_copy(data)
    except save_editor.SaveFormatError:
        edited, changed = data, []  # SaveModel below reports a damaged file as before
    model = SaveModel(edited)
    model.disk_bytes, model.world_changes = data, changed
    return model


def _stamp():
    return time.strftime("%Y%m%d-%H%M%S")


def _unique(base, stamp, reason):
    final, n = base / f"{stamp}-{reason}", 2
    while final.exists():
        final, n = base / f"{stamp}-{reason}-{n:02d}", n + 1
    return final


def _tree(folder):
    return {p.relative_to(folder): p.stat().st_size for p in Path(folder).rglob("*")
            if p.is_file() and not p.name.endswith(".bbtmp")}


def make_backup(user, kind, reason="before-edit", note=""):
    folder = Path(user) / KINDS[kind]
    base = Path(user) / BACKUPS / KINDS[kind]
    base.mkdir(parents=True, exist_ok=True)
    final = _unique(base, _stamp(), reason)
    partial = final.with_name(final.name + ".partial")
    shutil.copytree(folder, partial, ignore=shutil.ignore_patterns("*.bbtmp"))
    if _tree(partial) != _tree(folder):
        shutil.rmtree(partial, ignore_errors=True)
        raise OSError(f"could not back up {folder}; nothing changed")
    (partial / INFO).write_text(f"kind={kind}\nreason={reason}\n{note}\n", encoding="utf-8")
    partial.rename(final)
    _prune(base)
    return final


def _prune(base):
    mine = sorted((p for p in base.iterdir() if p.is_dir() and "-before-edit" in p.name), reverse=True)
    for p in mine[KEEP:]:
        shutil.rmtree(p, ignore_errors=True)


def list_backups(user, kind):
    """Newest first: [{path, name, reason}] of the editor's backups (before-edit / before-restore)."""
    base = Path(user) / BACKUPS / KINDS[kind]
    if not base.is_dir():
        return []
    out = []
    for p in sorted(base.iterdir(), reverse=True):
        if p.is_dir() and not p.name.endswith(".partial") and ("-before-edit" in p.name or "-before-restore" in p.name):
            out.append(dict(path=p, name=p.name, reason="before-restore" if "-before-restore" in p.name else "before-edit"))
    return out


def _refuse_if_running(running):
    found = running() if running else []
    if found:
        raise GameRunning("close the game first: Bloodborne is running")


def apply_edit(user, kind, slot, model, running, update_party=None):
    """Write the edited model into its slot after a backup; returns the backup folder.
    update_party(user, slot, data): the party_characters.txt sync (scripts/save_editor), called for party saves."""
    _refuse_if_running(running)
    path = slot_files(user, kind).get(slot)
    if path is None:
        raise FileNotFoundError(f"no slot {slot}")
    if path.read_bytes() != getattr(model, "disk_bytes", model.orig):
        raise EditConflict("the save changed on disk since it was opened; open it again")
    new = model.to_bytes()
    if getattr(model, "world_changes", None):
        import save_editor
        new = save_editor.restore_from_editor(new, model.world_changes)
    SaveModel(new)  # the edited file must still parse
    backup = make_backup(user, kind, "before-edit", f"slot={slot}\nname={model.name}")
    tmp = path.with_name(path.name + ".editor-tmp")
    try:
        tmp.write_bytes(new)
        if tmp.read_bytes() != new:
            raise OSError("the written file differs from the edit")
        # Again, right before the replace: the backup takes a while, and a running game may have saved since.
        if path.read_bytes() != getattr(model, "disk_bytes", model.orig):
            raise EditConflict("the save changed on disk while it was backed up; open it again")
        os.replace(tmp, path)
    except Exception:
        try:
            tmp.unlink()
        except OSError:
            pass
        raise
    try:
        back = path.read_bytes()
    except OSError:
        back = new  # held open for a moment; what moved in was checked above
    if back != new:
        raise EditConflict("the game saved over the edit; open it again")
    if kind == "party" and update_party is not None:
        update_party(user, slot, new)
    return backup


def _contents(folder):
    return {p.relative_to(folder): p.read_bytes() for p in Path(folder).rglob("*")
            if p.is_file() and not p.name.endswith(".bbtmp") and p.relative_to(folder) != Path(INFO)}


def restore_backup(user, kind, backup, running):
    """Put an editor backup's save folder back; the current folder is first kept as -before-restore."""
    _refuse_if_running(running)
    backup = Path(backup)
    folder = Path(user) / KINDS[kind]
    from party_saves import put_back_left_aside
    put_back_left_aside(folder)
    keep = make_backup(user, kind, "before-restore") if folder.is_dir() else None
    staging = folder.with_name(folder.name + ".restore")
    old = folder.with_name(folder.name + ".replaced")
    for p in (staging, old):
        shutil.rmtree(p, ignore_errors=True)
    staging.mkdir(parents=True)
    for child in backup.iterdir():
        if child.name in SIDE_INFO:
            continue
        if child.is_dir():
            shutil.copytree(child, staging / child.name)
        else:
            shutil.copyfile(child, staging / child.name)
    if keep is not None and _contents(folder) != _contents(keep):
        shutil.rmtree(staging, ignore_errors=True)
        raise EditConflict("the saves changed on disk while they were backed up; try again")
    if folder.is_dir():
        os.replace(folder, old)
    try:
        os.replace(staging, folder)
    except OSError:
        # The live folder went aside and the backup could not move in (an antivirus or a sync tool holding
        # a file): the folder from before comes back, else the game would start without any save.
        if old.is_dir() and not folder.exists():
            os.replace(old, folder)
        shutil.rmtree(staging, ignore_errors=True)
        raise
    shutil.rmtree(old, ignore_errors=True)
    return keep
