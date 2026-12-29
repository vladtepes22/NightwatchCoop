"""What qa.py may leave out: the slow checks whose code did not change.

A co-op row names in tools/qa_scenarios.json what it covers (`covers`: path patterns from the repo's root, `*` within a folder,
`**` across folders, `@name` a group from GROUPS). A row runs when a covered path or the row itself changed since the
reference: the newest release tag behind HEAD for a merge or a release, the diff base for a change. `join` always runs. In doubt
a check runs: a row without `covers`, no tag, a row git cannot show at the reference. `"by_hand": "<why>"` keeps a row out of
every level (--scenario runs it). The harness (tools/smoke-*.py) is not in `covers`: `join` proves it, and whoever changes how
rows run also runs them once with --all.
"""
import json
import re

PARTY, NET = 'engine/gpu/shim/party/', 'engine/gpu/shim/net/'
GROUPS = {
    # The guest's world inside the host's: the join itself, deaths, respawn, spectating.
    '@session': [PARTY + 'party_b2*', PARTY + 'party_dsummon*', PARTY + 'party_phantom*', PARTY + 'party_death_rules.h'],
    # The party's own link between two games and what starts it.
    '@link': [PARTY + 'party_link*', PARTY + 'party_runtime*', NET + 'party_transport*', NET + 'party_udp*'],
    # The scripted steps a row is played with.
    '@steps': [PARTY + 'party_director*'],
    # The relay of last resort, both ends of it.
    '@relay': [NET + 'party_srelay*', PARTY + 'online_relay*', 'tools/relay-server/*.js', 'tools/relay-server/package.json'],
}
ALWAYS = ('join',)
# Co-op code that no row names: a change there runs these two, which go through the most of a session.
BROAD = ('core', 'deaths')
COOP_CODE = [PARTY + '*.cpp', PARTY + '*.h', NET + '*.cpp', NET + '*.h']

# The slow layers a merge or a release may leave out, with what they depend on ('gpu': native's gpu-labelled tests).
# The fast native suite, python, tools, relay (a second), launcher, build, smoke and privacy always run.
LAYER_COVERS = {
    'gpu': ['engine/gpu/shadps4/**', 'engine/gpu/shim/*', 'engine/gpu/shim/engine/**', 'engine/gpu/cmake/**',
            'engine/gpu/CMakeLists.txt', 'engine/gpu/third_party/**', 'engine/tests/**', 'engine/build.sh', '.gitmodules'],
    'generator': ['tools/randomizer/**'],
    # Never with --package: that run compares the package's generator with the tree's.
    'world': ['tools/randomizer/**', 'tools/package-seamless.ps1', 'launcher/windows/BloodborneLauncher/Core/**',
              'launcher/windows/BloodborneLauncher/*.csproj', 'launcher/windows/SeamlessTests/**'],
    'worker': ['tools/online-worker/**'],
}


def matches(path, pattern):
    """`*`: anything within one folder; `**`: across folders."""
    rx = ''.join('.*' if part == '**' else '[^/]*' if part == '*' else re.escape(part)
                 for part in re.split(r'(\*\*|\*)', pattern))
    return re.fullmatch(rx, path) is not None


def expand(covers):
    return [p for item in covers for p in (GROUPS[item] if item.startswith('@') else [item])]


def covered(paths, covers):
    """The first of `paths` that `covers` names, or None."""
    patterns = expand(covers)
    return next((path for path in paths if any(matches(path, p) for p in patterns)), None)


def pick_rows(rows, paths, reference, before=None, everything=False):
    """({row: why it runs}, {row: why not}). `paths`: what changed since `reference` (None: no reference); `before`: the
    rows as they were there (None: unknown)."""
    run, skipped = {}, {}
    orphan = unnamed(rows, paths)
    for name, row in rows.items():
        if row.get('by_hand'):
            skipped[name] = f"by hand only ({row['by_hand']})"
        elif name in ALWAYS:
            run[name] = 'always'
        elif everything:
            run[name] = '--all'
        elif reference is None:
            run[name] = 'nothing to compare with'
        elif not row.get('covers'):
            run[name] = 'names no covers'
        elif before is None or name not in before or played(before[name]) != played(row):
            run[name] = f'the row changed since {reference}'
        elif path := covered(paths, row['covers']):
            run[name] = path
        elif orphan and name in BROAD:
            run[name] = f'{orphan[0]} is in no row\'s covers' + (f' ({len(orphan)} such files)' if len(orphan) > 1 else '')
        else:
            skipped[name] = f'unchanged since {reference}'
    return run, skipped


def unnamed(rows, paths):
    """The changed co-op sources that only the rows that always run cover."""
    named = [p for name, row in rows.items() if name not in ALWAYS for p in expand(row.get('covers') or [])]
    return [path for path in paths if any(matches(path, p) for p in COOP_CODE) and not any(matches(path, p) for p in named)]


def played(row):
    """A row without its words: what a run does with it."""
    return {k: v for k, v in row.items() if k not in ('about', 'covers')}


def pick_layers(layers, paths, reference, everything=False, package=False):
    """{layer: why it is left out} for the slow layers of `layers` ('gpu' belongs to native)."""
    if everything or reference is None:
        return {}
    return {layer: f'unchanged since {reference}' for layer, covers in LAYER_COVERS.items()
            if ('native' if layer == 'gpu' else layer) in layers and not (layer == 'world' and package)
            and covered(paths, covers) is None}


def rows_at(git, reference):
    """tools/qa_scenarios.json as it was at `reference`, or None."""
    try:
        return json.loads(git('show', f'{reference}:tools/qa_scenarios.json'))
    except ValueError:
        return None


def release_tag(git):
    """The newest stable release tag (v*, no beta: a row that failed or was left out there must not count as run) behind
    HEAD, not one on HEAD itself (its own release compares with the one before), or None."""
    head = git('rev-parse', 'HEAD').strip()
    tags = git('for-each-ref', '--merged', 'HEAD', '--sort=-creatordate', '--format=%(refname:short)', 'refs/tags/v*').split()
    return next((tag for tag in tags if '-' not in tag and git('rev-parse', f'{tag}^{{commit}}').strip() != head), None)
