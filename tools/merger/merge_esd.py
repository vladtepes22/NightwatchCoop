"""Talk scripts (t*.esd), merged against the game's: groups by id, states by what they are, then their conditions and
commands one by one. The mods are merged in turn: A is what is merged so far, B the next (later) mod, O the game.

A model is {group: {state: State}} in file order, the start state first. The game's groups and states are named by their
id; one a mod adds is (mod, its id there), so two mods' new states under one id stay apart, and every transition and
group call names what it leads to, whatever the numbers. Numbers are given out when the file is written.

Talk menus: c1_20() empties the list, c1_19(row number, text, flag) adds a row, f23() is the picked row's number."""
from collections import Counter, namedtuple

from common import MergeError
from esd_layout import PICK, number_code, parts, read_script, scan, show, value, write_script

State = namedtuple("State", "conditions commands who")  # commands: (entry, exit, while); who: the mods that changed it
Condition = namedtuple("Condition", "target commands below code tree alone")  # alone: the code without registers
Command = namedtuple("Command", "bank id args trees")

_CALL, _ROW, _CLEAR, _FLAG, _LABEL = 6, (1, 19), (1, 20), (1, 11), (1, 0)
_LISTS = ("entry", "exit", "while")
_END = b"\xa1"


class _Unsafe(Exception):
    """A group whose merge is not proven: the later mod's group is taken as a whole."""


def _what(command):
    return command.bank, command.id, command.trees


def _sig(c, target=True):
    """What a condition does. A test above a single "always" is how the game's own tool writes a plain transition."""
    commands, below = tuple(map(_what, c.commands)), tuple(_sig(x, target) for x in c.below)
    if c.target is None and not commands and len(below) == 1 and below[0][0] == ("n", 1):
        return (c.tree,) + below[0][1:]
    return c.tree, c.target if target else c.target is not None, commands, below


def _same(x, y):
    if x is None or y is None:
        return x is y
    return _state_sig(x) == _state_sig(y)


def _state_sig(state, target=True):
    return (tuple(_sig(c, target) for c in state.conditions),
            tuple(tuple(map(_what, commands)) for commands in state.commands))


def _targets(c):
    """Every state a condition can lead to."""
    if c.target is not None:
        yield c.target
    for x in c.below:
        yield from _targets(x)


def _relabel_condition(c, states, groups):
    return c._replace(target=states.get(c.target, c.target), commands=_relabel_commands(c.commands, groups),
                      below=tuple(_relabel_condition(x, states, groups) for x in c.below))


def _relabel_commands(commands, groups):
    return tuple(c._replace(id=groups.get(c.id, c.id)) if c.bank == _CALL else c for c in commands)


def _relabel(state, states, groups):
    return state._replace(conditions=tuple(_relabel_condition(c, states, groups) for c in state.conditions),
                          commands=tuple(_relabel_commands(commands, groups) for commands in state.commands))


def _command(raw):
    return Command(*raw, tuple(scan(arg, {})[0] for arg in raw[2]))


def _conditions(raw, registers, alone, top=True):
    out = []
    for target, commands, below, code in raw:
        inline = scan(code, alone, inline=True)[1]
        tree, code = scan(code, registers)
        if not top and any(x == PICK for x in parts(tree)):
            raise MergeError("a talk script tests the picked menu row below another test")
        out.append(Condition(target, tuple(map(_command, commands)), _conditions(below, registers, alone, False),
                             code, tree, inline))
    return tuple(out)


def _align(xs, ys, score):
    """The pairs {index in xs: index in ys}, both in order, with the best total score; 0 is no pair."""
    best = [[(0, None)] * (len(ys) + 1) for _ in range(len(xs) + 1)]
    for i in range(len(xs) - 1, -1, -1):
        for j in range(len(ys) - 1, -1, -1):
            s = score(i, j)
            best[i][j] = max((best[i + 1][j + 1][0] + s, 2) if s > 0 else (0, 0), (best[i + 1][j][0], 1),
                             (best[i][j + 1][0], 0))
    pairs, i, j = {}, 0, 0
    while i < len(xs) and j < len(ys):
        step = best[i][j][1]
        if step == 2:
            pairs[i] = j
        i, j = i + (step != 0), j + (step != 1)
    return pairs


def _overlap(x, y):
    """How much two lists share, 0 to 1. "Always" stands in most states and says little."""
    x, y = Counter(x), Counter(y)
    weight = lambda counter: sum(n * (0.2 if key[0] == ("n", 1) else 1) for key, n in counter.items())
    whole = weight(x) + weight(y)
    return 2 * weight(x & y) / whole if whole else 1


