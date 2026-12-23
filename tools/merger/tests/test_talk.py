"""Talk scripts (.esd) on a small made-up menu: what each mod adds or changes is there after the merge, every menu row
leads where it led in its mod, and what cannot stand together is a named conflict. The merged script is played by a
small interpreter of its own (Player), not read with the merger's rules."""
import itertools
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
from common import MergeError, Report, containers
from esd_layout import read_script, write_script
from merge_any import describe, kind_of, merge_payload

MAIN, MENU, NEW = 1, 0x7fffffff, 0x7ffffffe
HEADER = bytearray(0x6c)
struct.pack_into("<4s5i", HEADER, 0, b"fsSL", 1, 2, 2, 0x54, 0)


def num(n):
    return bytes([n + 64]) if -64 <= n < 64 else b"\x82" + struct.pack("<i", n)


def call(function, *args):
    return num(function) + b"".join(args) + bytes([0x84 + len(args)])


def eq(left, n):
    return left + num(n) + b"\x95"


END, ALWAYS, PICK, KEEP, KEPT = b"\xa1", num(1), call(23), b"\xa7", b"\xaf"
CLOSED = eq(call(53), 0)
RAN = b"\xb9\xba\x96"  # the called group has come back


def flag(n):
    return eq(call(15, num(n)), 1)


def to(target, test=ALWAYS, commands=(), below=()):
    return target, tuple(commands), tuple(below), test + END


def do(command, *args, bank=1):
    return bank, command, tuple(num(a) + END for a in args)


def row(number, text):
    return do(19, number, text, -1)


def on(n, value=1):
    return do(11, n, value)


def state(entry, *conditions, loop=()):
    return [tuple(conditions), tuple(entry), (), tuple(loop)]


LEAVE = row(50, 500)
BACK = to(None, commands=[do(-1, 0, bank=7)])


def base():
    """{group: states}: 2 lists the rows, 3 shows them and reads the pick; rows 1, 2 turn on flags 1001, 1002."""
    return {
        MAIN: [state([], to(1)), state([do(MENU, bank=6)], to(None, RAN, below=[to(0)]))],
        MENU: [state([], to(1)),
               state([do(20)], to(2)),
               state([row(1, 100), row(2, 200), LEAVE], to(3)),
               state([do(10, 0, 0, 0)], to(7, eq(PICK + KEEP, 0) + eq(KEPT, 50) + b"\x99" + CLOSED + b"\x99"),
                     to(4, eq(KEPT, 1)), to(5, eq(KEPT, 2))),
               state([on(1001)], to(1)),
               state([on(1002)], to(6)),
               state([on(1003)], to(1)),
               state([], BACK)]}


def pack(groups, name="t990000\0"):
    return write_script((bytes(HEADER), bytes(range(24)), name.encode("utf-16-le"),
                         [(g, [(i, *map(tuple, s)) for i, s in enumerate(states)]) for g, states in groups.items()]))


def with_row(number, text, mark, gate=None, leave_last=False, first=False):
    """A mod's menu entry: a row, a test of the pick, and a state that turns on flag `mark`. `gate`: the row stands
    behind this flag, in states of its own. `leave_last`: Leave moves behind it, as editors do."""
    groups = base()
    states = groups[MENU]
    states.append(state([on(mark)], to(1)))
    target = len(states) - 1
    tests = list(states[3][0])
    tests.insert(0 if first else 1, to(target, eq(PICK if first else KEPT, number)))
    states[3][0] = tuple(tests)
    if gate is None:
        states[2][1] = (row(1, 100), row(2, 200), row(number, text), LEAVE)
        return groups
    n = len(states)
    end = n + 2 if leave_last else 3
    states += [state([], to(n + 1, flag(gate)), to(end)), state([row(number, text)], to(end))]
    states[2][0] = (to(n),)
    if leave_last:
        states.append(state([LEAVE], to(3)))
        states[2][1] = (row(1, 100), row(2, 200))
    return groups


