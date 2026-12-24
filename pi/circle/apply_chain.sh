#!/bin/sh
# apply_chain.sh CLEAN TREE PATCH...: bring TREE to "CLEAN plus exactly these patches, in this order", from a known state.
#
# CLEAN is the unpatched Circle checkout (pi/circle/build/circle), TREE a copy of it that earlier builds may have patched.
# The files the patches touch are compared byte for byte with CLEAN plus the first k patches, for k = 0..n:
#   k = n   the tree already has exactly these patches: nothing to do (idempotent)
#   k < n   the tree has the first k: the rest are applied (a clean tree is k = 0)
#   none    a stale or foreign version of a patch, a patch applied out of order, or a hand edit: stop, naming the tree, the
#           nearest known state and the files that differ. Never patch on top of an unknown state.
# This replaces a marker grep per patch, which accepted a tree that had an older version of a patch (the marker is the same)
# and never noticed a patch missing in the middle of a chain. The patches of one chain must be all that touch their files
# (the http and tcp chains of build.sh are); a patch from another chain on the same file is reported as an unknown state.
# Patches are applied with -F0 (no fuzz, stricter than a bare `patch -p1`): a context line that moved is a changed Circle and
# stops here, not a silently shifted hunk. Every patch of the chains applies without fuzz to the Circle in use.
# Exit 0 on success; 1 for an unknown state or a patch that does not apply to CLEAN. Needs only sh, awk, cmp and patch.
set -eu
for t in awk cmp diff mktemp patch sort; do
  command -v "$t" >/dev/null 2>&1 || { echo "apply_chain: $t is not installed (needs awk, cmp, diff, mktemp, patch, sort)" >&2; exit 2; }
done
[ $# -ge 3 ] || { echo "usage: apply_chain.sh CLEAN TREE PATCH..." >&2; exit 2; }
CLEAN=$(cd "$1" && pwd); TREE=$(cd "$2" && pwd); shift 2
N=$#
# absolute patch paths: the patches are read from inside CLEAN-sized scratch and TREE directories
i=0; while [ "$i" -lt "$N" ]; do set -- "$@" "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; shift; i=$((i+1)); done
SCRATCH=$(mktemp -d "${TMPDIR:-/tmp}/apply_chain.XXXXXX"); trap 'rm -rf "$SCRATCH"' EXIT; trap 'exit 1' INT TERM
# the paths the patches change (the +++ lines, minus the a/ b/ prefix and the timestamp)
FILES=$(for p in "$@"; do awk '/^\+\+\+ /{sub(/^\+\+\+ [^\/]*\//,""); sub(/[ \t].*/,""); print}' "$p"; done | sort -u)
for f in $FILES; do
  if [ -f "$CLEAN/$f" ]; then mkdir -p "$SCRATCH/$(dirname "$f")"; cp "$CLEAN/$f" "$SCRATCH/$f"; fi
done
differ() { for f in $FILES; do cmp -s "$SCRATCH/$f" "$TREE/$f" 2>/dev/null || echo "$f"; done; }
STATE=-1; BEST=; BESTN=999999; k=0
while :; do
  d=$(differ)
  # how far the tree is from this state, in changed lines (to name the nearest one when none matches)
  c=0
  for f in $d; do
    if [ -f "$TREE/$f" ]; then c=$((c + $(diff "$SCRATCH/$f" "$TREE/$f" 2>/dev/null | grep -c '^[<>]' || true)))
    else c=$((c + $(grep -c '' "$SCRATCH/$f" 2>/dev/null || true) + 1)); fi   # a file missing from the tree: all its lines
  done
  if [ -z "$d" ] && [ "$STATE" -lt 0 ]; then STATE=$k; fi
  if [ "$c" -lt "$BESTN" ]; then BESTN=$c; BESTK=$k; BEST=$d; fi
  [ "$k" -lt "$N" ] || break
  k=$((k+1)); eval "p=\${$k}"
  (cd "$SCRATCH" && patch -s -F0 -p1 < "$p" >/dev/null) \
    || { echo "apply_chain: $(basename "$p") does not apply to the clean Circle tree $CLEAN (after the patches before it): the patch or Circle changed" >&2; exit 1; }
done
if [ "$STATE" -lt 0 ]; then
  echo "apply_chain: the Circle tree $TREE is neither clean for these patches nor has exactly them: a stale or foreign version of a patch, or a hand edit." >&2
  if [ "$BESTK" -gt 0 ]; then eval "q=\${$BESTK}"; echo "  nearest known state: after $(basename "$q")" >&2
  else echo "  nearest known state: clean (no patch of the chain)" >&2; fi
  echo "  differs from it in: $(echo $BEST)" >&2
  gone=$(for f in $FILES; do [ -f "$TREE/$f" ] || echo "$f"; done)
  [ -z "$gone" ] || echo "  missing from the tree: $(echo $gone)" >&2
  echo "  build from a fresh Circle copy (remove the tree)" >&2
  exit 1
fi
if [ "$STATE" -eq "$N" ]; then echo "apply_chain: $N patch(es) already in $TREE"; exit 0; fi
k=$STATE
while [ "$k" -lt "$N" ]; do
  k=$((k+1)); eval "p=\${$k}"
  (cd "$TREE" && patch -s -F0 -p1 < "$p") || { echo "apply_chain: $(basename "$p") failed on $TREE" >&2; exit 1; }
done
echo "apply_chain: applied $((N - STATE)) of $N patch(es) to $TREE"