def _pair_states(base, own):
    """Editors number the states anew when one is taken out, so a state is the game's by what it holds first, then by
    its number. `base` and `own`: [(id, State)] in file order."""
    def items(state):
        conditions, commands = _state_sig(state, target=False)
        return (conditions, commands), list(conditions) + [(n, c) for n, part in enumerate(commands) for c in part]

    xs, ys = [items(s) for _, s in base], [items(s) for _, s in own]

    def score(i, j):
        near = 0.05 if base[i][0] == own[j][0] else 0
        if xs[i][0] == ys[j][0]:
            return 1 + near
        shared = _overlap(xs[i][1], ys[j][1])
        return 0.8 * shared + near if shared >= 0.3 or near else 0

    return {own[j][0]: base[i][0] for i, j in _align(base, own, score).items()}


def _load(data, mod=None, base=None):
    """(header, script id, name), model. Without `base` it is the game's script."""
    header, script_id, name, groups = read_script(data)
    names = {gid: gid if base is None or gid in base else (mod, gid) for gid, _ in groups}
    model = {}
    for gid, states in groups:
        rows = [(state[0], State(_conditions(state[1], {}, {}), tuple(tuple(map(_command, c)) for c in state[2:]),
                                 frozenset())) for state in states]
        labels = {}
        if base is not None and gid in base:
            rows = [(i, _relabel(state, {}, names)) for i, state in rows]
            labels = _pair_states(list(base[gid].items()), rows)
        idents = [i if base is None else labels.get(i, (mod, i)) for i, _ in rows]
        numbers = dict(enumerate(idents))
        model[names[gid]] = {i: _relabel(state, numbers, names) for i, (_, state) in zip(idents, rows)}
    if base is not None:
        for g, states in model.items():
            for i, state in states.items():
                if not _same(state, base.get(g, {}).get(i)):
                    states[i] = state._replace(who=frozenset([mod]))
    return (header, script_id, name), model


def _is_new(ident):
    return isinstance(ident, tuple)


def _name(ident):
    return "%s's new %s" % ident if _is_new(ident) else str(ident)


def _show_command(c):
    return "c%d_%s(%s)" % (c.bank, _name(c.id), ", ".join(map(show, c.trees)))


def _show_condition(c):
    tree, target, commands, below = _sig(c)
    does = ["state " + _name(target)] if target is not None else []
    does += [_show_command(Command(b, i, (), t)) for b, i, t in commands] + ["more tests"] * bool(below)
    text = show(tree)
    return "%s -> %s" % (text if len(text) < 80 else text[:77] + "...", ", ".join(does) or "nothing")


# Menus.

def _is(command, what):
    return (command.bank, command.id) == what


def _menus(model):
    """{(group, state): {row: how often}} for each state that tests the pick: the rows that can be in the list there. A
    row is the arguments of its c1_19; more than once counts as 2. A state that runs a group goes on with its list."""
    into = {(g, i): {} for g, states in model.items() for i in states}
    back, inside = {g: {} for g in model}, {g: {} for g in model}
    grown = True

    def add(where, rows):
        nonlocal grown
        for row, times in rows.items():
            if times > where.get(row, 0):
                where[row] = times
                grown = True

    def run(commands, rows):
        for c in commands:
            if _is(c, _CLEAR):
                rows = {}
            elif _is(c, _ROW):
                rows = {**rows, c.trees: min(rows.get(c.trees, 0) + 1, 2)}
        return rows

    def leave(g, state, conditions, rows, called, returned):
        for c in conditions:
            done = returned or called is not None and any(x == ("result",) for x in parts(c.tree))
            out = run(state.commands[1], run(c.commands, back[called] if called is not None and done else rows))
            if c.target is not None:
                add(into[g, c.target], out)
            if any(x.bank == 7 for x in c.commands):
                add(back[g], out)
            leave(g, state, c.below, rows, called, done)

    here = {}
    while grown:
        grown = False
        for g, states in model.items():
            for i, state in states.items():
                rows = run(state.commands[0], into[g, i])
                called = next((c.id for c in state.commands[0] if c.bank == _CALL and c.id in model), None)
                if called is not None:
                    add(into[called, next(iter(model[called]))], rows)
                    ran = inside[called]
                    rows = {row: max(rows.get(row, 0), ran.get(row, 0)) for row in {**rows, **ran}}
                here[g, i] = rows
                add(inside[g], rows)
                leave(g, state, state.conditions, rows, called, False)
    return {(g, i): rows for (g, i), rows in here.items() if any(_tests(c) for c in model[g][i].conditions)}


def _tests(c):
    return any(x == PICK for x in parts(c.tree))


def _picked(c):
    """The row numbers a condition compares the pick with."""
    return {x[2][1] for x in parts(c.tree) if x[0] in ("==", "!=") and x[1] == PICK and x[2][0] == "n"}


def _lead(state, row):
    """Where a picked row leads: (what the first condition on the pick that must hold for it does, or None, what those
    before it do that can hold)."""
    can = set()
    for c in state.conditions if state else ():
        if _tests(c):
            holds = value(c.tree, row[0][1] if row[0][0] == "n" else None)
            if holds:
                return _sig(c)[1:], can
            if holds is None:
                can.add(_sig(c)[1:])
    return None, can