def recompiled(groups, without=None):
    """The script as a text compiler writes it: no registers, plain transitions, no name. `without`: a state of the
    menu that is taken out (its one transition takes its place), with the states behind it numbered anew."""
    def plain(conditions, number):
        out = []
        for target, commands, below, test in conditions:
            if len(below) == 1 and below[0][3] == ALWAYS + END:
                target, commands = below[0][:2]
            out.append((number(target), commands, (), test.replace(KEEP, b"").replace(KEPT, PICK)))
        return tuple(out)

    result = {}
    for g, states in groups.items():
        gone = without if g == MENU else None
        after = states[gone][0][0][0] if gone is not None else None

        def number(target):
            target = after if target is not None and target == gone else target
            return target if target is None or gone is None or target < gone else target - 1
        result[g] = [[plain(s[0], number), *s[1:]] for i, s in enumerate(states) if i != gone]
    return pack(result, name="")


class Player:
    """Runs a script: the flags that are on decide its tests."""

    def __init__(self, data):
        self.groups = {gid: states for gid, states in read_script(data)[3]}

    def value(self, code, flags, pick, kept):
        stack, at = [], 0
        while code[at] != 0xa1:
            op = code[at]
            at += 1
            if op < 0x80:
                stack.append(op - 64)
            elif op == 0x82:
                stack.append(struct.unpack_from("<i", code, at)[0])
                at += 4
            elif op in (0x84, 0x85):
                arg = stack.pop() if op == 0x85 else None
                stack.append({23: pick, 15: int(arg in flags), 53: 1}[stack.pop()])
            elif op == 0xa7:
                kept[0] = stack[-1]
            elif op == 0xaf:
                stack.append(kept[0])
            elif op in (0xb9, 0xba):
                stack.append(op)
            else:
                b, a = stack.pop(), stack.pop()
                stack.append(int({0x95: a == b, 0x96: a != b, 0x98: a and b, 0x99: a or b}[op]))
        return stack[0]

    def step(self, group, i, flags, pick=0):
        """(the next state, or None; the flags state i turns on)."""
        _, conditions, entry, *_ = self.groups[group][i]
        kept = {}
        turned = [self.value(c[2][0], (), 0, {}) for c in entry if c[:2] == (1, 11)]
        for target, _, below, code in conditions:
            if self.value(code, flags, pick, kept):
                return target if not below else below[0][0], turned
        return None, turned

    def menu(self, flags=(), group=MENU):
        """The rows shown, in order, and the state that shows them: [(number, text)], state."""
        rows, i = [], 0
        for _ in range(40):
            for bank, command, args in self.groups[group][i][2]:
                if (bank, command) == (1, 20):
                    rows = []
                elif (bank, command) == (1, 19):
                    rows.append(tuple(self.value(a, (), 0, {}) for a in args[:2]))
                elif (bank, command) == (1, 10):
                    return rows, i
            i = self.step(group, i, flags)[0]
        raise AssertionError("the menu never opens")

    def leads(self, flags=(), group=MENU):
        """{text: the flags that picking it turns on, up to the next menu or the end}, in the list's order."""
        rows, shown = self.menu(flags, group)
        assert len({n for n, _ in rows}) == len({t for _, t in rows}) == len(rows), rows
        out = {}
        for number, text in rows:
            i, marks = self.step(group, shown, flags, number)[0], []
            while i is not None and i > 1:
                i, turned = self.step(group, i, flags)
                marks += turned
            out[text] = marks
        return out


GAME = {100: [1001], 200: [1002, 1003], 500: []}


