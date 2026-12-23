"""Talk scripts (t*.esd, 64-bit "fsSL"): the file as nested values, and back. Every talk script of the game writes back
byte-identical (roundtrip.py).

A 0x6c byte header, then one block whose offsets count from the block: script id (24 bytes), the group table, and arrays
in this order: groups, states, conditions, commands, arguments, condition lists, expressions, the script's name
(UTF-16). A group is a state machine: id, first state, state count, start state; behind its states stands a copy of the
start state. A state has a list of conditions and three of commands; a condition a target state or -1, commands, a list
of conditions below it and an expression; a command its bank, id and a list of arguments, each an expression.

What this module gives and takes:
  script     (header, script id, name, [(group id, [state, ...])])
  state      (state id, conditions, entry commands, exit commands, while commands)
  condition  (number of the target state in its group or None, commands, conditions below it, expression)
  command    (bank, id, (argument expression, ...)); bank 6 runs the group with that id, bank 7 returns from the group

An expression is byte code in reverse Polish notation; scan() reads it."""
import struct

from common import MergeError

HEAD = 0x6c
_SIZE = dict(group=0x20, state=0x48, condition=0x38, command=0x18, argument=0x10, list=8)
_COUNTS = dict(state=0x30, condition=0x38, command=0x40, argument=0x48, list=0x50)
_FIXED = struct.Struct("<5i")  # after the magic: 1, 2, 2, 0x54, block size


def read_script(data):
    if len(data) < HEAD + 0x48 or data[:4] != b"fsSL" or _FIXED.unpack_from(data, 4)[:4] != (1, 2, 2, 0x54):
        raise MergeError("unsupported talk script header")
    size, = struct.unpack_from("<i", data, 0x14)
    # Some tools pad the file past the size its header gives.
    if size < 0x48 or not 0 <= len(data) - HEAD - size < 16:
        raise MergeError("the talk script's size is not its header's")
    block = data[HEAD:HEAD + size]

    def q(at):
        if not 0 <= at <= size - 8:
            raise MergeError("talk script offset outside the file")
        return struct.unpack_from("<q", block, at)[0]

    def run(at, count, kind):
        if count < 0 or count and not 0x48 <= at <= size - count * _SIZE[kind]:
            raise MergeError("talk script %s outside the file" % kind)
        return range(at, at + count * _SIZE[kind], _SIZE[kind]) if count else ()

    def expression(at):
        start, length = q(at), q(at + 8)
        if length < 1 or start < 0 or start + length > size:
            raise MergeError("talk script expression outside the file")
        return block[start:start + length]

    def commands(at):
        return tuple((*struct.unpack_from("<ii", block, c),
                      tuple(expression(a) for a in run(q(c + 8), q(c + 16), "argument")))
                     for c in run(q(at), q(at + 8), "command"))

    def conditions(at, first, count, depth=0):
        if depth > 8:
            raise MergeError("talk script conditions nest too deep")
        out = []
        for entry in run(q(at), q(at + 8), "list"):
            c = q(entry)
            target = q(c)
            if target != -1:
                target, rest = divmod(target - first, _SIZE["state"])
                if rest or not 0 <= target < count:
                    raise MergeError("a talk script condition leads out of its group")
            out.append((None if target == -1 else target, commands(c + 8), conditions(c + 24, first, count, depth + 1),
                        expression(c + 40)))
        return tuple(out)

    groups = []
    for g in run(q(0x18), q(0x20), "group"):
        first, count = q(g + 8), q(g + 16)
        states = [(q(s), conditions(s + 8, first, count), commands(s + 24), commands(s + 40), commands(s + 56))
                  for s in run(first, count, "state")]
        if q(g + 24) != first or not states or len({s[0] for s in states}) != len(states):
            raise MergeError("unsupported talk script group")
        groups.append((q(g), states))
    if len({gid for gid, _ in groups}) != len(groups):
        raise MergeError("a talk script lists a group twice")
    name, length = q(0x28), 2 * q(0x30)
    if name == -1 and not length:  # some tools leave the name out
        name = size
    if length < 0 or name < 0 or name + length > size:
        raise MergeError("the talk script's name lies outside the file")
    return data[:HEAD], block[:0x18], block[name:name + length], groups