class _Pair:
    """One merge step: A (all mods so far) and B (the next one) against O."""

    def __init__(self, place, base, a, b, mod, order, report):
        self.place, self.o, self.mod, self.order, self.report = place, base, mod, order, report
        self.a, self.b = a, b
        for earlier in order[:-1]:
            self._twins(earlier)
        self._rows()
        self.menus = [_menus(m) for m in (self.o, self.a, self.b)]
        lines, conflicts = len(report.lines), report.conflicts
        whole = {}
        while True:
            self.whole = whole
            merged = self._merge()
            bad = self._check(merged)
            if bad is None:
                self.model = merged
                for g, text in self.notes:
                    if g not in self.fell:
                        report.info(text)
                return
            group, why = bad
            changed = [any(not _same(m.get(group, {}).get(i), self.o.get(group, {}).get(i))
                           for i in {**m.get(group, {}), **self.o.get(group, {})}) for m in (self.a, self.b)]
            if group in self.fell or group not in self.o or not all(changed):
                raise MergeError(why)
            whole = {**whole, group: why}
            del report.lines[lines:]
            report.conflicts = conflicts

    # Names and log lines.

    def _who(self, *states):
        """The name of A in a log line: the mods whose changes these states carry."""
        who = frozenset().union(*(s.who for s in states if s is not None))
        return " + ".join(m for m in self.order if m in who and m != self.mod) or self.order[0]

    def _conflict(self, where, a, b, who, winner=None):
        self.report.conflict("%s %s" % (self.place, where), [(who, a), (self.mod, b)], winner or self.mod)

    # Before the merge.

    def _twins(self, earlier):
        """What B and an earlier mod add alike (one takes over the other's work) is one thing: B's copy gets the
        earlier one's name."""
        def twin(own, ident):
            return _is_new(ident) and ident[0] == self.mod and (earlier, ident[1]) in own

        groups = {b: (earlier, b[1]) for b in self.b if twin(self.a, b)
                  and len(self.a[earlier, b[1]]) == len(self.b[b])}
        states = {(b, i): (earlier, i[1]) for b in self.b for i in self.b[b]
                  if twin(self.a.get(groups.get(b, b), {}), i)}
        while True:
            names = {g: {i: j for (h, i), j in states.items() if h == g} for g in self.b}
            # A new group is one with all its states or not at all.
            wrong = {(g, i) for g, i in states if not _same(_relabel(self.b[g][i], names[g], groups),
                                                            self.a[groups.get(g, g)][states[g, i]])}
            lost = {g for g in groups if any((g, i) in wrong or (g, i) not in states for i in self.b[g])}
            if not wrong and not lost:
                break
            for g in lost:
                del groups[g]
            states = {k: v for k, v in states.items() if k not in wrong and k[0] not in lost}
        self.b = {groups.get(g, g): {names[g].get(i, i): _relabel(s, names[g], groups) for i, s in own.items()}
                  for g, own in self.b.items()}

    def _rows(self):
        """Menu rows both mods add to one menu: A's row gets a free number when B's has the same, and is left out when
        both show the same text (the player could not tell them apart, and one text id can hold one mod's text only)."""
        self.notes = []
        menus = [_menus(m) for m in (self.o, self.a, self.b)]
        for menu in menus[1]:
            if menu not in menus[2]:
                continue
            added = [menus[k][menu].keys() - menus[0].get(menu, {}).keys() for k in (1, 2)]
            for row in sorted(added[0], key=repr):
                lists = [s for own in self.a.values() for s in own.values()
                         if any(_is(c, _ROW) and c.trees == row for part in s.commands for c in part)]
                if not lists:
                    continue  # changed at another menu
                a, b = self.a[menu[0]][menu[1]], self.b[menu[0]][menu[1]]
                twin = next((r for r in sorted(added[1], key=repr) if r[1] == row[1]), None)
                if twin is not None:
                    if self._edit_row(menus, row, None) and (twin != row or _lead(a, row) != _lead(b, twin)):
                        self._conflict("group %s menu in state %s, new row with text %s" % (
                            _name(menu[0]), _name(menu[1]), show(row[1])), "row %s" % show(row[0]),
                            "row %s" % show(twin[0]), self._who(*lists))
                elif row[0][0] == "n" and any(r[0] == row[0] for r in added[1]):
                    free = self._free_row()
                    if self._edit_row(menus, row, free):
                        where = "%s group %s menu in state %s" % (self.place, _name(menu[0]), _name(menu[1]))
                        self.notes.append((menu[0], "%s: %s's new row %d is row %d (%s adds its own row %d)" % (
                            where, self._who(*lists), row[0][1], free, self.mod, row[0][1])))
            menus[1] = _menus(self.a)

    def _free_row(self):
        used = {x[1] for m in (self.o, self.a, self.b) for own in m.values() for s in own.values()
                for part in s.commands for c in part if _is(c, _ROW) for x in parts(c.trees[0]) if x[0] == "n"}
        used |= {n for m in (self.o, self.a, self.b) for own in m.values() for s in own.values() for c in s.conditions
                 for n in _picked(c)}
        return next(n for n in range(1, 1 << 16) if n not in used)

    def _edit_row(self, menus, row, number):
        """Gives A's new row (all of A's new rows of that number in the same menus) another number, or takes it out.
        False, and nothing changed, when the row (or, for a new number, its test) is the game's too."""
        if row[0][0] != "n":
            return False
        old = row[0][1]
        rows, where = {row}, set()
        while number is not None or not where:
            found = {m for m, own in menus[1].items() if rows & own.keys()}
            more = {r for m in found for r in menus[1][m] if r[0] == row[0]} if number is not None else rows
            if (found, more) == (where, rows):
                break
            rows, where = more, found
        if any(r in own for r in rows for own in menus[0].values()):
            return False
        games = {}
        for g, i in where:
            known = [c.tree for c in self.o.get(g, {}).get(i, State((), (), ())).conditions]
            games[g, i] = [c for c in self.a[g][i].conditions if old in _picked(c) and c.tree in known]
            if games[g, i] and number is not None:
                return False
        out = {}
        for g, states in self.a.items():
            out[g] = {}
            for i, state in states.items():
                commands = []
                for n, part in enumerate(state.commands):
                    kept = []
                    for c in part:
                        if _is(c, _ROW) and c.trees in rows:
                            if number is None:
                                continue
                            c = _command((c.bank, c.id, (number_code(number) + _END,) + c.args[1:]))
                        kept.append(c)
                    commands.append(tuple(kept))
                conditions = state.conditions
                if (g, i) in where:
                    shared = any(r[0] == row[0] for r in menus[1][g, i].keys() - rows)
                    if number is None and not shared:
                        conditions = _refresh([c for c in conditions if _picked(c) != {old} or c in games[g, i]])
                    elif number is not None:
                        conditions = _renumber(conditions, {old: number})
                out[g][i] = state._replace(conditions=tuple(conditions), commands=tuple(commands))
        for g, i in where if number is not None else ():
            for row in menus[1][g, i]:
                new = (("n", number),) + row[1:] if row in rows else row
                if _lead(self.a[g][i], row) != _lead(out[g][i], new):
                    return False
        self.a = out
        return True

    # The merge.

    def _merge(self):
        merged, gone, self.fell = {}, {}, set()
        for g in (*self.o, *(g for m in (self.b, self.a) for g in m if g not in self.o)):
            if g in merged:
                continue
            o, a, b = (m.get(g) for m in (self.o, self.a, self.b))
            if a is None or b is None:
                kept = a or b
                if g in self.o and kept:
                    gone[g] = kept
                    if any(s.who for s in kept.values()):
                        self._conflict("group %s" % _name(g), "changes it" if a else "deletes it",
                                       "changes it" if b else "deletes it", self._who(*(a or {}).values()))
                        if b:
                            merged[g] = kept
                elif kept:
                    merged[g] = kept
                continue
            if g not in self.o:
                merged[g] = a
                continue
            lines, conflicts = len(self.report.lines), self.report.conflicts
            try:
                if g in self.whole:
                    raise _Unsafe(self.whole[g])
                merged[g] = _Group(self, g, o, a, b).states
            except _Unsafe as why:
                del self.report.lines[lines:]
                self.report.conflicts = conflicts
                self._conflict("group %s" % _name(g), "changes it", "changes it", self._who(*a.values()))
                self.report.info("%s group %s: kept whole from %s (%s)" % (self.place, _name(g), self.mod, why))
                merged[g] = b
                self.fell.add(g)
        # A group one mod takes out stays while another mod's state runs it.
        while True:
            back = next((c.id for own in merged.values() for s in own.values() for c in s.commands[0]
                         if c.bank == _CALL and c.id in gone and c.id not in merged), None)
            if back is None:
                break
            merged[back] = gone[back]
            keeps, takes = ((self._who(*self.a[back].values()), self.mod) if back in self.a else
                            (self.mod, self._who(*(s for own in self.a.values() for s in own.values()))))
            self.report.conflict("%s group %s" % (self.place, _name(back)),
                                 [(keeps, "runs it"), (takes, "deletes it")], keeps)
        merged = {g: merged[g] for g in (*(g for g in self.o if g in merged), *(g for g in merged if g not in self.o))}
        self._idle(merged)
        return merged

    def _idle(self, merged):
        """A group one mod changes and runs, and that the merged script does not run any more."""
        runs = _running(merged)
        for own, who in ((self.a, None), (self.b, self.mod)):
            for g in [g for g in own if g in _running(own) - runs]:
                changed = [s for s in own[g].values() if s.who]
                if changed and g in merged:
                    name = who or self._who(*changed)
                    other = self.mod if who is None else self._who(*(s for x in self.a.values() for s in x.values()))
                    self.report.conflict("%s group %s" % (self.place, _name(g)),
                                         [(name, "changes it"), (other, "does not run it")], other)

    # After the merge.

    def _check(self, merged):
        """None, or (group, why) for something the merge got wrong: a call without what its group reads, a menu row
        that leads elsewhere than in its mod, or one that is not in the menu any more."""
        for g, states in merged.items():
            for i, state in states.items():
                for c in state.commands[0]:
                    if c.bank == _CALL and _is_new(c.id) and c.id not in merged:
                        return g, "state %s runs a group that is not in the merged script" % _name(i)
                    if c.bank == _CALL and c.id in merged and len(c.args) < _wants(merged[c.id]) and not any(
                            c.id in m and i in m.get(g, {}) and c in m[g][i].commands[0]
                            and len(c.args) < _wants(m[c.id]) for m in (self.o, self.a, self.b)):
                        return g, "state %s runs group %s with too few values" % (_name(i), _name(c.id))
        menus = _menus(merged)
        for menu, rows in menus.items():
            g, i = menu
            known = [own.get(menu) for own in self.menus]
            states = [m.get(g, {}).get(i) for m in (self.o, self.a, self.b)]
            for number in dict.fromkeys(row[0] for row in rows):
                alike = {row for row in rows if row[0] == number}
                if not any(alike <= (own or {}).keys() for own in known):
                    return g, "the menu in state %s would have two rows %s" % (_name(i), show(number))
            for row, times in rows.items():
                leads = [_lead(state, row) for state in states]
                has = [own is not None and row in own for own in known]
                if g in self.fell or not has[0] and has[2]:
                    wanted = [leads[2]] * has[2]
                elif not has[0]:
                    wanted = [leads[1]] * has[1]
                else:
                    wanted = [x for x, there in zip(leads[1:], has[1:]) if there and x != leads[0]] or leads[:1]
                ends, can = _lead(merged[g][i], row)
                if not can <= set().union(*(x[1] for x in leads)) or not any(
                        ends == x[0] and x[1] - leads[0][1] <= can for x in wanted):
                    return g, "menu row %s, text %s, in state %s does not lead where it led" % (
                        show(row[0]), show(row[1]), _name(i))
                if times > 1 and not any(2 in (own or {}).values() for own in known):
                    return g, "menu row %s, text %s, is twice in the list of state %s" % (
                        show(row[0]), show(row[1]), _name(i))
            missing = [sorted((own or {}).keys() - (known[0] or {}).keys() - rows.keys(), key=repr)
                       for own in known[1:]]
            if missing[1]:
                return g, "a new menu row, text %s, is not in the menu any more" % show(missing[1][0][1])
            for row in missing[0] if g not in self.fell else ():
                self._conflict("group %s menu in state %s, new row with text %s" % (
                    _name(g), _name(i), show(row[1])), "adds it", "changes the menu", self._who(states[1]))
        return None


