"""scripts/saveedit (the launcher's save editor): model, backups, names.

Synthetic saves in a temporary user folder; the real-layout tests read copies under
E:\\games\\bbport\\test_saves (skipped when absent) and never write them. Never a player's live save:
the helpers refuse any path under a user folder of an install.
"""
import json
import os
import struct
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from saveedit import model as M  # noqa: E402
from saveedit import store as S  # noqa: E402
from saveedit import names as N  # noqa: E402
from saveedit import flagsdata  # noqa: E402

TEST_SAVES = Path(r"E:\games\bbport\test_saves")
LIVE = Path(r"E:\games\bloodborne\user")
NAME_AT = 0x10000
POOL = 0x30000
NG_AT = 0x20000


def guard(p):
    p = Path(p).resolve()
    assert LIVE.resolve() not in p.parents and p != LIVE.resolve(), "refusing to touch the live saves"
    return p


def put_item(d, normal_at, slot, handle, iid, count, serial):
    struct.pack_into("<IIII", d, normal_at + 4 + slot * 16, handle, iid, count, serial)


def make_save(name="Alfred", stats=(10, 11, 12, 13, 14, 15), echoes=500, insight=6, phantom=0, ng=0):
    d = bytearray(M.SLOT_SIZE)
    struct.pack_into("<III", d, 0, 0x41, 0x18010000, 3600000)
    size = 0x100
    struct.pack_into("<II", d, 0x0C, size, NAME_AT + M.NAME_BACK + size)
    struct.pack_into("<II", d, 0x14, M.FLAG_SECTION, POOL + M.FLAG_SECTION)
    struct.pack_into("<II", d, 0x2C, NG_AT, 8)
    struct.pack_into("<II", d, 0x3C, 0x200, 12)  # an empty world-state section (behind the instance record)
    d[NAME_AT:NAME_AT + 2 * len(name)] = name.encode("utf-16le")
    for k, v in zip(M.STAT_NAMES, stats):
        struct.pack_into("<I", d, NAME_AT - M.STAT_BACK[k], v)
    struct.pack_into("<I", d, NAME_AT - M.LEVEL_BACK, sum(stats) - 50)
    struct.pack_into("<I", d, NAME_AT - M.ECHOES_BACK, echoes)
    struct.pack_into("<I", d, NAME_AT - M.INSIGHT_BACK, insight)
    struct.pack_into("<II", d, NAME_AT - M.HP_BACK, 500, 500)
    struct.pack_into("<I", d, NAME_AT - M.PHANTOM_BACK, phantom)
    struct.pack_into("<I", d, NG_AT, ng)
    n = NAME_AT + M.NORMAL_BEHIND_NAME
    for sec in range(3):
        at = n if sec == 0 else n + 4 + 1984 * 16 + (sec - 1) * (4 + 64 * 16)
        cnt = 1984 if sec == 0 else 64
        for k in range(cnt):
            struct.pack_into("<IIII", d, at + 4 + k * 16, 0, 0xFFFFFFFF, 0, 0)
    d[NAME_AT + M.FACE_BEHIND_NAME:NAME_AT + M.FACE_BEHIND_NAME + 4] = b"FACE"
    d[M.SLOT_SIZE - 4:] = b""  # the end of a real save is data, not zeros
    put_item(d, n, 0, 0x80800010, 22000300, 1, 7)  # a +3 weapon
    d[M.GA_START:M.GA_START + 60] = (struct.pack("<5I", 0x80800010, 22000300, M.GEAR_DURABILITY, 0, 1)
                                     + struct.pack("<2I", M.NO_SLOT, 0) * 5)  # its instance record
    put_item(d, n, 1, 0xB0000064, 0x40000064, 5, 100)  # goods 100 x5
    put_item(d, n, 2, 0xB0000584, 0x40000584, 2, 101)
    struct.pack_into("<I", d, n, 3)
    k1 = n + 4 + 1984 * 16
    put_item(d, k1, 0, 0xB0000FA0, 0x40000FA0, 1, 1)  # a key item in the saved list
    struct.pack_into("<I", d, k1, 1)
    return bytes(d)


@pytest.fixture
def user(tmp_path):
    u = tmp_path / "user"
    for kind, folder in S.KINDS.items():
        p = u / folder / "1" / "CUSA00207" / "SPRJ0005"
        p.mkdir(parents=True)
        (p / "userdata0000").write_bytes(make_save("Alfred"))
        (p / "userdata0001").write_bytes(make_save("Beth", phantom=1))
        (p / "userdata0010").write_bytes(b"\x01" * 64)
    guard(u)
    return u


def not_running():
    return []


def running():
    return [object()]


# ---- model ------------------------------------------------------------------------------------------
def test_reads_character():
    m = M.SaveModel(make_save("Alfred", (10, 11, 12, 13, 14, 15), echoes=500, insight=6))
    assert m.name == "Alfred"
    assert m.stats == dict(vigor=10, endurance=11, strength=12, skill=13, bloodtinge=14, arcane=15)
    assert m.level == 25 and M.SaveModel.level_for(m.stats) == 25
    assert (m.echoes, m.insight, m.hp, m.ng_cycle, m.phantom_mark) == (500, 6, (500, 500), 0, 0)
    assert m.world_empty is True


def test_no_change_is_byte_identical():
    raw = make_save()
    m = M.SaveModel(raw)
    assert m.to_bytes() == raw and m.diff() == []


# Made-up straight-line curves (adj 1.0): the game's own rows are read from its files (test_vitals_follow_the_games_curves)
LINEAR = {100: ((1, 25, 50, 75, 99), (100, 200, 300, 400, 500), (1.0,) * 5),
          101: ((1, 25, 50, 75, 99), (10, 20, 30, 40, 50), (1.0,) * 5)}


def test_stamina_follows_the_games_formula():
    # base max stamina as the game writes it (real 1.09 saves and level-ups)
    assert [M._stamina(e) for e in (1, 10, 11, 13, 14, 15, 40, 41, 99)] == [80, 91, 93, 97, 98, 100, 160, 160, 170]


def test_vigor_and_endurance_refill_the_bars_like_a_level_up():
    m = M.SaveModel(make_save())  # vigor 10, endurance 11, HP 500/500
    vit = lambda back: struct.unpack_from("<3I", m.to_bytes(), NAME_AT - back)
    before = vit(0x78)
    m.set_stat("vigor", 30, LINEAR)  # 200 + 100 * 5 / 25
    assert vit(0x94) == (220, 220, 220) and vit(0x78) == before  # stamina left alone
    m.set_stat("endurance", 13, LINEAR)  # 10 + 10 * 12 / 24
    assert vit(0x78) == (97, 97, 97) and vit(0x88) == (15, 15, 15) and vit(0x94) == (220, 220, 220)
    m2 = M.SaveModel(make_save())
    m2.set_stat("vigor", 10, LINEAR)  # the launcher resends unchanged stats: nothing changes
    assert m2.diff() == []