class TalkTests(unittest.TestCase):
    def merge(self, *mods, game=None):
        """Merges mods A, B, ... (groups or bytes) and returns the Player of the result; self.report has the lines."""
        self.report, self.counts = Report("fixture"), {}
        self.data = merge_payload(self.report, "t99", "N:\\talk\\t990000.esd", pack(game or base()),
                                  [("ABC"[i], m if isinstance(m, bytes) else pack(m)) for i, m in enumerate(mods)],
                                  None, self.counts)
        for gid, states in read_script(self.data)[3]:
            self.assertEqual([s[0] for s in states], list(range(len(states))), gid)
        return Player(self.data)

    def conflicts(self):
        return [line for line in self.report.lines if line.startswith("CONFLICT")]

    def test_layout(self):
        """The bytes of the smallest script, spelled out."""
        script = (bytes(HEADER), bytes(range(24)), "t\0".encode("utf-16-le"),
                  [(7, [(0, (to(0),), (do(20, 5),), (), ())])])
        data = write_script(script)
        q = lambda at: struct.unpack_from("<q", data, 0x6c + at)[0]
        i = lambda at: struct.unpack_from("<i", data, at)[0]
        # Groups at 0x48, two states (the second a copy of the first), a condition, a command, an argument, two lists.
        group, first, cond, command, arg, lists, code = 0x48, 0x68, 0xf8, 0x130, 0x148, 0x158, 0x168
        self.assertEqual([q(group + 8 * n) for n in range(4)], [7, first, 1, first])
        for s in (first, first + 0x48):
            self.assertEqual([q(s + 8 * n) for n in range(9)], [0, lists, 1, command, 1, -1, 0, -1, 0])
        self.assertEqual([q(cond + 8 * n) for n in range(7)], [first, -1, 0, -1, 0, code, 2])
        self.assertEqual((i(0x6c + command), i(0x6c + command + 4), q(command + 8), q(command + 16)), (1, 20, arg, 1))
        self.assertEqual((q(arg), q(arg + 8), q(lists), q(lists + 8)), (code + 2, 2, cond, cond))
        self.assertEqual(data[0x6c + code:], b"\x41\xa1\x45\xa1" + "t\0".encode("utf-16-le"))
        self.assertEqual([i(at) for at in (0x14, 0x30, 0x38, 0x40, 0x48, 0x4c, 0x50, 0x54, 0x58)],
                         [code + 8, 2, 1, 1, 1, lists, 2, code + 4, 2])
        self.assertEqual(read_script(data)[1:], script[1:])
        self.assertEqual(read_script(data + bytes(5))[1:], script[1:])  # padded by a tool

    def test_what_is_a_talk_script(self):
        self.assertEqual(kind_of("N:\\talk\\t990000.esd", pack(base())), "esd")
        self.assertIsNone(kind_of("c0000.esd", pack(base())))  # a character's: other commands

    def test_no_change(self):
        game = pack(base())
        self.assertEqual(self.merge(base(), base()).groups, Player(game).groups)
        self.assertEqual((self.data, self.report.lines), (game, []))

    def test_edits_at_different_places(self):
        a, b = base(), base()
        a[MENU][4][1] = (on(2001),)
        b[MENU][5][0] = (to(1),)
        b[MENU][2][1] = (row(2, 200), LEAVE)
        for mods in ((a, b), (b, a)):
            self.assertEqual(self.merge(*mods).leads(), {200: [1002], 500: []})
            self.assertEqual(self.report.lines, [])
        self.assertEqual(describe(self.counts), "3 talk states merged")

    def test_rows_under_one_number(self):
        """The earlier mod's row and its test get a free number; both states 8 are there."""
        a, b = with_row(3, 300, 2001), with_row(3, 400, 2002)
        for mods in ((a, b), (b, a)):
            play = self.merge(*mods)
            self.assertEqual(play.leads(), {**GAME, 300: [2001], 400: [2002]})
            self.assertEqual(len(play.groups[MENU]), 10)
            self.assertEqual(dict(map(reversed, play.menu()[0]))[300 if mods[1] is a else 400], 3)
            self.assertEqual(self.report.lines, ["INFO fixture: t99 group 2147483647 menu in state 3: A's new row 3 is "
                                                 "row 4 (B adds its own row 3)"])

    def test_rows_behind_flags(self):
        """Both mods lead the one transition from the rows to the menu through states of their own."""
        for last_a, last_b in itertools.product((False, True), repeat=2):
            a = with_row(3, 300, 2001, gate=71, leave_last=last_a)
            b = with_row(80, 400, 2002, gate=72, leave_last=last_b, first=True)
            for mods in ((a, b), (b, a)):
                with self.subTest(last_a=last_a, last_b=last_b, a_first=mods[0] is a):
                    play = self.merge(*mods)
                    self.assertEqual(self.report.lines, [])
                    for flags in ((), (71,), (72,), (71, 72)):
                        want = dict(GAME)
                        want.update({300: [2001]} if 71 in flags else {})
                        want.update({400: [2002]} if 72 in flags else {})
                        self.assertEqual(play.leads(flags), want)
                        if last_a and last_b:
                            self.assertEqual(play.menu(flags)[0][-1], (50, 500))

    def test_three_mods(self):
        mods = [with_row(3, 300, 2001, gate=71, leave_last=True), with_row(3, 400, 2002),
                with_row(3, 600, 2003, gate=73)]
        for order in itertools.permutations(mods):
            self.assertEqual(self.merge(*order).leads((71, 73)), {**GAME, 300: [2001], 400: [2002], 600: [2003]})
            self.assertEqual(self.conflicts(), [])

    def test_one_text(self):
        """Two entries the player could not tell apart: the later mod's stays."""
        a, b = with_row(3, 300, 2001), with_row(4, 300, 2002)
        self.assertEqual(self.merge(a, b).leads(), {**GAME, 300: [2002]})
        self.assertEqual(self.report.lines, ["CONFLICT fixture t99 group 2147483647 menu in state 3, new row with text "
                                             "300: A row 3, B row 4 -> B wins"])
        self.assertEqual(self.merge(b, a).leads(), {**GAME, 300: [2001]})
        # The same row that leads to other things.
        self.assertEqual(self.merge(with_row(4, 300, 2001), b).leads(), {**GAME, 300: [2002]})
        self.assertEqual(self.report.conflicts, 1)

    def test_same_addition_once(self):
        a, b = with_row(3, 300, 2001, gate=71), with_row(3, 300, 2001, gate=71)
        b[MENU][4][1] = (on(2005),)
        play = self.merge(a, b)
        self.assertEqual(play.leads((71,)), {**GAME, 100: [2005], 300: [2001]})
        self.assertEqual((len(play.groups[MENU]), self.report.lines), (11, []))

    def test_recompiled_mod(self):
        """A text compiler writes every test another way and numbers the states anew: only the mod's edit counts."""
        self.assertEqual(self.merge(recompiled(base()), with_row(3, 300, 2001)).leads(), {**GAME, 300: [2001]})
        self.assertEqual(describe(self.counts), "3 talk states merged")
        short = recompiled(base(), without=5)
        self.assertEqual(Player(short).leads(), {**GAME, 200: [1003]})
        edit = with_row(3, 300, 2001)
        edit[MENU][6][1] = (on(2006),)
        for mods in ((short, edit), (edit, short)):
            self.assertEqual(self.merge(*mods).leads(), {100: [1001], 200: [2006], 300: [2001], 500: []})
            self.assertEqual(self.report.lines, [])
        both = self.merge(recompiled(with_row(3, 400, 2002)), with_row(3, 300, 2001))
        self.assertEqual(both.leads(), {**GAME, 300: [2001], 400: [2002]})

    def test_register_that_is_not_set(self):
        """One mod takes out the test that keeps the pick, the other's new test reads it."""
        a = base()
        a[MENU][3][0] = (to(7, eq(PICK, 0)), to(7, eq(PICK, 50)), to(4, eq(PICK, 1)), to(5, eq(PICK, 2)))
        for mods in ((a, with_row(3, 300, 2001)), (with_row(3, 300, 2001), a)):
            self.assertEqual(self.merge(*mods).leads(), {**GAME, 300: [2001]})

    def test_one_place_changed_twice(self):
        a, b = base(), base()
        a[MENU][4][1], b[MENU][4][1] = (on(1001, 0),), (on(1001, 2),)
        a[MENU][5][0], b[MENU][5][0] = (to(1),), (to(7),)
        play = self.merge(a, b)
        self.assertEqual([play.groups[MENU][4][2], play.groups[MENU][5][1]], [(on(1001, 2),), (to(7),)])
        place = "CONFLICT fixture t99 group 2147483647 state "
        self.assertEqual(self.report.lines, [
            place + "4 entry command 0: A c1_11(1001, 0), B c1_11(1001, 2) -> B wins",
            place + "5 condition 0: A 1 -> state 1, B 1 -> state 7 -> B wins"])

    def test_commands_that_do_not_stand_together(self):
        a, b, c = base(), base(), base()
        a[MENU][4][1] += (do(31),)
        b[MENU][4][1] += (do(17, 1, 900, 1, 0, 1),)
        c[MENU][4][1] = (on(2009), on(1001))
        self.assertEqual(self.merge(a, b).groups[MENU][4][2], (on(1001), do(17, 1, 900, 1, 0, 1)))
        self.assertEqual(self.report.lines, ["CONFLICT fixture t99 group 2147483647 state 4 entry commands: A adds "
                                             "c1_31(), B adds c1_17(1, 900, 1, 0, 1) -> B wins"])
        self.assertEqual(self.merge(a, c).groups[MENU][4][2], (on(2009), on(1001), do(31)))
        self.assertEqual(self.report.lines, [])

    def test_conditions_that_can_both_hold(self):
        a, b = base(), base()
        a[MENU][4][0] = (to(5, flag(71)), to(1))
        b[MENU][4][0] = (to(6, flag(72)), to(1))
        play = self.merge(a, b)
        self.assertEqual([play.step(MENU, 4, f)[0] for f in ((), (71,), (72,), (71, 72))], [1, 5, 6, 6])
        self.assertEqual(self.report.lines, [
            "CONFLICT fixture t99 group 2147483647 state 4 when both conditions hold: A (f15(71) == 1) -> state 5, "
            "B (f15(72) == 1) -> state 6 -> B wins"])
        b[MENU][4][0] = (to(6, eq(call(15, num(71)), 0)), to(1))
        self.merge(a, b)
        self.assertEqual(self.report.lines, [])  # one flag, on and off
        b[MENU][4][0] = (to(6, flag(71)), to(1))
        self.assertEqual(self.merge(a, b).step(MENU, 4, (71,))[0], 6)
        self.assertEqual(self.report.conflicts, 1)

    def test_state_taken_out(self):
        short = recompiled(base(), without=5)
        change, lead = base(), base()
        change[MENU][5][1] = (on(2002),)
        lead[MENU][4][0] = (to(5),)
        # The other mod changes it: the later mod's group as a whole.
        self.assertEqual(self.merge(short, change).leads(), {**GAME, 200: [2002, 1003]})
        self.assertEqual(self.report.conflicts, 1)
        self.assertIn("group 2147483647: kept whole from B (state 5: one mod takes it out", self.report.lines[1])
        self.assertEqual(self.merge(change, short).leads(), {**GAME, 200: [1003]})
        # The other mod leads another state to it: it stays for that one.
        for mods, name in (((short, lead), "B"), ((lead, short), "A")):
            self.assertEqual(self.merge(*mods).leads(), {100: [1001, 1002, 1003], 200: [1003], 500: []})
            self.assertEqual(len(self.report.lines), 1)
            self.assertIn("state 5: %s leads to it" % name, self.report.lines[0])

    def test_new_groups_under_one_id(self):
        def adds(place, mark):
            groups = base()
            groups[NEW] = [state([on(mark)], to(1)), state([], BACK)]
            groups[MENU][place][1] += (do(NEW, bank=6),)
            groups[MENU][place][0] = (to(1, RAN),)
            return groups
        play = self.merge(adds(4, 2001), adds(6, 2002))
        self.assertEqual(self.report.lines, [])
        self.assertEqual(list(play.groups), [MAIN, MENU, NEW, NEW - 1])
        for place, mark in ((4, 2001), (6, 2002)):
            ran = [c[1] for c in play.groups[MENU][place][2] if c[0] == 6]
            self.assertEqual([play.step(g, 0, ())[1] for g in ran], [[mark]])
        # Both start a group in one state: it can run one.
        play = self.merge(adds(4, 2001), adds(4, 2002))
        ran = [c[1] for c in play.groups[MENU][4][2] if c[0] == 6]
        self.assertEqual([play.step(g, 0, ())[1] for g in ran], [[2002]])
        self.assertGreater(self.report.conflicts, 0)

    def test_group_taken_out(self):
        game = base()
        game[NEW] = [state([], BACK)]
        game[MENU][6][1] = (do(NEW, bank=6),)
        without = base()
        play = self.merge(without, with_row(3, 300, 2001) | {NEW: game[NEW]}, game=game)
        self.assertNotIn(NEW, play.groups)
        runs = {**game, MENU: [list(s) for s in game[MENU]]}
        runs[MENU][4][1] = (on(1001), do(NEW, bank=6))
        for mods, name in (((without, runs), "B"), ((runs, without), "A")):
            self.assertIn(NEW, self.merge(*mods, game=game).groups)
            self.assertTrue(any("group %d: %s runs it" % (NEW, name) in line for line in self.report.lines))

    def test_row_in_the_games_test(self):
        """Both mods use a number that the game tests already: the test is not theirs to change, so one mod's menu."""
        game = base()
        game[MENU][3][0] += (to(6, eq(KEPT, 3)),)
        mods = []
        for text in (300, 400):
            groups = {g: [list(s) for s in states] for g, states in game.items()}
            groups[MENU][2][1] += (row(3, text),)
            mods.append(groups)
        play = self.merge(*mods, game=game)
        self.assertEqual([t for _, t in play.menu()[0]], [100, 200, 500, 400])
        self.assertGreater(self.report.conflicts, 0)

    def test_files_that_cannot_be_merged(self):
        good = pack(base())
        reads_first = base()
        reads_first[MENU][4][0] = (to(1, eq(KEPT, 1)),)
        bad = [b"fsSL", good[:200], good[:-40], good + bytes(16), good[:4] + b"\2" + good[5:],
               good.replace(num(1) + b"\x95", num(1) + b"\xbf"), good.replace(PICK, b"\x84" * 2), pack(reads_first)]
        for i, data in enumerate(bad):
            with self.subTest(case=i), self.assertRaises(MergeError):
                self.merge(with_row(3, 300, 2001), data)
        with self.assertRaises(MergeError):
            merge_payload(Report("fixture"), "", "t990000.esd", None, [("A", good), ("B", good)], None, {})

    def test_in_a_binder(self):
        """A script that cannot be merged is the later mod's; the others still merge."""
        def binder(first, second):
            return synth.bnd([(0, "t990000.esd", first), (1, "t990001.esd", second)])
        a, b, game = pack(with_row(3, 300, 2001)), pack(with_row(3, 400, 2002)), pack(base())
        report = Report("fixture")
        out = merge_payload(report, "", "m99.talkesdbnd", binder(game, game), [
            ("A", binder(a, a)), ("B", binder(b, b[:-40]))], None, {})
        first, second = (e[3] for e in containers.bnd4_read(out)["entries"])
        self.assertEqual(Player(first).leads(), {**GAME, 300: [2001], 400: [2002]})
        self.assertEqual(second, b[:-40])
        self.assertEqual(report.conflicts, 1)


if __name__ == "__main__":
    unittest.main()