def _refresh(conditions):
    """The conditions with code that gives each test the value it has: where a register does not hold what the test
    counts on (another mod's condition stands before it or the one that set it is gone), the value is computed there."""
    registers, out = {}, []
    for c in conditions:
        after = dict(registers)
        try:
            right = scan(c.code, after)[0] == c.tree
        except MergeError:
            right = False
        if not right:
            c, after = c._replace(code=c.alone), dict(registers)
            if scan(c.code, after)[0] != c.tree:
                raise MergeError("a talk script test does not read back")
        registers = after
        out.append(c)
    return out


def _renumber(conditions, rows):
    registers, alone, out = {}, {}, []
    for c in conditions:
        inline = scan(c.code, alone, inline=True, rows=rows)[1]
        tree, code = scan(c.code, registers, rows=rows)
        out.append(c._replace(code=code, tree=tree, alone=inline))
    return out


def _wants(states):
    """How many values a group reads from its caller."""
    def trees(c):
        yield c.tree
        yield from (t for x in c.commands for t in x.trees)
        for x in c.below:
            yield from trees(x)

    every = [t for s in states.values() for c in s.conditions for t in trees(c)]
    every += [t for s in states.values() for part in s.commands for c in part for t in c.trees]
    return max((x[1][1] + 1 for t in every for x in parts(t) if x[0] == "arg" and x[1][0] == "n"), default=0)