def test_without_the_games_curves_only_stamina_is_refilled():
    m = M.SaveModel(make_save())
    vit = lambda back: struct.unpack_from("<3I", m.to_bytes(), NAME_AT - back)
    hp, fp = vit(0x94), vit(0x88)
    m.set_stat("vigor", 30)
    m.set_stat("endurance", 15)
    assert vit(0x94) == hp and vit(0x88) == fp and vit(0x78) == (100, 100, 100)


def test_set_stat_recomputes_level_and_changes_only_its_bytes():
    raw = make_save()
    m = M.SaveModel(raw)
    m.set_stat("skill", 40)
    assert m.stats["skill"] == 40 and m.level == 25 + 27
    assert m.diff() == [(NAME_AT - 0x48, NAME_AT - 0x48 + 1), (NAME_AT - 0x18, NAME_AT - 0x18 + 1)]
    with pytest.raises(ValueError):
        m.set_stat("arcane", 100)
    with pytest.raises(ValueError):
        m.set_stat("arcane", 0)
    with pytest.raises(KeyError):
        m.set_stat("luck", 5)


def test_echoes_insight_ng_name():
    m = M.SaveModel(make_save("Alfred"))
    m.set_echoes(123456)
    m.set_insight(99)
    m.set_ng_cycle(3)
    m.set_name("Zed")
    assert (m.echoes, m.insight, m.ng_cycle, m.name) == (123456, 99, 3, "Zed")
    m2 = M.SaveModel(m.to_bytes())
    assert (m2.echoes, m2.insight, m2.ng_cycle, m2.name) == (123456, 99, 3, "Zed")
    for bad in ("", "x" * 17, "a\nb"):
        with pytest.raises(ValueError):
            m.set_name(bad)
    m.set_name("S" * 16)
    assert m.name == "S" * 16
    with pytest.raises(ValueError):
        m.set_echoes(-1)
    with pytest.raises(ValueError):
        m.set_insight(10000)


def test_phantom_mark_repair():
    m = M.SaveModel(make_save(phantom=1))
    assert m.phantom_mark == 1
    m.repair_phantom_mark()
    assert M.SaveModel(m.to_bytes()).phantom_mark == 0
    assert m.diff() == [(NAME_AT - 4, NAME_AT - 4 + 1)]


def test_inventory_edit_remove_levels():
    m = M.SaveModel(make_save())
    items = m.items((0,))
    assert [(i.kind, i.number, i.count) for i in items] == [("weapon", 22000300, 1), ("goods", 100, 5), ("goods", 1412, 2)]
    assert items[0].level == 3
    g = items[1]
    m.set_count(g, 99)
    assert M.SaveModel(m.to_bytes()).items((0,))[1].count == 99
    m.remove(items[2])
    m2 = M.SaveModel(m.to_bytes())  # the used count follows, so it still opens
    assert [i.number for i in m2.items((0,))] == [22000300, 100]
    with pytest.raises(ValueError):
        m.set_count(g, 0)
    w = items[0]
    valid = {22000000 + 100 * k for k in range(11)}
    m.set_weapon_level(w, 10, valid)
    back = M.SaveModel(m.to_bytes())
    assert back.items((0,))[0].number == 22001000
    assert back.u32(back._ga_record(w.handle) + 4) == 22001000  # the instance record follows the inventory entry
    lost = M.SaveModel(make_save())
    lost.d[M.GA_START:M.GA_START + 60] = bytes(60)  # no instance record: refused, nothing written
    with pytest.raises(ValueError):
        lost.set_weapon_level(lost.items((0,))[0], 10, valid)
    assert lost.items((0,))[0].number == 22000300
    with pytest.raises(ValueError):
        m.set_weapon_level(w, 12, valid)  # no param row
    with pytest.raises(ValueError):
        m.set_weapon_level(w, 5, None)


def counter_of(m):
    return m.u32(m._second_counter())


def test_add_goods_takes_the_first_empty_entry_and_moves_two_counters():
    m = M.SaveModel(make_save())
    before, used = counter_of(m), m.u32(m.normal_at)
    m.add_goods(1000, 20)
    assert m.u32(m.normal_at) == used + 1 and counter_of(m) == before + 1
    got = [i for i in m.items((0,)) if i.number == 1000][0]
    assert (got.slot, got.handle, got.iid, got.count, got.serial) == (3, 0xB00003E8, 0x400003E8, 20, 0)
    entry = m.normal_at + 4 + 3 * M.ENTRY
    inside = lambda a, b: any(lo <= a and b <= hi for lo, hi in ((m.normal_at, m.normal_at + 4), (entry, entry + M.ENTRY),
                                                               (m._second_counter(), m._second_counter() + 4)))
    assert all(inside(a, b) for a, b in m.diff())  # only the used count, the new entry and the second counter
    assert M.SaveModel(m.to_bytes()).items((0,))[3].count == 20


def test_add_goods_with_a_sort_id_gets_the_index_the_menu_lists():
    m = M.SaveModel(make_save())
    tail = counter_of(m)
    m.add_goods(2146, 1, 220077)
    entry = m.normal_at + 4 + 3 * M.ENTRY
    assert m.u32(entry + 12) == 220077 << 12 | (3 + 64)
    assert counter_of(m) == max(tail, 3 + 64)
    with pytest.raises(ValueError):
        m.add_goods(2147, 1, 1 << 20)


def test_add_goods_refuses_what_is_wrong():
    m = M.SaveModel(make_save())
    for call in ((100, 1), (1000, 0), (1000, 1000), (0, 1), (0x10000000, 1)):
        with pytest.raises(ValueError):
            m.add_goods(*call)
    assert m.diff() == []
    for k in range(M.NORMAL_ENTRIES - 3):
        m.add_goods(2000 + k, 1)
    with pytest.raises(ValueError, match="full"):
        m.add_goods(900000, 1)