def write_script(script):
    """The file in the order the game's own tool wrote it: conditions that are equal in a group are stored once."""
    header, script_id, name, groups = script
    conds, number, code = [], {}, bytearray()
    lists, cmds, args = [], [], []

    def cond(g, c):
        if (g, c) not in number:
            number[g, c] = len(conds)
            conds.append((g, c, len(code), []))
            code.extend(c[3])
        return number[g, c]

    def cond_list(refs):
        lists.extend(refs)
        return (len(lists) - len(refs) if refs else None), len(refs)

    def command_list(commands):
        at = len(cmds)
        for bank, command, arguments in commands:
            cmds.append((bank, command, len(args) if arguments else None, len(arguments)))
            for argument in arguments:
                args.append((len(code), len(argument)))
                code.extend(argument)
        return (at if commands else None), len(commands)

    def below(g, c):
        refs = conds[number[g, c]][3]
        if c[2] and not refs:
            refs += [cond(g, x) for x in c[2]]
            for x in c[2]:
                below(g, x)

    top = [[[cond(g, c) for c in state[1]] for state in states] for g, (_, states) in enumerate(groups)]
    rows = []
    for (_, states), refs in zip(groups, top):
        rows.append([[state[0], cond_list(r)] for state, r in zip(states, refs)])
        cond_list(refs[0])  # the start state's list again, which nothing uses
    for g, (_, states) in enumerate(groups):
        for state, row in zip(states, rows[g]):
            for c in state[1]:
                below(g, c)
            row += [command_list(commands) for commands in state[2:]]
    tails = [(command_list(c[1]), cond_list(refs)) for _, c, _, refs in conds]

    at = 0x48
    start = {}
    for kind, count in (("group", len(groups)), ("state", sum(len(r) + 1 for r in rows)), ("condition", len(conds)),
                        ("command", len(cmds)), ("argument", len(args)), ("list", len(lists))):
        start[kind] = at
        at += count * _SIZE[kind]

    def ref(kind, index):
        return -1 if index is None else start[kind] + index * _SIZE[kind]

    out = bytearray(script_id)
    names = at + len(code)
    out += struct.pack("<6q", start["group"] if groups else -1, len(groups), names + (names & 1), len(name) // 2,
                       -1, -1)
    first, total = [], 0
    for (gid, _), row in zip(groups, rows):
        first.append(ref("state", total))
        out += struct.pack("<4q", gid, first[-1], len(row), first[-1])
        total += len(row) + 1
    for row in rows:
        for state, refs, *commands in row + row[:1]:
            out += struct.pack("<3q", state, ref("list", refs[0]), refs[1])
            for index, count in commands:
                out += struct.pack("<2q", ref("command", index), count)
    for (g, c, offset, _), (passes, refs) in zip(conds, tails):
        out += struct.pack("<7q", -1 if c[0] is None else first[g] + c[0] * _SIZE["state"], ref("command", passes[0]),
                           passes[1], ref("list", refs[0]), refs[1], at + offset, len(c[3]))
    for bank, command, index, count in cmds:
        out += struct.pack("<iiqq", bank, command, ref("argument", index), count)
    for offset, length in args:
        out += struct.pack("<qq", at + offset, length)
    for index in lists:
        out += struct.pack("<q", ref("condition", index))
    out += code + bytes(names & 1) + name
    counts = dict(state=total, condition=len(conds), command=len(cmds), argument=len(args), list=len(lists))
    head = bytearray(header)
    for field, value_ in ((0x14, len(out)), (0x4c, start["list"]), (0x54, names), (0x58, len(name) // 2),
                          (0x5c, len(out)), (0x64, len(out)), *((_COUNTS[kind], n) for kind, n in counts.items())):
        struct.pack_into("<i", head, field, value_)
    return bytes(head + out)


# Expressions. A tree is a tuple: ("n", integer), ("f", number as a 32-bit float), ("s", text), ("call", function, ...),
# ("arg", index) an argument of the running group, ("result",) / ("running",) the called group's state, ("not", x),
# ("neg", x), ("stop", x) and (operator, left, right).
OPERATORS = {0x8c: "+", 0x8e: "-", 0x8f: "*", 0x90: "/", 0x91: "<=", 0x92: ">=", 0x93: "<", 0x94: ">", 0x95: "==",
             0x96: "!=", 0x98: "&&", 0x99: "||"}
_TRUTH = {"&&", "||", "not", "==", "!=", "<", ">", "<=", ">="}
_FOLD = {"+": lambda a, b: a + b, "-": lambda a, b: a - b, "*": lambda a, b: a * b}
PICK = ("call", ("n", 23))  # f23(): the number of the menu row the player picked, 0 for none


def number_code(value):
    return bytes([value + 64]) if -64 <= value < 64 else b"\x82" + struct.pack("<i", value)


def _float(value):
    return "f", struct.unpack("<f", struct.pack("<f", value))[0]


def scan(code, registers, inline=False, rows=None):
    """(tree, code) of an expression. `registers`: {number: (tree, code)}, what the state's expressions before this one
    kept; updated. In the tree a kept value stands for its register, so two ways to write one test compare the same.
    The code comes back as it is, with `inline` with the values in place of the registers, and with `rows`
    {old: new} with the row numbers that a pick is compared with replaced."""
    stack, at, stopped = [], 0, False

    def pop():
        if not stack:
            raise MergeError("a talk script expression that takes a value it does not have")
        return stack.pop()

    while at < len(code):
        op, begin = code[at], at
        at += 1
        if op < 0x80:
            tree = "n", op - 64
        elif op == 0x80:
            tree, at = ("f", struct.unpack_from("<f", code, at)[0]), at + 4
        elif op == 0x81:
            tree, at = _float(struct.unpack_from("<d", code, at)[0]), at + 8
        elif op == 0x82:
            tree, at = ("n", struct.unpack_from("<i", code, at)[0]), at + 4
        elif op == 0xa5:
            end = at
            while code[end:end + 2] not in (b"\0\0", b""):
                end += 2
            tree, at = ("s", code[at:end].decode("utf-16-le")), end + 2
        elif op in (0xb9, 0xba):
            tree = ("result",) if op == 0xb9 else ("running",)
        elif 0xaf <= op <= 0xb6:
            if op - 0xaf not in registers:
                raise MergeError("a talk script expression reads a register its state does not set before")
            tree, kept = registers[op - 0xaf]
            stack.append((tree, kept if inline else code[begin:at]))
            continue
        elif op == 0xa1:
            break
        else:
            if op in OPERATORS:
                (right, right_code), (left, left_code) = pop(), pop()
                if op in (0x95, 0x96) and rows and left == PICK and right[0] == "n" and right[1] in rows:
                    right = "n", rows[right[1]]
                    right_code = number_code(right[1])
                name = OPERATORS[op]
                tree = name, left, right
                if name in _FOLD and left[0] == right[0] == "n" and abs(_FOLD[name](left[1], right[1])) < 1 << 31:
                    tree = "n", _FOLD[name](left[1], right[1])
                elif name == "==" and right == ("n", 1) and left[0] in _TRUTH:
                    tree = left  # (a < b) == 1
                body = left_code + right_code
            elif 0x84 <= op <= 0x8a:
                parts = [pop() for _ in range(op - 0x84 + 1)][::-1]
                tree, body = ("call",) + tuple(t for t, _ in parts), b"".join(c for _, c in parts)
            else:
                tree, body = pop()
                if op == 0x8d:
                    tree = ("n", -tree[1]) if tree[0] == "n" else ("neg", tree)
                elif op == 0x9a:
                    tree = "not", tree
                elif op == 0xb7:
                    tree, stopped = ("stop", tree), True
                elif op == 0xb8:
                    tree = "arg", tree
                elif 0xa7 <= op <= 0xae:
                    if stopped:  # not always reached: no expression can count on it
                        registers.pop(op - 0xa7, None)
                    else:
                        registers[op - 0xa7] = tree, body
                elif op != 0xa6:  # 0xa6 stands behind calls and tests; the value stays
                    raise MergeError("unknown talk script operation 0x%02x" % op)
            stack.append((tree, body + code[begin:at]))
            continue
        stack.append((tree, code[begin:at]))
    if op != 0xa1 or at != len(code) or len(stack) != 1:
        raise MergeError("a talk script expression does not end in one value")
    return _plain(stack[0][0]), stack[0][1] + b"\xa1"


def _plain(tree, whole=True):
    """Without the early stops that change nothing: where a part of a chain of && is false, all of it is false."""
    if tree[0] == "stop" and whole:
        return _plain(tree[1])
    return (tree[0],) + tuple(_plain(x, whole and tree[0] == "&&") if isinstance(x, tuple) else x for x in tree[1:])


def parts(tree):
    yield tree
    for x in tree[1:]:
        if isinstance(x, tuple):
            yield from parts(x)


def value(tree, pick):
    """What the tree gives when the player picked row `pick`: a number, or None when that does not decide it."""
    if tree[0] in ("n", "f"):
        return tree[1]
    if tree == PICK:
        return pick
    if tree[0] == "not":
        x = value(tree[1], pick)
        return None if x is None else int(not x)
    if tree[0] in ("&&", "||"):
        sides = [value(x, pick) for x in tree[1:]]
        decided = tree[0] == "||"
        if any(x is not None and bool(x) == decided for x in sides):
            return int(decided)
        return None if None in sides else int(not decided)
    if tree[0] in _TRUTH:
        a, b = value(tree[1], pick), value(tree[2], pick)
        if a is None or b is None:
            return None
        return int({"==": a == b, "!=": a != b, "<": a < b, ">": a > b, "<=": a <= b, ">=": a >= b}[tree[0]])
    return None


def show(tree):
    """A tree in a log line."""
    kind = tree[0]
    if kind == "n":
        return str(tree[1])
    if kind == "f":
        return "%.7g" % tree[1]
    if kind == "s":
        return '"%s"' % tree[1]
    if kind == "call":
        return "f%s(%s)" % (show(tree[1]), ", ".join(map(show, tree[2:])))
    if kind in ("result", "running"):
        return kind
    if len(tree) == 2:
        return "%s(%s)" % (kind, show(tree[1]))
    return "(%s %s %s)" % (show(tree[1]), kind, show(tree[2]))