def _running(model):
    """The groups that run, from the first one of the script on."""
    seen, todo = set(), list(model)[:1]
    while todo:
        g = todo.pop()
        if g not in seen and g in model:
            seen.add(g)
            todo += [c.id for s in model[g].values() for c in s.commands[0] if c.bank == _CALL]
    return seen


def _reached(states):
    seen, todo = set(), [next(iter(states))]
    while todo:
        i = todo.pop()
        if i not in seen:
            seen.add(i)
            todo += [t for c in states[i].conditions for t in _targets(c)]
    return seen


def _apart(x, y):
    """Two tests that cannot hold together: they want different values of one thing."""
    def wants(tree):
        if tree[0] == "==" and tree[2][0] == "n":
            return {tree[1]: {tree[2][1]}}
        if tree[0] in ("&&", "||"):
            left, right = wants(tree[1]), wants(tree[2])
            if tree[0] == "||":
                return {k: left[k] | right[k] for k in left.keys() & right.keys()}
            return {k: left.get(k, right.get(k)) & right.get(k, left.get(k)) for k in left.keys() | right.keys()}
        return {}

    x, y = wants(x), wants(y)
    return any(not x[k] & y[k] for k in x.keys() & y.keys())


def _always(tree):
    return tree[0] == "n" and tree[1] != 0