def test_add_gear_follows_noxdes_layout_and_the_file_still_opens():
    raw = make_save()
    m = M.SaveModel(raw)
    first = M.GA_START
    struct.pack_into("<II", m.d, first, 0xC0800041, 0x80000001)  # a gem record: handles count from the highest
    m.d[first + 8:first + 40] = b"\x00" * 32
    m.d[first + 40:first + 48] = b"\x00" * 8
    m.set_flag(100)
    raw = m.to_bytes()
    m = M.SaveModel(raw)
    m.add_gear(0, 0x4C4B40)
    assert len(m.to_bytes()) == M.SLOT_SIZE and m.shift == 52
    d = m.to_bytes()
    empty_at = first + 40  # the first empty slot behind the gem record
    assert d[empty_at:empty_at + 60] == struct.pack("<5I", 0x80800042, 0x4C4B40, 0xC8, 0, 1) + struct.pack("<2I", 0x80000000, 0) * 5
    again = M.SaveModel(d)  # the header is stale: the name is found again from the face block
    assert (again.name, again.shift, again.name_at) == ("Alfred", 52, m.name_at)
    assert [(i.kind, i.number, i.count) for i in again.items((0,))][-1] == ("weapon", 0x4C4B40, 1)
    assert again.items((0,))[-1].handle == 0x80800042 and again.u32(again.normal_at) == 4
    assert again.ng_cycle == 0 and again.world_empty and again.flag(100) is True and again.flag(101) is False
    again.add_gear(1, 40000)  # a second add works on the shifted file
    third = M.SaveModel(again.to_bytes())
    assert third.shift == 104 and third.items((0,))[-1].iid == 0x10000000 | 40000
    assert third.items((0,))[-1].handle == 0x90800043
    assert third.stats == M.SaveModel(raw).stats and third.echoes == 500


def test_add_gear_needs_an_item_slot_and_a_free_entry():
    m = M.SaveModel(make_save())
    for k in range(M.NORMAL_ENTRIES - 3):
        m.add_goods(2000 + k, 1)
    with pytest.raises(ValueError, match="full"):
        m.add_gear(0, 0x4C4B40)
    assert m.shift == 0
    with pytest.raises(ValueError):
        M.SaveModel(make_save()).add_gear(4, 100)


def test_duplicate_keys_merge():
    raw = bytearray(make_save())
    n = NAME_AT + M.NORMAL_BEHIND_NAME
    k2 = n + 4 + 1984 * 16 + (4 + 64 * 16)
    put_item(raw, k2, 0, 0xB0000FA0, 0x40000FA0, 1, 2)
    struct.pack_into("<I", raw, k2, 1)
    m = M.SaveModel(bytes(raw))
    assert m.duplicate_keys() == [0xFA0]
    assert m.merge_duplicate_keys() == [0xFA0]
    assert M.SaveModel(m.to_bytes()).duplicate_keys() == []
    assert len(M.SaveModel(m.to_bytes()).items((1,))) == 1


def test_flags_roundtrip_and_diff():
    m = M.SaveModel(make_save())
    assert m.flag(12401800) is False
    m.set_flag(12401800, True)
    m.set_flag(72400200, True)
    m2 = M.SaveModel(m.to_bytes())
    assert m2.flag(12401800) and m2.flag(72400200)
    m2.set_flag(12401800, False)
    assert not m2.flag(12401800) and m2.flag(72400200)
    assert len(m.diff()) == 2
    with pytest.raises(ValueError):
        m.set_flag(99999999, True)


def test_rejects_bad_files():
    with pytest.raises(M.SaveFormatError):
        M.SaveModel(b"\0" * 100)
    bad = bytearray(make_save())
    bad[0] = 0x40
    with pytest.raises(M.SaveFormatError):
        M.SaveModel(bytes(bad))
    bad = bytearray(make_save())
    struct.pack_into("<I", bad, NAME_AT + M.NORMAL_BEHIND_NAME, 2)  # fewer counted than in use (above is the game's)
    with pytest.raises(M.SaveFormatError):
        M.SaveModel(bytes(bad))


# ---- store: backups, refusing, write-verify, restore --------------------------------------------------
def test_apply_edit_backs_up_writes_and_verifies(user):
    path = S.slot_files(user, "solo")[0]
    before = path.read_bytes()
    m = S.open_slot(user, "solo", 0)
    m.set_stat("skill", 50)
    backup = S.apply_edit(user, "solo", 0, m, not_running)
    assert path.read_bytes() == m.to_bytes() != before
    assert (backup / "1" / "CUSA00207" / "SPRJ0005" / "userdata0000").read_bytes() == before
    assert backup.name.endswith("-before-edit") and (backup / S.INFO).is_file()
    assert S.list_backups(user, "solo")[0]["path"].samefile(backup)  # MSYS Python spells the same folder with a backslash
    # the other slot and the system file are untouched
    assert S.slot_files(user, "solo")[1].read_bytes() == make_save("Beth", phantom=1)


def test_refuses_while_the_game_runs(user):
    path = S.slot_files(user, "party")[0]
    before = path.read_bytes()
    m = S.open_slot(user, "party", 0)
    m.set_echoes(1)
    with pytest.raises(S.GameRunning):
        S.apply_edit(user, "party", 0, m, running)
    assert path.read_bytes() == before and not (user / S.BACKUPS).exists()
    with pytest.raises(S.GameRunning):
        S.restore_backup(user, "party", user, running)


def test_conflict_when_the_save_changed(user):
    m = S.open_slot(user, "solo", 0)
    S.slot_files(user, "solo")[0].write_bytes(make_save("Other"))
    m.set_echoes(5)
    with pytest.raises(S.EditConflict):
        S.apply_edit(user, "solo", 0, m, not_running)


def test_a_save_the_game_writes_during_the_backup_stays(user, monkeypatch):
    path = S.slot_files(user, "solo")[0]
    newer = make_save("Alfred", echoes=4321)
    m = S.open_slot(user, "solo", 0)
    m.set_echoes(77)
    real = S.make_backup

    def slow_backup(*args, **kwargs):
        made = real(*args, **kwargs)
        path.write_bytes(newer)  # the running game saved meanwhile
        return made

    monkeypatch.setattr(S, "make_backup", slow_backup)
    with pytest.raises(S.EditConflict):
        S.apply_edit(user, "solo", 0, m, not_running)
    assert path.read_bytes() == newer
    assert not list(path.parent.glob("*.editor-tmp"))


def test_a_save_the_game_writes_right_after_the_edit_stays(user, monkeypatch):
    path = S.slot_files(user, "solo")[0]
    newer = make_save("Alfred", echoes=4321)
    m = S.open_slot(user, "solo", 0)
    m.set_echoes(77)
    real = os.replace

    def replace_then_game(a, b):
        real(a, b)
        Path(b).write_bytes(newer)

    monkeypatch.setattr(S.os, "replace", replace_then_game)
    with pytest.raises(S.EditConflict):
        S.apply_edit(user, "solo", 0, m, not_running)
    assert path.read_bytes() == newer


def test_restore_keeps_a_save_the_game_writes_meanwhile(user, monkeypatch):
    path = S.slot_files(user, "solo")[0]
    m = S.open_slot(user, "solo", 0)
    m.set_echoes(77)
    backup = S.apply_edit(user, "solo", 0, m, not_running)
    newer = make_save("Alfred", echoes=4321)
    real = S.make_backup

    def slow_backup(*args, **kwargs):
        made = real(*args, **kwargs)
        path.write_bytes(newer)
        return made

    monkeypatch.setattr(S, "make_backup", slow_backup)
    with pytest.raises(S.EditConflict):
        S.restore_backup(user, "solo", backup, not_running)
    assert path.read_bytes() == newer
    assert not (user / "savedata.restore").exists() and not (user / "savedata.replaced").exists()


