"""EMEVD constructors (events 0 and 50): the three-way merge of their instruction lists on small fixtures."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth  # noqa: F401  (sets the import path)
from common import Report
from merge_emevd import merge_emevd, read_events, write_events

META = (b"EVD\0\0\xff\0\0\xcc\0\0\0", b"", bytes(8), bytes(8))
GROUP, FLAG = "<BBbx", "<BBBxi"


def op(bank, index, *values, form=None):
    return bank, index, struct.pack(form or "<%di" % len(values), *values), 0xffffffff


def start(slot, event, *args):
    return op(2000, 0, slot, event, *args)


def act(target, value=1):
    return op(2003, 2, target, value)


def item(group, kind, held):  # IF player has / has not an item
    return op(3, 4, group, 3, kind, held, form="<bBxxiBxxx")


def character(group):  # IF character type
    return op(4, 3, group, 10000, 0, form="<bxxxibxxx")


def skip_group(lines, state, group):
    return op(1000, 1, lines, state, group, form=GROUP)


def skip_flag(lines, flag):
    return op(1003, 1, lines, 1, 0, flag, form=FLAG)


def goto_flag(label, flag):
    return op(1003, 101, label, 1, 0, flag, form=FLAG)


def label(number):
    return 1014, number, b"", 0xffffffff


A, B, C, D = (act(70000 + i) for i in range(4))
EVENTS = (100, 200, 300, 301)


class ConstructorTests(unittest.TestCase):
    def merge(self, base, *mods, key=0, flags=0, bindings=b""):
        """The merged lines and the log. `mods`: a list of lines each."""
        def file(lines):
            events = {key: (flags, tuple(lines), bindings)}
            events.update((e, (0, (op(2003, 2, e, 1),), b"")) for e in EVENTS)
            return write_events(META, events)

        report = Report("x")
        data, _ = merge_emevd(file(base), [("ABC"[i], file(lines)) for i, lines in enumerate(mods)], report)
        return list(read_events(data)[1][key][1]), report.lines

    def both(self, base, one, two, expected, **options):
        for mods in ((one, two), (two, one)):
            self.assertEqual(self.merge(base, *mods, **options), (expected, []))

    def whole(self, base, *mods, **options):
        """Not safe to combine: the later mod's event, one CONFLICT line."""
        lines, log = self.merge(base, *mods, **options)
        self.assertEqual(lines, list(mods[-1]))
        self.assertEqual(len(log), 1, log)
        self.assertIn(" event 0: ", log[0])

    def test_edited_conditions_and_start_calls_at_the_end(self):
        """The common event: one mod turns conditions round in place, up to the last skip, which lands on the end; the
        other adds start calls there."""
        def body(held, state):
            return [start(0, 100)] + [line for g in (1, 2) for line in
                                      (item(g, 6000 + g, held), skip_group(1, state, g), act(7000 + g))]
        new = [start(22, 200, 5), start(23, 200, 6), start(0, 300, 0)]
        for key in (0, 50):
            self.both(body(1, 0), body(0, 1), body(1, 0) + new, body(0, 1) + new, key=key)

    def test_insertions_apart_edited_groups_and_replaced_calls(self):
        """The first map: lines added at the top and condition groups renumbered against lines added further down and
        start calls replaced in place."""
        def body(*groups):
            return [line for g in groups for line in
                    (character(g), skip_group(2, 0, g), skip_flag(1, 6300), act(8000), act(8001))]
        top = [op(2006, 4, 9325, 200, 900130), start(5, 300, 9325, 7412)]
        calls, others = [start(i, 200, 800 + i) for i in range(3)], [start(i, 301, 800 + i) for i in range(3)]
        added = [op(2004, 7, 1966), start(0, 100, 0)]
        mid, end = start(1, 100, 1), start(2, 100, 2)
        self.both(body(15, 14) + [mid] + calls + [end], top + body(1, 2) + [mid] + calls + [end],
                  body(15, 14) + added + [mid] + others + [end], top + body(1, 2) + added + [mid] + others + [end])

    def test_added_skip_block_after_the_last_label(self):
        """The second map: a block with its own skip after the closing label."""
        def body(group):
            return [start(0, 100), character(group), skip_group(1, 0, group), A, goto_flag(5, 9), B, label(5)]
        top = [op(2006, 4, 9325, 200, 900130), start(5, 300, 9325, 7412)]
        block = [skip_flag(2, 9802), op(2005, 3, 1660, 0), op(2005, 4, 1660, 0)]
        self.both(body(15), body(15)[:1] + top + body(1)[1:], body(15) + block,
                  body(15)[:1] + top + body(1)[1:] + block)

    def test_skip_ranges(self):
        base = [skip_flag(2, 1), A, B, C, D]
        new = start(1, 100)
        # A mod that counts its own line in, against an edit elsewhere.
        counted = [skip_flag(3, 1), A, new, B, C, D]
        self.both(base, counted, base[:4] + [act(70003, 0)], counted[:5] + [act(70003, 0)])
        # Its count and another mod's line in the same range; a line added to a range whose skip another mod edits.
        uncounted = base[:2] + [new] + base[2:]
        for one, two in ((counted, [skip_flag(3, 1), A, B, start(2, 100), C, D]),
                         (uncounted, [skip_flag(2, 7)] + base[1:]),
                         (uncounted, base[:1] + [start(2, 100)] + base[1:]),
                         (base[:4] + [skip_flag(1, 3), D], base[:4])):
            self.whole(base, one, two)
            self.whole(base, two, one)
        # An edit of the skip itself against a mod that counted a line in: only the latter can win without the other.
        self.whole(base, counted, [skip_flag(2, 7)] + base[1:])
        lines, log = self.merge(base, [skip_flag(2, 7)] + base[1:], counted)
        self.assertEqual(lines, counted)
        self.assertEqual(log, ["CONFLICT x event 0 instruction 0 (1003[01]): A edits, B edits -> B wins"])
        # Right behind the range is outside it: the skip lands on the added line, which runs in any case.
        self.both(base, [skip_flag(2, 7)] + base[1:], base[:3] + [new] + base[3:],
                  [skip_flag(2, 7), A, B, new, C, D])

    def test_goto_ranges(self):
        base = [goto_flag(0, 1), A, B, label(0), C]
        one, two = start(1, 100), start(2, 200)
        # Both added their line inside the game's goto and know it is passed over.
        self.both(base, [base[0], one] + base[1:], base[:2] + [two] + base[2:], [base[0], one, A, two, B, label(0), C])
        # A new goto must not pass over the other mod's line, and a label must stay the only one.
        plain = [A, B, C, D]
        self.whole(plain, [goto_flag(1, 5), A, B, C, label(1), D], [A, B, one, C, D])
        self.whole(plain, [A, B, one, C, D], [goto_flag(1, 5), A, B, C, label(1), D])
        self.whole(plain, [goto_flag(1, 5), A, label(1), B, C, D], [A, B, C, goto_flag(1, 6), D, label(1)])

    def test_condition_groups_stand_alone(self):
        """Conditions of one group add up, so two mods must not bring the same group."""
        def block(group, kind, target):
            return [item(group, kind, 1), skip_group(1, 0, group), act(target)]
        base = [A, B]
        self.both(base, block(1, 10, 501) + base, base + block(2, 20, 502),
                  block(1, 10, 501) + base + block(2, 20, 502))
        self.whole(base, block(1, 10, 501) + base, base + block(1, 20, 502))

    def test_start_calls_of_one_slot(self):
        base = [A, B, C]
        x, y = start(3, 200, 1), start(3, 200, 2)
        for mods, wins in ((([x] + base, base + [y]), "B"), ((base + [y], [x] + base), "B")):
            lines, log = self.merge(base, *mods)
            self.assertEqual(lines, list(mods[1]))
            self.assertEqual(len(log), 1)
            self.assertRegex(log[0], r"CONFLICT x event 0 start call of event 200 slot 3: A starts it with \(\d\), "
                                     r"B starts it with \(\d\) -> B wins")
        # At the same place too, next to additions that stay.
        lines, log = self.merge(base, [x, start(1, 100)] + base, [y, start(2, 100)] + base)
        self.assertEqual((lines, len(log)), ([start(1, 100), y, start(2, 100)] + base, 1))
        # The same call at two places runs once. One that depends on a condition is not weighed against another.
        self.both(base, [x] + base + [start(1, 100)], [x] + base, [x] + base + [start(1, 100)])
        self.assertEqual(self.merge(base, [x] + base, base + [x]), (base + [x], []))
        self.whole(base, [x] + base, base + [skip_flag(1, 5), y])
        self.whole(base, [act(900, 1)] + base, base + [act(900, 0)])  # one flag, two values: order would decide

    def test_same_place_and_three_mods(self):
        base = [A, B]
        one, two, three = start(1, 100), start(2, 100), start(3, 100)
        self.assertEqual(self.merge(base, [A, one, B], [A, two, B], [A, one, three, B]), ([A, one, two, three, B], []))
        self.assertEqual(self.merge(base, [A, two, B], [A, one, B], [act(70000, 5), B]),
                         ([act(70000, 5), two, one, B], []))
        block = [skip_flag(1, 4), act(901)]
        self.assertEqual(self.merge(base, base + block, base + block + [one], base + [two]),
                         (base + block + [one, two], []))

    def test_overlapping_edits_later_run_wins(self):
        base = [start(0, 100), item(1, 10, 1), skip_group(1, 0, 1), A, B]
        one = [start(0, 100), item(2, 10, 1), skip_group(1, 0, 2), A, act(70001, 0)]
        two = [start(0, 100, 0), item(1, 20, 1), skip_group(1, 0, 1), A, B]
        # Taking the condition from one and the skip from the other would read a group nobody sets.
        lines, log = self.merge(base, one, two)
        self.assertEqual(lines, two[:4] + one[4:])
        self.assertEqual(log, ["CONFLICT x event 0 instruction 1-2 (3[04], 1000[01]): A edits, B edits -> B wins"])
        lines, log = self.merge(base, two, one)
        self.assertEqual((lines, len(log)), (two[:1] + one[1:], 1))
        # One line out and one in: as many lines, each in another slot. An edit still finds its own line ...
        self.both([A, C, B], [C, B, label(4)], [A, act(70002, 0), B], [act(70002, 0), B, label(4)])
        # ... and if that is the line taken out, the event is one mod's.
        self.whole([A, C, B], [A, B, label(4)], [A, act(70002, 0), B])
        self.whole([A, C, B], [A, act(70002, 0), B], [A, B, label(4)])

    def test_waiting_ending_and_bound_events_stay_whole(self):
        base = [A, B, C]
        for line in (op(1001, 0, 1), op(1000, 4, 0), character(0), skip_flag(9, 1)):
            mods = [line] + base, base + [start(1, 100)]
            if line[1] == 1:
                mods = base[:2] + [line, C], mods[1]
            self.whole(base, *mods)
        binding = struct.pack("<QQQII", 0, 0, 0, 4, 0)
        self.whole(base, [start(1, 100)] + base, base + [start(2, 100)], bindings=binding)

    def test_edited_event_that_the_other_mod_no_longer_starts(self):
        def file(call, value):
            return write_events(META, {0: (0, (A, call), b""), 200: (0, (act(1, value),), b""), 300: (0, (B,), b"")})
        base, edits, stops = file(start(0, 200), 1), file(start(0, 200), 2), file(start(0, 300), 1)
        for mods in ([("A", edits), ("B", stops)], [("B", stops), ("A", edits)]):
            report = Report("x")
            data, _ = merge_emevd(base, mods, report)
            self.assertEqual(data, file(start(0, 300), 2))
            self.assertEqual(report.lines, ["CONFLICT x event 200: A changes, B does not start it -> B wins"])


if __name__ == "__main__":
    unittest.main()