def _alive(conditions):
    """The conditions that are ever tested: those up to the first that always holds."""
    out = []
    for c in conditions:
        out.append(_sig(c))
        if _always(c.tree):
            break
    return out


def _like_condition(x, y):
    a, b = _sig(x), _sig(y)
    if a == b:
        return 1
    if a[0] == b[0]:
        return 0.7
    return 0.4 if a[1:] == b[1:] else 0


def _like_command(x, y):
    if _what(x) == _what(y):
        return 1
    if (x.bank, x.id, len(x.args)) != (y.bank, y.id, len(y.args)) or not x.args:
        return 0
    same = [a == b for a, b in zip(x.trees, y.trees)]
    if _is(x, _ROW):  # a row is its number or its text; the flag alone says nothing
        return 0.5 if any(same[:2]) else 0
    if _is(x, _FLAG):
        return 0.5 if same[0] else 0
    return 0.7 * sum(same) / len(same)


class _Lines:
    """How a mod's list stands to the game's: pairs, and what it adds before each of the game's lines."""

    def __init__(self, old, new, like):
        self.pairs = _align(old, new, lambda i, j: like(old[i], new[j]))
        self.own = {i: new[j] for i, j in self.pairs.items()}
        places = {j: i for i, j in self.pairs.items()}
        self.added, at = {}, 0
        for j, line in enumerate(new):
            if j in places:
                at = places[j] + 1
            else:
                self.added.setdefault(at, []).append(line)

    def all_added(self):
        return [line for lines in self.added.values() for line in lines]