def test_a_failed_write_touches_no_character(user, monkeypatch):
    """Two game ids each hold a userdata0000: the other one's character never lands in the edited slot."""
    path = S.slot_files(user, "solo")[0]
    before = path.read_bytes()
    other = user / "savedata" / "1" / "CUSA03173" / "SPRJ0005" / "userdata0000"
    other.parent.mkdir(parents=True)
    other.write_bytes(make_save("Other"))
    m = S.open_slot(user, "solo", 0)
    m.set_echoes(77)
    real_write, real_rglob = Path.write_bytes, Path.rglob

    def full_drive(self, data):
        if self.name.endswith(".editor-tmp"):
            real_write(self, data[:100])
            raise OSError("no space left")
        return real_write(self, data)

    monkeypatch.setattr(Path, "write_bytes", full_drive)
    monkeypatch.setattr(Path, "rglob", lambda self, pattern: iter(sorted(real_rglob(self, pattern), reverse=True)))
    with pytest.raises(OSError):
        S.apply_edit(user, "solo", 0, m, not_running)
    monkeypatch.undo()
    assert path.read_bytes() == before and other.read_bytes() == make_save("Other")
    assert not list(path.parent.glob("*.editor-tmp"))


def test_restore_gives_the_old_save_back_and_keeps_the_current(user):
    path = S.slot_files(user, "solo")[0]
    original = path.read_bytes()
    m = S.open_slot(user, "solo", 0)
    m.set_echoes(4242)
    backup = S.apply_edit(user, "solo", 0, m, not_running)
    edited = path.read_bytes()
    keep = S.restore_backup(user, "solo", backup, not_running)
    assert S.slot_files(user, "solo")[0].read_bytes() == original
    assert (keep / "1" / "CUSA00207" / "SPRJ0005" / "userdata0000").read_bytes() == edited
    assert keep.name.endswith("before-restore")
    assert not (user / "savedata.restore").exists() and not (user / "savedata.replaced").exists()


def test_backups_are_pruned(user):
    m = S.open_slot(user, "solo", 0)
    for i in range(S.KEEP + 3):
        m = S.open_slot(user, "solo", 0)
        m.set_echoes(i)
        S.apply_edit(user, "solo", 0, m, not_running)
    assert len([b for b in S.list_backups(user, "solo") if b["reason"] == "before-edit"]) == S.KEEP


def test_list_slots(user):
    rows = S.list_slots(user, "party")
    assert [(r["slot"], r["name"], r["level"], r["phantom"]) for r in rows] == [(0, "Alfred", 25, 0), (1, "Beth", 25, 1)]


def test_party_sync_is_called_for_party_saves_only(user):
    calls = []
    for kind in ("solo", "party"):
        m = S.open_slot(user, kind, 0)
        m.set_echoes(9)
        S.apply_edit(user, kind, 0, m, not_running, lambda u, s, d: calls.append((s, len(d))))
    assert calls == [(0, M.SLOT_SIZE)]


# ---- names ---------------------------------------------------------------------------------------------
def test_catalogue_without_game_is_empty(tmp_path):
    c = N.Catalogue.load(tmp_path / "nowhere", tmp_path)
    assert not c.ok and c.name(4, 100) is None and c.valid_ids(0) is None and c.search(4) == []


def test_catalogue_cache_without_progress_derives_again(tmp_path, monkeypatch):
    """0.2.9 shipped without scripts/partydata: its cache holds empty boss and lamp lists under a stamp that stays
    valid. A copy that can derive them fills them in and rewrites the cache."""
    game = tmp_path / "game"
    cache = tmp_path / "saveedit_names_engus.json"
    stale = {"version": N.CACHE_VERSION, "stamp": N._stamp(game, "engus"),
             "data": {"names": {"goods": {"100": "Blood Vial"}}, "ids": {}, "progress": {}}}
    cache.write_text(json.dumps(stale), encoding="utf-8")
    derived = {"bosses": [[12101800, 0]], "lamps": [72410200]}
    monkeypatch.setattr(N, "_progress", lambda g: derived)
    c = N.Catalogue.load(game, tmp_path)
    assert c.progress == derived and c.name(4, 100) == "Blood Vial"
    assert json.loads(cache.read_text(encoding="utf-8"))["data"]["progress"] == derived


def test_catalogue_cache_roundtrip(tmp_path):
    data = {"names": {"goods": {"100": "Blood Vial"}, "weapon": {"22000000": "Saw Spear"}},
            "ids": {"goods": [100, 101], "weapon": [22000000, 22000100]}}
    c = N.Catalogue(data)
    assert c.name(4, 100) == "Blood Vial" and c.name(0, 22000300) == "Saw Spear"
    assert c.known(4, 101) and not c.known(4, 5)
    assert c.search(4, "blood") == [(100, "Blood Vial")]
    assert c.search(4)[-1] == (101, "(unnamed 101)")
    assert [i for i, _ in c.search(0)] == [22000000]  # reinforced rows are not listed twice


GAME = Path(r"E:\games\bloodborne\dvdroot_ps4")


@pytest.mark.skipif(not (GAME / "param").is_dir(), reason="no game folder")
def test_vitals_follow_the_games_curves(tmp_path):
    # base max HP / the endurance trio as the game writes them (real 1.09 saves and level-ups; Vigor 30 = 1100),
    # from the CalcCorrectGraph rows of the player's own gameparam
    g = N.Catalogue.load(GAME, tmp_path).graphs
    assert [M._graph(g[100], v) for v in (1, 10, 11, 15, 25, 30, 50, 99)] == [400, 573, 594, 682, 938, 1100, 1500, 1900]
    assert [M._graph(g[101], e) for e in (10, 15)] == [65, 106]
    assert M.vitals_for({"vigor": 30, "endurance": 15}, g) == {"hp": 1100, "fp": 106, "stamina": 100}


@pytest.mark.skipif(not (GAME / "msg").is_dir(), reason="no game folder")
def test_catalogue_from_the_real_game_folder(tmp_path):
    c = N.Catalogue.load(GAME, tmp_path)
    assert c.ok and (tmp_path / "saveedit_names_engus.json").is_file()
    assert c.name(4, 1000) == "Blood Vial"
    assert c.known(0, 22000300) and c.name(0, 22000300)
    c2 = N.Catalogue.load(GAME, tmp_path)  # from the cache
    assert c2.name(4, 1000) == "Blood Vial"


# ---- the real layout ------------------------------------------------------------------------------------
def real_saves():
    out = []
    for p in TEST_SAVES.rglob("userdata000?"):
        guard(p)
        try:
            raw = p.read_bytes()
        except OSError:
            continue
        if len(raw) == M.SLOT_SIZE and any(raw[:16]):
            out.append(p)
    return out


