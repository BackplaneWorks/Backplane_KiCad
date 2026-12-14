#!/usr/bin/env bash
# Dry-run a branch into an integration branch without touching any worktree or running ninja:
# reports merge conflicts (git merge-tree) and syntax-checks every changed .cpp that the
# reference build knows, with that build's own compile flags.
#
#   bp138_merge_check.sh <branch> [<into>=feat/bp138-megacook] [<build dir>=/data/kicad-test/build-bp138]
#
# Run it from the worktree of <branch>; JOBS (default 3) bounds the parallel compiles.
set -u
branch=${1:?branch}
into=${2:-feat/bp138-megacook}
build=${3:-/data/kicad-test/build-bp138}
jobs=${JOBS:-3}
top=$(git rev-parse --show-toplevel) || exit 2
base=$(git merge-base "$into" "$branch") || exit 2

echo "== $branch ($(git rev-parse --short "$branch")) -> $into ($(git rev-parse --short "$into")), base ${base:0:11}"
git log --oneline "$into..$branch" | sed 's/^/   /'

rc=0
if ! out=$(git merge-tree --write-tree --name-only "$into" "$branch" 2>&1); then
    echo "CONFLICTS:"; echo "$out" | sed -n '2,$p' | sed 's/^/   /'; rc=1
else
    echo "merge: clean (tree ${out:0:11})"
fi

if [ "$(git rev-parse HEAD)" != "$(git rev-parse "$branch")" ]; then
    echo "syntax: skipped, $top is not at $branch"; exit $rc
fi

srcroot=$(python3 -c "
import re,sys
m=re.search(r'CMAKE_HOME_DIRECTORY:INTERNAL=(.*)', open('$build/CMakeCache.txt').read())
print(m.group(1))")

git diff --name-only --diff-filter=AM "$base" "$branch" -- '*.cpp' > /tmp/bp138_mc_$$.files
python3 - "$build" "$srcroot" "$top" /tmp/bp138_mc_$$.files > /tmp/bp138_mc_$$.cmds <<'PY'
import json, os, shlex, sys
build, srcroot, top, files = sys.argv[1:5]
cc = {c['file']: c for c in json.load(open(build + '/compile_commands.json'))}
bydir = {}
for c in cc.values():
    bydir.setdefault(os.path.dirname(c['file']), c)
for rel in open(files).read().split():
    ref = cc.get(os.path.join(srcroot, rel))
    orig = os.path.join(srcroot, rel)
    if ref is None:
        # A new file: borrow the flags of a neighbour in the same directory
        ref = bydir.get(os.path.dirname(orig))
        if ref is None:
            print('echo "   ?? %s: no compile flags known, not checked"' % rel)
            continue
    out, skip = [], False
    for x in shlex.split(ref['command']):
        if skip:
            skip = False
        elif x in ('-o', '-MF', '-MT'):
            skip = True
        elif x in ('-MD', '-c') or x.endswith('ccache'):
            pass
        elif x == ref['file']:
            out.append(os.path.join(top, rel))
        else:
            out.append(x.replace(srcroot + '/', top + '/').replace(srcroot + ' ', top + ' ')
                       if not x.startswith(build) else x)
    out = [top if x == srcroot else x for x in out]
    out = [('-I' + top) if x == '-I' + srcroot else x for x in out]
    cmd = 'cd %s && %s -fsyntax-only -w' % (shlex.quote(ref['directory']), ' '.join(map(shlex.quote, out)))
    print('if %s 2>/tmp/bp138_mc_err_$$_%d; then echo "   ok %s"; else echo "   FAIL %s"; grep -m5 "error" /tmp/bp138_mc_err_$$_%d | sed "s/^/      /"; fi; rm -f /tmp/bp138_mc_err_$$_%d'
          % (cmd, abs(hash(rel)), rel, rel, abs(hash(rel)), abs(hash(rel))))
PY
n=$(wc -l < /tmp/bp138_mc_$$.cmds)
echo "syntax: $n translation units, $jobs at a time"
res=$(xargs -d '\n' -P "$jobs" -I{} bash -c '{}' < /tmp/bp138_mc_$$.cmds)
echo "$res" | grep -v "^   ok" ; echo "   $(echo "$res" | grep -c '^   ok') ok"
echo "$res" | grep -q "FAIL" && rc=1
rm -f /tmp/bp138_mc_$$.*
exit $rc