class _Group:
    def __init__(self, pair, g, o, a, b):
        self.pair, self.g, self.o, self.a, self.b = pair, g, o, a, b
        starts = [next(iter(x)) for x in (o, a, b)]
        if starts[1] != starts[0] and starts[2] not in (starts[0], starts[1]):
            raise _Unsafe("both mods give it another start state")
        both = [i for i in o if i in a and i in b]
        self.lines = {i: [_Lines(o[i].conditions, x[i].conditions, _like_condition) for x in (a, b)] for i in both}
        runs = _reached(a), _reached(b)
        self.detours()
        out, gone = {}, {}
        for i in o:
            if i in a and i in b:
                out[i] = self.state(i)
            elif i in a or i in b:
                kept = a.get(i) or b.get(i)
                if not _same(kept, o[i]):
                    raise _Unsafe("state %s: one mod takes it out, the other changes it" % _name(i))
                gone[i] = kept
        for x in (self.b, self.a):
            out.update((i, x[i]) for i in x if i not in o and i not in out)
        todo = list(out)
        while todo:
            i = todo.pop()
            for t in [t for c in out[i].conditions for t in _targets(c)]:
                if t not in out:
                    keeps, takes = (pair.mod, pair._who(*a.values())) if t in b else (pair._who(*a.values()), pair.mod)
                    pair.report.conflict("%s group %s state %s" % (pair.place, _name(g), _name(t)),
                                         [(keeps, "leads to it"), (takes, "takes it out")], keeps)
                    out[t] = gone[t]
                    todo.append(t)
        start = starts[1] if starts[1] != starts[0] else starts[2]
        if start not in out:
            raise _Unsafe("its start state is gone")
        order = [start] + [i for i in (*o, *out) if i in out and i != start]
        self.states = {i: out[i] for i in order}
        self.reached(*runs)

    def where(self, i):
        return "group %s state %s" % (_name(self.g), _name(i))

    def reached(self, before, needed):
        """What a mod changes and reaches (`before`: A's states that run, `needed`: B's) must be reached now too."""
        now = _reached(self.states)
        for i in self.b:
            if i in needed - now and self.b[i].who:
                raise _Unsafe("state %s would never run" % _name(i))
        lost = [i for i in self.a if i in before - now and self.a[i].who]
        told = "%s %s" % (self.pair.place, "group %s state" % _name(self.g))
        if any(told in line and line.startswith("CONFLICT") for line in self.pair.report.lines):
            lost = [i for i in lost if not _is_new(i)]
        for i in lost:
            self.pair._conflict(self.where(i), "changes it", "does not lead to it any more", self.pair._who(self.a[i]))

    def detours(self):
        """Both mods send one of the game's transitions, s -> t, through states of their own that end in t (the usual
        way to add a menu row behind a flag). Both keep theirs: s -> A's states -> B's states -> t. A new state that
        both have alike, behind the others, is where they meet instead of t."""
        self.through = {}
        edges = [{}, {}]
        for i, lines in self.lines.items():
            for k, c in enumerate(self.o[i].conditions):
                for n in (0, 1):
                    own = lines[n].own.get(k)
                    if own is not None and _sig(own) != _sig(c) and _sig(own, False) == _sig(c, False):
                        ends = [set(_targets(x)) for x in (c, own)]
                        if len(ends[0]) == len(ends[1]) == 1:
                            edges[n][i, k] = ends[0].pop(), ends[1].pop()
        for edge in [e for e in edges[0] if e in edges[1]]:
            (t, x), (_, y) = edges[0][edge], edges[1][edge]
            if x == y or edge in self.through:
                continue
            ways = self.way(self.a, x, t, edges[0]), self.way(self.b, y, t, edges[1])
            if None in ways or ways[0][2] != ways[1][2]:
                continue
            orders = [(0, 1, y), (1, 0, x)]
            if self.moves(self.a, ways[0][0]) and not self.moves(self.b, ways[1][0]):
                orders.reverse()
            for first, second, end in orders:
                states, entries, meet = ways[first]
                if not ways[second][0]:  # the other mod goes there directly
                    self.through[edge] = first
                    break
                if all(e in edges[second] and edges[second][e] == (t, end) for e in entries):
                    self.through.update(dict.fromkeys(entries, first))
                    own = dict(self.b if first else self.a)
                    for i in states:
                        own[i] = _relabel(own[i], {meet: end}, {})
                    if first:
                        self.b = own
                    else:
                        self.a = own
                    break

    def moves(self, own, states):
        """Whether these new states add a row of the game's (Leave, mostly): those come last, or the list would go on
        behind it."""
        games = {_what(c) for s in self.o.values() for c in s.commands[0] if _is(c, _ROW)}
        return any(_what(c) in games for i in states for c in own[i].commands[0])

    def way(self, own, start, t, edges):
        """(the states of a mod's detour from `start`, the game's transitions that lead into it, the one state it ends
        in: t, or a new state of both mods), or None when it is not one."""
        states, todo, ends = set(), [start], set()
        while todo:
            i = todo.pop()
            if i == t or _is_new(i) and i in self.a and i in self.b:
                ends.add(i)
            elif not _is_new(i):
                return None
            elif i not in states:
                states.add(i)
                for c in own[i].conditions:
                    leaves = [c]
                    while leaves:
                        x = leaves.pop()
                        leaves += x.below
                        if x.target is None and not x.below or any(y.bank == 7 for y in x.commands):
                            return None
                    todo += _targets(c)
        if len(ends) != 1:
            return None
        entries = {e for e, (old, new) in edges.items() if new in states}
        if any(edges[e][0] != t for e in entries):
            return None
        for i, state in own.items():
            if i not in states:
                into = sum(new in states for c in state.conditions for new in _targets(c))
                if into != sum(e[0] == i for e in entries):
                    return None
        return states, entries, ends.pop()

    def state(self, i):
        o, a, b = self.o[i], self.a[i], self.b[i]
        if _same(a, o) or _same(a, b):
            return b._replace(who=a.who | b.who)
        if _same(b, o):
            return a
        commands = tuple(self.commands(i, n, *(x.commands[n] for x in (o, a, b))) for n in range(3))
        return State(self.conditions(i, o, a, b), commands, a.who | b.who)

    def conflict(self, i, what, a, b):
        self.pair._conflict("%s %s" % (self.where(i), what), a, b, self.pair._who(self.a[i]))

    def line(self, i, what, old, x, y, key, shown):
        """One of the game's lines in A (x) and B (y), None where a mod takes it out."""
        old, one, two = (None if c is None else key(c) for c in (old, x, y))
        if two == old:
            return x
        if one not in (old, two):
            self.conflict(i, what, *("takes it out" if c is None else shown(c) for c in (x, y)))
        return y

    def conditions(self, i, o, a, b):
        sig = [[_sig(c) for c in x.conditions] for x in (o, a, b)]
        if sig[1] == sig[0] or sig[1] == sig[2]:
            return b.conditions
        if sig[2] == sig[0]:
            return a.conditions
        lines = self.lines[i]
        news = [x.all_added() for x in lines]
        have = [_sig(c) for c in news[1]]
        ours = {id(c) for c in news[0] if _sig(c) not in have}
        for c in news[0]:
            clash = next((x for x in news[1] if x.tree == c.tree), None)
            if id(c) in ours and clash is not None:
                self.conflict(i, "condition", _show_condition(c), _show_condition(clash))
                ours.discard(id(c))
        out = []
        for k in range(len(o.conditions) + 1):
            mine, theirs = [c for c in lines[0].added.get(k, ()) if id(c) in ours], lines[1].added.get(k, [])
            free = all(_apart(x.tree, y.tree) for x in mine for y in theirs)
            out += mine + theirs if free else theirs + mine
            if k == len(o.conditions):
                break
            x, y = lines[0].own.get(k), lines[1].own.get(k)
            if (i, k) in self.through:
                y = (x, y)[self.through[i, k]]
            else:
                y = self.line(i, "condition %d" % k, o.conditions[k], x, y, _sig, _show_condition)
            if y is not None:
                out.append(y)
        # Conditions are tested in order and the first that holds decides.
        alive, merged = _alive(out), [_sig(c) for c in out]
        if any(s in merged and s not in alive and s not in sig[0] for s in _alive(b.conditions)):
            self.conflict(i, "conditions", "adds one that always holds", "adds one behind it")
            return b.conditions
        for x in (c for c in out if id(c) in ours):
            other = next((y for y in news[1] if not _apart(x.tree, y.tree)), None)
            if other is not None:
                name = self.pair._who(self.a[i])
                self.pair._conflict(self.where(i) + " when both conditions hold", _show_condition(x),
                                    _show_condition(other), name,
                                    name if out.index(x) < out.index(other) else self.pair.mod)
        return tuple(_refresh(out))

    def commands(self, i, n, o, a, b):
        sig = [[_what(c) for c in x] for x in (o, a, b)]
        if sig[1] == sig[0] or sig[1] == sig[2]:
            return b
        if sig[2] == sig[0]:
            return a
        lines = [_Lines(o, x, _like_command) for x in (a, b)]
        news = [x.all_added() for x in lines]
        have = [_what(c) for c in news[1]]
        ours = {id(c) for c in news[0] if _what(c) not in have}
        what = _LISTS[n] + " commands"
        # Rows, flags and debug labels stand side by side; anything else opens, waits or runs something.
        plain = lambda c: _is(c, _ROW) or _is(c, _FLAG) or _is(c, _LABEL)
        active = [[c for c in news[0] if id(c) in ours and not plain(c)], [c for c in news[1] if not plain(c)]]
        if all(active):
            self.conflict(i, what, *("adds " + ", ".join(map(_show_command, x)) for x in active))
            return b
        for c in news[0]:
            clash = next((x for x in news[1] if _is(c, _FLAG) and _is(x, _FLAG) and x.trees[0] == c.trees[0]), None)
            if id(c) in ours and clash is not None:
                self.conflict(i, what, _show_command(c), _show_command(clash))
                ours.discard(id(c))
        out = []
        for k in range(len(o) + 1):
            out += [c for c in lines[0].added.get(k, ()) if id(c) in ours] + lines[1].added.get(k, [])
            if k == len(o):
                break
            y = self.line(i, "%s command %d" % (_LISTS[n], k), o[k], lines[0].own.get(k), lines[1].own.get(k), _what,
                          _show_command)
            if y is not None:
                out.append(y)
        if sum(c.bank == _CALL for c in out) > 1:  # a state runs one group at a time
            self.conflict(i, what, "runs a group", "runs another")
            return b
        return tuple(out)