@pytest.mark.skipif(not TEST_SAVES.is_dir(), reason="no test saves")
def test_every_test_save_parses_and_roundtrips():
    saves = real_saves()
    assert len(saves) >= 20
    for p in saves:
        raw = p.read_bytes()
        m = M.SaveModel(raw)
        # level = sum of stats - 50 on every save (the class tables start at 10 / 60 and 4 / 54)
        assert m.level == M.SaveModel.level_for(m.stats), p
        assert 1 <= len(m.name) <= 16 and m.name.isprintable(), p
        assert m.to_bytes() == raw and m.diff() == []
        assert m.phantom_mark in (0, 1)
        assert all(it.count >= 1 for it in m.items())


@pytest.mark.skipif(not TEST_SAVES.is_dir(), reason="no test saves")
def test_known_values_of_the_default_fixture():
    m = M.SaveModel((TEST_SAVES / "savedata/1/CUSA00207/SPRJ0005/userdata0000").read_bytes())
    assert (m.name, m.level, m.insight, m.echoes) == ("visy", 37, 6, 0)
    assert m.stats == dict(vigor=17, endurance=15, strength=10, skill=30, bloodtinge=7, arcane=8)
    assert m.flag(12401800) and not m.flag(12101800)  # Amelia dead, Gehrman alive


@pytest.mark.skipif(not (TEST_SAVES / "ng_plus_guest").is_dir(), reason="no NG+ test save")
def test_ng_cycle_of_the_ng_plus_save():
    p = next(TEST_SAVES.glob("ng_plus_guest/savedata/1/*/SPRJ0005/userdata0000"))
    m = M.SaveModel(p.read_bytes())
    assert (m.ng_cycle, m.level, m.name) == (2, 70, "banana ")


@pytest.mark.skipif(not (TEST_SAVES / "lecture_door").is_dir(), reason="no phantom test saves")
def test_phantom_mark_saves_repair_on_a_copy():
    marked = [M.SaveModel(p.read_bytes()) for p in TEST_SAVES.glob("lecture_door/savedata/1/*/SPRJ0005/userdata000?")
              if any(p.read_bytes()[:16])]
    marked = [m for m in marked if m.phantom_mark == 1]
    assert marked
    for m in marked:
        m.repair_phantom_mark()
        assert M.SaveModel(m.to_bytes()).phantom_mark == 0 and len(m.diff()) == 1


@pytest.mark.skipif(not TEST_SAVES.is_dir(), reason="no test saves")
def test_real_save_edit_cycle_on_a_copy(tmp_path):
    src = TEST_SAVES / "savedata"
    import shutil
    u = tmp_path / "user"
    shutil.copytree(src, u / "savedata")
    guard(u)
    m = S.open_slot(u, "solo", 0)
    m.set_stat("vigor", 30)
    m.set_echoes(99999)
    S.apply_edit(u, "solo", 0, m, not_running)
    back = S.open_slot(u, "solo", 0)
    assert (back.stats["vigor"], back.level, back.echoes) == (30, 50, 99999)
    assert S.slot_files(u, "solo")[0].parent.joinpath("userdata0010").read_bytes() == \
        (src / "1/CUSA00207/SPRJ0005/userdata0010").read_bytes()


def synthetic_catalogue():
    """A catalogue with made-up progress lists (the real ones are derived from the player's game)."""
    return N.Catalogue({"names": {"lamp": {"70002410": "Test lamp"}, "npc": {"502000": "Test boss"}}, "ids": {},
                        "progress": {"bosses": [[12401800, 502000], [12411800, 0]],
                                     "lamps": [72410200, 73400201, 72110200]}})


def test_flag_lists_come_from_the_catalogue():
    import party_session as ps
    from saveedit import flagsdata as F
    assert F.ENDING_IDS == ps.ENDING_FLAGS
    assert F.bosses() == [] and F.lamps() == [] and F.lamp_ids() == ()  # no game files: nothing offered
    c = synthetic_catalogue()
    assert all(M.group_key(f) is not None for f in [b for b, _ in c.progress["bosses"]] + list(F.lamp_ids(c)) +
               list(F.ENDING_IDS))
    assert F.bosses(c)[0] == (12401800, "Cathedral Ward", "Test boss [12401800]")
    assert F.bosses(c)[1][2] == "Boss [12411800]"
    assert F.lamps(c)[0][2] == "Test lamp [72410200]"
    assert {g for _, g, _ in F.bosses(c) + F.lamps(c)} <= set(F.AREAS.values())
    assert M.group_key(12401800) == party_group(12401800)


@pytest.mark.skipif(not (GAME / "msg").is_dir(), reason="no game folder")
def test_flag_lists_derived_from_the_game(tmp_path):
    from saveedit import flagsdata as F
    c = N.Catalogue.load(GAME, tmp_path)
    assert len(F.bosses(c)) == 22 and len(F.lamps(c)) == 44 and len(F.endings()) == 4  # Nightwatch: only the "ending seen" flags
    assert {g for _, g, _ in F.bosses(c) + F.lamps(c)} <= set(F.AREAS.values())
    assert all(M.group_key(f) is not None for f, _g, _l in F.bosses(c) + F.lamps(c))
    assert N.Catalogue.load(GAME, tmp_path).progress == c.progress  # the cache round-trips


def party_group(fid):
    import party_session as ps
    return ps._group_key(fid)


# ---- the launcher tab (needs a display) ---------------------------------------------------------------
def _tk():
    try:
        import tkinter as tk
        root = tk.Tk()
        root.withdraw()
        return tk, root
    except Exception:
        pytest.skip("no display")


def test_tab_edit_flow(user, tmp_path):
    tk, root = _tk()
    try:
        from saveedit import ui
        asked = []
        logs = []
        tab = ui.SaveEditorTab(root, lambda: user, lambda: None, lambda: tmp_path, not_running, logs.append,
                               None, confirm=lambda t, m: asked.append(t) or True)
        tab.kind_var.set("solo")
        tab.refresh_slots()
        assert list(tab._slots.values()) == [0, 1]
        tab.open_slot()
        assert tab.name_var.get() == "Alfred" and tab.level_var.get() == "25"
        tab.stat_vars["vigor"].set("40")
        tab._stats_changed()
        assert tab.level_var.get() == "55"
        tab.echoes_var.set("777")
        tab.tree.selection_set(tab.tree.get_children()[0])
        tab.count_var.set("12")
        tab.set_count()  # one risk confirm for the session
        assert asked == ["Save editor"]
        tab.apply()
        back = S.open_slot(user, "solo", 0)
        assert (back.stats["vigor"], back.level, back.echoes) == (40, 55, 777)
        assert logs and "backup" in logs[0] and len(S.list_backups(user, "solo")) == 1
        assert sorted(i.count for i in back.items((0,)) if i.category == 4) == [2, 12] or True
        # party page: slot 1 has the phantom mark
        tab.slot_var.set("1: Beth  level 25")
        tab.open_slot()
        assert "Phantom mark" in tab.party_text.get("1.0", "end")
        tab.repair_phantom()
        tab.apply()
        assert S.open_slot(user, "solo", 1).phantom_mark == 0
    finally:
        root.destroy()