def _numbered(model):
    """The model as read_script gives a script: states numbered 0, 1, 2... as in every script of the game, a new group
    under its own id, or the next free one below the others when that is taken."""
    ids = {g: g for g in model if not _is_new(g)}
    for g in model:
        if _is_new(g):
            free = min([i for i in ids.values() if i > 1 << 30], default=1 << 31) - 1
            ids[g] = free if g[1] in ids.values() else g[1]

    def commands(cs):
        return tuple((c.bank, ids.get(c.id, c.id) if c.bank == _CALL else c.id, c.args) for c in cs)

    def conditions(cs, numbers):
        return tuple((None if c.target is None else numbers[c.target], commands(c.commands),
                      conditions(c.below, numbers), c.code) for c in cs)

    groups = []
    for g, states in model.items():
        numbers = {i: n for n, i in enumerate(states)}
        groups.append((ids[g], [(numbers[i], conditions(s.conditions, numbers), *map(commands, s.commands))
                                for i, s in states.items()]))
    return groups


def merge_esd(place, vanilla, mods, report):
    """`vanilla`: the game's script; `mods`: [(mod, bytes)] in merge order. Returns (bytes, states changed)."""
    if vanilla is None:
        raise MergeError("no original talk script")
    meta, base = _load(vanilla)
    order = [mod for mod, _ in mods]
    loaded = [_load(data, mod, base)[1] for mod, data in mods]
    model = loaded[0] if loaded else base
    for n in range(1, len(loaded)):
        model = _Pair(place, base, model, loaded[n], order[n], order[:n + 1], report).model
    script = (*meta, _numbered(model))
    result = write_script(script)
    if read_script(result)[1:] != script[1:]:  # the header holds the sizes
        raise MergeError("talk script read-back mismatch")
    changed = {(g, i) for m in loaded for g in {*m, *base} for i in {*m.get(g, {}), *base.get(g, {})}
               if not _same(m.get(g, {}).get(i), base.get(g, {}).get(i))}
    return result, len(changed)