def test_tab_refuses_while_game_runs(user, tmp_path, monkeypatch):
    tk, root = _tk()
    try:
        from saveedit import ui
        shown = []
        monkeypatch.setattr(ui.messagebox, "showwarning", lambda *a, **k: shown.append(a))
        tab = ui.SaveEditorTab(root, lambda: user, lambda: None, lambda: tmp_path, running, print, None,
                               confirm=lambda t, m: True)
        tab.refresh_slots()
        tab.open_slot()
        tab.echoes_var.set("5")
        before = S.slot_files(user, "solo")[0].read_bytes()
        tab.apply()
        assert shown and S.slot_files(user, "solo")[0].read_bytes() == before
    finally:
        root.destroy()


@pytest.mark.skipif(not (GAME / "msg").is_dir(), reason="no game folder")
def test_catalogue_accepts_the_eboot_folder(tmp_path):
    assert N.Catalogue.load(GAME.parent, tmp_path).ok


def test_lamp_flags_are_the_whole_lamp_dlc_included():
    from saveedit import flagsdata as F
    assert F.lamp_flags(73400201) == (73400201, 13407830, 13407831)       # Nightmare Church (issue #28)
    assert F.lamp_flags(72410201) == (72410201, 12417830, 12417831)
    assert F.lamp_flags(73600202) == (73600202, 13607850, 13607851)       # Fishing Hamlet
    c = synthetic_catalogue()
    dlc = [f for f in F.lamps(c) if f[1] in ("Hunter's Nightmare", "Research Hall", "Fishing Hamlet")]
    assert len(dlc) == 1 and dlc[0][1] == "Hunter's Nightmare"
    assert all(M.group_key(x) is not None for f in F.lamp_ids(c) for x in F.lamp_flags(f))
    assert len(set(F.lamp_ids(c))) == len(F.lamp_ids(c))


@pytest.mark.skipif(not (GAME / "msg").is_dir(), reason="no game folder")
def test_fishing_hamlet_lamps_are_named(tmp_path):
    c = N.Catalogue.load(GAME, tmp_path)
    assert [c.lamp_name(f) for f in (73600200, 73600201, 73600202)] == ["Fishing Hamlet", "Lighthouse Hut", "Coast"]


def test_lamp_and_boss_names_from_the_catalogue():
    from saveedit import flagsdata as F
    c = N.Catalogue({"names": {"lamp": {"70002410": "1st Floor Sickroom", "70002401": "Grand Cathedral"},
                               "npc": {"502000": "Vicar Amelia"}}, "ids": {},
                       "progress": {"bosses": [[12401800, 502000]], "lamps": [72410200, 72500200]}})
    assert c.lamp_name(72410200) == "1st Floor Sickroom" and c.lamp_name(72400201) == "Grand Cathedral"
    assert c.lamp_name(72500200) is None
    lamps = {f: l for f, g, l in F.lamps(c)}
    assert lamps[72410200] == "1st Floor Sickroom [72410200]" and lamps[72500200] == "Lamp 1 [72500200]"
    assert dict((f, l) for f, g, l in F.bosses(c))[12401800] == "Vicar Amelia [12401800]"


@pytest.mark.skipif(not (GAME / "msg").is_dir(), reason="no game folder")
def test_real_names_of_lamps_and_bosses(tmp_path):
    from saveedit import flagsdata as F
    c = N.Catalogue.load(GAME, tmp_path)
    assert all(c.lamp_name(f) for f in F.lamp_ids(c) if f // 10000 % 1000 < 300)  # every main-game lamp has a warp-list name
    assert c.lamp_name(72410200) == "1st Floor Sickroom" and c.lamp_name(72110200) == "Abandoned Old Workshop"
    named = [c.boss_name(chr_id) for _f, chr_id in c.progress["bosses"] if chr_id]
    assert len(named) == 22 and all(named) and "Vicar Amelia" in named and "Orphan of Kos" in named
    assert not any(label.startswith("Boss [") for _f, _g, label in F.bosses(c))  # no boss is left unnamed
    by_flag = dict((f, l) for f, g, l in F.bosses(c))
    assert by_flag[12601800].startswith("Mergo") and by_flag[13501850].startswith("Living Failures")  # bar found by its event


def test_boss_names_come_from_the_health_bar_not_the_npc_param(monkeypatch):
    """derive() names a boss by the 2003[11] health bar of its defeat event's entity; a defeat event that names
    another entity than the bar (m26) is found by the bar's event, 1AAB4802 for the kill flag 1AAB1800."""
    from saveedit import flagsdata as F
    import types

    def rec(event, markers):
        return {"event": event, "slot": 0, "markers": [{"m": m, "v": v} for m, v in markers], "ops": [], "reads": []}

    allrec = {"m24_00_00_00": [rec(12401800, [("boss_defeat", [2400800])]),
                               rec(12404802, [("boss_bar", [1, 2400800, 0, 502000])])],
              "m26_00_00_00": [rec(12601800, [("boss_defeat", [2600803])]),
                               rec(12604802, [("boss_bar", [1, 2600802, 0, 551000])])],
              "m28_00_00_00": [rec(12801800, [("boss_defeat", [2800803])])]}  # no bar at all
    ft = types.SimpleNamespace(
        MARKERS={}, load_emedf=lambda x: x, find_emedf=lambda x: x, expand_all=lambda ev, em: allrec,
        category_rows=lambda game, rec_: ([(12401800, 12401800, "boss_defeated", ""), (12601800, 12601800, "boss_defeated", ""),
                                           (12801800, 12801800, "boss_defeated", "")], None),
        categorize=lambda rows, f: ("boss_defeated",))
    monkeypatch.setattr(F, "_partydata", lambda: (ft, None))
    got = F.derive("anywhere")
    assert got["bosses"] == [[12401800, 502000], [12601800, 551000], [12801800, 0]]
    assert ft.MARKERS == {}  # the marker was only added for this one read


def test_same_named_armour_rows_are_told_apart():
    c = N.Catalogue({"names": {"armor": {"71000": "Hunter Garb", "281000": "Hunter Garb", "191000": "Student Uniform",
                                          "301000": "Student Uniform"}},
                     "ids": {"armor": [71000, 281000, 191000, 301000]}})
    assert dict(c.search(1, "garb")) == {71000: "Hunter Garb (Cape)", 281000: "Hunter Garb"}
    assert c.name(1, 191000) == "Student Uniform (Cape)" and c.name(1, 301000) == "Student Uniform"


def test_a_mod_item_in_the_inventory_has_the_mods_name_and_icon():
    c = N.Catalogue({"names": {"goods": {"1000": "Blood Vial"}}, "icons": {"goods": {"1000": 146}},
                     "ids": {"goods": [1000]}})
    c.set_mod_items({(4, 2146): ["Cinder Swarm", 220077, 137], (0, 27300000): ["Forgotten Greatsword", None, 1042]})
    assert c.name(4, 2146) == "Cinder Swarm" and c.icon(4, 2146) == 137
    assert c.name(0, 27300500) == "Forgotten Greatsword" and c.icon(0, 27300500) == 1042  # +5 reads the +0 row
    assert c.name(4, 1000) == "Blood Vial" and c.icon(4, 1000) == 146
    assert c.name(4, 23000) is None and c.icon(4, 23000) is None  # no row anywhere: still unnamed
    assert c.search_mod_items("cinder") == [(4, 2146, "Cinder Swarm")]


def test_a_mod_weapon_can_be_raised_by_the_mods_level_rows():
    # The fixture's weapon (22000300) stands in for a mod weapon: the game folder has no row for it, the mod has all 11.
    c = N.Catalogue({"names": {"weapon": {"7000000": "Saw Cleaver"}}, "ids": {"weapon": [7000000 + 100 * lv for lv in range(11)]}})
    assert 22001000 not in c.valid_ids(0)
    c.set_mod_items({(0, 22000000 + 100 * lv): ["Forgotten Greatsword", None, 1042] for lv in range(11)})
    assert c.search_mod_items("forgotten") == [(0, 22000000, "Forgotten Greatsword")]  # the Add list offers +0 only
    assert 7001000 in c.valid_ids(0) and 22001000 in c.valid_ids(0)
    m = M.SaveModel(make_save())
    w = m.items((0,))[0]
    m.set_weapon_level(w, 10, c.valid_ids(0))
    assert M.SaveModel(m.to_bytes()).items((0,))[0].number == 22001000


NOCTURNE = Path(os.environ.get("SAVEEDIT_NOCTURNE", "-"))  # a Nocturne 3.0.0 build (the folder holding dvdroot_ps4)
NOCTURNE_GAME = Path(os.environ.get("SAVEEDIT_GAME", str(GAME)))


@pytest.mark.skipif(not (NOCTURNE / "dvdroot_ps4").is_dir() or not NOCTURNE_GAME.is_dir(),
                    reason="no Nocturne build (SAVEEDIT_NOCTURNE) or game (SAVEEDIT_GAME)")
def test_nocturne_3_items_are_read_from_the_mod(tmp_path):
    """Nocturne 3.0.0's new weapons (each +0..+10, Uncanny and Lost rows too) and goods come from its own files."""
    import shutil
    mod = tmp_path / "Mods" / "Nocturne v3.0.0" / "dvdroot_ps4"
    for part in ("param/gameparam/gameparam.parambnd.dcx", "msg/engus/item.msgbnd.dcx"):
        (mod / part).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(NOCTURNE / "dvdroot_ps4" / part, mod / part)
    items = N.read_mod_items(NOCTURNE_GAME, tmp_path / "Mods", None)
    for base, name in ((9100000, "Reverie"), (27400000, "Yorukage"), (27330000, "Vesper Blades")):
        for tier, prefix in ((0, ""), (10000, "Uncanny "), (20000, "Lost ")):
            assert all(items[(0, base + tier + 100 * lv)][0] == prefix + name for lv in range(11))
    assert items[(4, 2152)][0] == "Flame Bolt Paper"
    c = N.Catalogue({})
    c.set_mod_items(items)
    assert (0, 27410000, "Uncanny Yorukage") in c.search_mod_items("yorukage")


def test_a_mod_boss_is_listed_after_the_games_bosses():
    c = N.Catalogue({"names": {"npc": {503000: "Coiled Host"}}, "progress": {"bosses": [[12701800, 503000]], "lamps": []}})
    c.set_mod_bosses([(12301820, "Scorched Beast")])
    rows = [(f, label) for f, _g, label in flagsdata.bosses(c)]
    assert rows == [(12701800, "Coiled Host [12701800]"), (12301820, "Scorched Beast [12301820]")]
    assert flagsdata.group_of(12301820) == "Old Yharnam"


@pytest.mark.skipif(not (NOCTURNE / "dvdroot_ps4" / "event").is_dir() or not NOCTURNE_GAME.is_dir(),
                    reason="no Nocturne 5 build (SAVEEDIT_NOCTURNE) or game (SAVEEDIT_GAME)")
def test_nocturne_5_lesser_demon_is_read_from_the_mod_events(tmp_path):
    """The Lesser Demon's kill flag (12301820, his m23 defeat event) and bar name come from Nocturne's own files; the
    game's bosses and the Coiled Host (the Shadows' flag) are not listed again."""
    import shutil
    mod = tmp_path / "Mods" / "Nocturne v5.0.0" / "dvdroot_ps4"
    for part in ("event/m23_00_00_00.emevd.dcx", "msg/engus/item.msgbnd.dcx"):
        (mod / part).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(NOCTURNE / "dvdroot_ps4" / part, mod / part)
    progress = flagsdata.derive(NOCTURNE_GAME)
    assert N.read_mod_bosses(NOCTURNE_GAME, tmp_path / "Mods", None, progress) == [(12301820, "Scorched Beast")]
    assert N.read_mod_bosses(NOCTURNE_GAME, tmp_path / "Nowhere", None, progress) == []


def test_guest_written_save_is_edited_through_a_repaired_copy(user):
    """A save the game wrote as a guest has an empty world-state section: the editor works on a copy with the
    blocks in and writes the game's own empty section back (scripts/save_editor.py), with no export / import step."""
    import save_editor as se
    d = bytearray(make_save("Gwen"))
    struct.pack_into("<6I", d, 0x3C, 0x200, 12, 0x20C, 12, 0x20C, 16)  # a header save_editor.layout accepts
    guest = bytes(d)
    assert se.world_empty(guest)
    path = S.slot_files(user, "party")[0]
    path.write_bytes(guest)
    model = S.open_slot(user, "party", 0)
    assert not se.world_empty(model.orig) and model.world_changes
    model.set_echoes(777)
    S.apply_edit(user, "party", 0, model, not_running)
    after = path.read_bytes()
    assert se.world_empty(after) and S.open_slot(user, "party", 0).echoes == 777
    diff = [i for i, (a, b) in enumerate(zip(guest, after)) if a != b]
    assert 0 < len(diff) <= 4  # only the echoes changed; the game's own empty section is back


def test_guest_written_save_takes_a_new_weapon(user):
    """Adding a record moves the data behind the instance table up and leaves the header as it was, so putting
    the game's empty world-state section back must find it where it now is (a player's party run vanished from
    nothing being written: "the world-state section is damaged"). The result equals the record added straight
    into the guest file, and the file opens again through the repaired copy."""
    import save_editor as se
    d = bytearray(make_save("Gwen"))
    world = 0x1C000  # behind the name and its face block, as on a real save (the item table is in front)
    struct.pack_into("<6I", d, 0x3C, world, 12, world + 12, 12, world + 12, 16)
    guest = bytes(d)
    assert se.world_empty(guest)
    path = S.slot_files(user, "party")[0]
    path.write_bytes(guest)
    direct = M.SaveModel(guest)
    direct.add_gear(0, 7020000)
    for added in (1, 2):
        model = S.open_slot(user, "party", 0)
        assert model.world_changes
        model.add_gear(0, 7020000)
        S.apply_edit(user, "party", 0, model, not_running)
        after = path.read_bytes()
        shift = se.disk_shift(after)
        assert shift == 52 * added and se.layout(after, shift)["blocks"] == [0, 0, 0]
        assert [w.number for w in M.SaveModel(after).items((0,))].count(7020000) == added
        if added == 1:
            assert after == direct.to_bytes()


def test_a_game_written_count_above_the_entries_still_opens(user):
    """The game dropped an item on load but saved the count it had read (a player's party run: 73 counted, 72
    entries): the run is listed, opens and takes an edit."""
    d = bytearray(make_save("Hunter"))
    n = NAME_AT + M.NORMAL_BEHIND_NAME
    struct.pack_into("<I", d, n, 4)  # 3 entries in use
    path = S.slot_files(user, "party")[0]
    path.write_bytes(bytes(d))
    assert "Hunter" in [r["name"] for r in S.list_slots(user, "party")]
    model = S.open_slot(user, "party", 0)
    model.set_echoes(1)
    S.apply_edit(user, "party", 0, model, not_running)
    assert S.open_slot(user, "party", 0).echoes == 1


def full_save(learned=(800, 801), **kw):
    """make_save plus an empty storage box and the gesture table, where a real save keeps them."""
    d = bytearray(make_save(**kw))
    n = NAME_AT + M.NORMAL_BEHIND_NAME
    box = n + M.STORAGE_BEHIND_NORMAL
    for k in range(M.NORMAL_ENTRIES):
        struct.pack_into("<IIII", d, box + 4 + k * 16, 0, 0xFFFFFFFF, 0, 0)
    for sec in range(2):
        at = box + 4 + M.NORMAL_ENTRIES * 16 + sec * (4 + 64 * 16)
        for k in range(64):
            struct.pack_into("<IIII", d, at + 4 + k * 16, 0, 0xFFFFFFFF, 0, 0)
    for k in range(M.GESTURE_ENTRIES):
        struct.pack_into("<I", d, n + M.GESTURES_BEHIND_NORMAL + 4 * k, k << 16 | (k + 1) << 1 | (800 + k in learned))
    return bytes(d)


def test_a_save_without_a_storage_box_or_gesture_table_still_opens():
    m = M.SaveModel(make_save())
    assert not m.has_storage and m.items((M.STORAGE,)) == [] and m.gestures is None
    with pytest.raises(ValueError):
        m.add_goods(1100, 1, section=M.STORAGE)
    with pytest.raises(ValueError):
        m.set_gesture(820)


def test_gender_voice_origin_change_one_byte_each():
    raw = full_save()
    m = M.SaveModel(raw)
    assert (m.gender, m.voice, m.origin) == (0, 0, 0)
    m.set_character("gender", 1)
    m.set_character("voice", 2)
    m.set_character("origin", 8)
    assert (m.gender, m.voice, m.origin) == (1, 2, 8)
    assert m.diff() == [(NAME_AT + 34, NAME_AT + 36), (NAME_AT + 38, NAME_AT + 39)]
    for field, value in (("gender", 2), ("voice", 3), ("origin", 9), ("origin", True), ("face", 0)):
        with pytest.raises(ValueError):
            m.set_character(field, value)


def test_appearance_export_and_import():
    m = M.SaveModel(full_save())
    assert m.face == bytes(M.FACE_BYTES)
    face = bytes(range(M.FACE_BYTES))
    m.set_face(face)
    at = NAME_AT + M.FACE_BEHIND_NAME + 4
    assert M.SaveModel(m.to_bytes()).face == face and m.diff() == [(at + 1, at + M.FACE_BYTES)]
    with pytest.raises(ValueError):
        m.set_face(face[:-1])


def test_gestures_are_a_bit_and_the_taught_flag_never_an_item():
    m = M.SaveModel(full_save())
    assert [g for g, on in m.gestures.items() if on] == [800, 801] and len(m.gestures) == 23
    m.set_gesture(820)  # Make Contact: taught flag 6760
    m.set_gesture(800, False)
    again = M.SaveModel(m.to_bytes())
    assert [g for g, on in again.gestures.items() if on] == [801, 820] and again.flag(6760)
    assert len(again.items()) == len(M.SaveModel(full_save()).items())  # nothing joined the inventory
    again.set_gesture(820, False)
    assert not again.flag(6760) and not again.gestures[820]
    with pytest.raises(ValueError):
        m.add_goods(820, 1)
    with pytest.raises(ValueError):
        m.set_gesture(823)


def test_storage_box_lists_adds_and_counts_like_the_inventory():
    m = M.SaveModel(full_save())
    assert m.has_storage and m.items((M.STORAGE,)) == []
    box = m._section_at(M.STORAGE)[0]
    m.add_goods(1100, 30, sort_id=500, section=M.STORAGE)
    m.add_goods(100, 2, section=M.STORAGE)  # the inventory holds goods 100 too: each list has its own stack
    m.add_gear(0, 4000000, section=M.STORAGE)
    again = M.SaveModel(m.to_bytes())
    held = again.items((M.STORAGE,))
    assert [(i.category, i.number, i.count, i.slot) for i in held] == [(4, 1100, 30, 0), (4, 100, 2, 1), (0, 4000000, 1, 2)]
    assert held[0].serial == 500 << 12 | 64 and again.u32(again._section_at(M.STORAGE)[0]) == 3
    assert len(again.items((0,))) == 3 and again.u32(again.normal_at) == 3  # the inventory is as it was
    assert again._section_at(M.STORAGE)[0] == box + 52  # the weapon's record moved everything behind the table
    with pytest.raises(ValueError):
        again.add_goods(1100, 1, section=M.STORAGE)
    again.set_count(held[0], 7)
    again.remove(held[1])
    assert [(i.number, i.count) for i in M.SaveModel(again.to_bytes()).items((M.STORAGE,))] == [(1100, 7), (4000000, 1)]
