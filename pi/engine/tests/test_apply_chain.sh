#!/bin/bash
# pi/engine/tests/test_apply_chain.sh CIRCLE_ROOT - pi/circle/apply_chain.sh (how build.sh puts the HTTP and TCP patch chains
# into a Circle tree) on temporary copies of the clean Circle's files, no kernel built, no shared tree touched:
#   clean tree             -> every patch applied, the files equal "clean plus the chain"
#   tree with the chain    -> skipped, byte for byte unchanged
#   tree with a prefix     -> the rest applied (a build that stopped half way, or an older build with fewer patches)
#   a stale version        -> a tree patched with another text of a patch (the same marker) fails, names the tree and the
#                             nearest state, and is left unchanged
#   a hand edit            -> fails the same way, on a clean tree and on a patched one
#   a patch that no longer applies to the clean Circle -> fails naming the patch
# a file missing from the tree is named; and build.sh calls it for each chain with exactly the patches of that chain, in the order of the chain.
set -euo pipefail
cd "$(dirname "$0")"
CLEAN=${1:?usage: test_apply_chain.sh CIRCLE_ROOT}
[ -f "$CLEAN/lib/net/tcpconnection.cpp" ] || { echo "test_apply_chain: no Circle at $CLEAN (CIRCLE_BUILD=.../pi/circle/build)"; exit 1; }
PD=$(cd ../../circle && pwd); AC=$PD/apply_chain.sh
W=$(mktemp -d "${TMPDIR:-/tmp}/test_apply_chain.XXXXXX"); trap 'rm -rf "$W"' EXIT; W=$(cd "$W" && pwd)
fail() { echo "test_apply_chain: FAIL: $*"; exit 1; }
HTTP="origin auth case ws toolong longuri"; TCP="closewait finretx timeouts"; UDP="unreach"
plist() { local c=$1; shift; for n in "$@"; do printf '%s ' "$PD/circle-$c-$n.patch"; done; }
sum() { (cd "$1" && cat lib/net/*.cpp include/circle/net/*.h | cksum); }
copy_tree() { rm -rf "$1"; mkdir -p "$1/lib" "$1/include/circle"; cp -R "$CLEAN/lib/net" "$1/lib/"; cp -R "$CLEAN/include/circle/net" "$1/include/circle/"; }
# the expected result: clean plus the chain, made with patch alone
expect() { local d=$W/expect-$1; shift; copy_tree "$d"; for p in "$@"; do (cd "$d" && patch -s -p1 < "$p"); done; echo "$d"; }
try() { set +e; OUT=$("$AC" "$CLEAN" "$@" 2>&1); RC=$?; set -e; }

for chain in "tcp:$TCP" "http:$HTTP" "udp:$UDP"; do
  c=${chain%%:*}; names=${chain#*:}; set -- $names; n=$#
  P=$(plist "$c" $names); FULL=$(expect "$c" $P)
  # a clean tree gets all of it
  T=$W/$c-clean; copy_tree "$T"; try "$T" $P
  [ $RC -eq 0 ] || fail "$c: clean tree: exit $RC: $OUT"
  [ "$(sum "$T")" = "$(sum "$FULL")" ] || fail "$c: clean tree: the result is not clean plus the chain"
  case $OUT in *"applied $n of $n"*) ;; *) fail "$c: clean tree: unexpected message: $OUT";; esac
  # a tree that has it is left alone
  before=$(sum "$T"); try "$T" $P
  [ $RC -eq 0 ] || fail "$c: patched tree: exit $RC: $OUT"
  case $OUT in *"already in"*) ;; *) fail "$c: patched tree: not reported as skipped: $OUT";; esac
  [ "$(sum "$T")" = "$before" ] || fail "$c: patched tree: files changed"
  # every prefix gets the rest
  for k in $(seq 1 $((n - 1)) | awk -v n=$n '$1 >= 1 && $1 < n'); do
    T=$W/$c-prefix$k; copy_tree "$T"; (cd "$T" && for p in $(echo $P | cut -d' ' -f1-$k); do patch -s -p1 < "$p"; done)
    try "$T" $P
    [ $RC -eq 0 ] || fail "$c: prefix $k: exit $RC: $OUT"
    [ "$(sum "$T")" = "$(sum "$FULL")" ] || fail "$c: prefix $k: the result is not clean plus the chain"
    case $OUT in *"applied $((n - k)) of $n"*) ;; *) fail "$c: prefix $k: unexpected message: $OUT";; esac
  done
  # a stale version: the last patch with another text (a comment word changed) applied, so the marker is the same
  last=$(echo $P | awk '{print $NF}')
  head=$(echo $P | awk '{$NF=""; print}')
  sed -e '/^+/s/the/THE/' "$last" > "$W/stale-$c.patch"
  T=$W/$c-stale; copy_tree "$T"
  (cd "$T" && for p in $head "$W/stale-$c.patch"; do patch -s -p1 < "$p"; done)
  before=$(sum "$T"); try "$T" $P
  [ $RC -eq 1 ] || fail "$c: stale version: exit $RC, wanted 1: $OUT"
  case $OUT in *"$T"*) ;; *) fail "$c: stale version: the tree is not named: $OUT";; esac
  case $OUT in *"nearest known state: after circle-"*) ;; *) fail "$c: stale version: nearest state not named: $OUT";; esac
  [ "$(sum "$T")" = "$before" ] || fail "$c: stale version: the tree was changed"
  # a hand edit, on a clean tree and on a patched one
  for state in clean full; do
    T=$W/$c-edit-$state; copy_tree "$T"; [ $state = full ] && (cd "$T" && for p in $P; do patch -s -p1 < "$p"; done)
    f=$(sed -n 's/^+++ [^\/]*\/\([^[:space:]]*\).*/\1/p' "$last" | head -1)
    echo "// hand edit" >> "$T/$f"; before=$(sum "$T"); try "$T" $P
    [ $RC -eq 1 ] || fail "$c: hand edit ($state): exit $RC, wanted 1: $OUT"
    case $OUT in *"$f"*) ;; *) fail "$c: hand edit ($state): the file $f is not named: $OUT";; esac
    [ "$(sum "$T")" = "$before" ] || fail "$c: hand edit ($state): the tree was changed"
  done
  # a file missing from the tree: fails, and says so (not only a "nearest state")
  T=$W/$c-gone; copy_tree "$T"; (cd "$T" && for p in $P; do patch -s -p1 < "$p"; done); rm "$T/$f"
  try "$T" $P
  [ $RC -eq 1 ] || fail "$c: missing file: exit $RC, wanted 1: $OUT"
  case $OUT in *"missing from the tree: $f"*) ;; *) fail "$c: missing file: not named as missing: $OUT";; esac
  [ ! -e "$T/$f" ] || fail "$c: missing file: the tree was changed"
  echo "  test_apply_chain: $c chain ok ($n patches: clean, patched, $((n - 1)) prefix(es), stale, hand edit)"
done

# a patch that does not apply to the clean Circle (a newer Circle changed the lines): fails naming it
sed -e 's/^\( [^+-].*\)$/\1 changed in Circle/' "$PD/circle-tcp-closewait.patch" > "$W/moved.patch"
T=$W/moved; copy_tree "$T"; try "$T" "$W/moved.patch"
[ $RC -eq 1 ] || fail "patch not applying to Circle: exit $RC: $OUT"
case $OUT in *moved.patch*) ;; *) fail "patch not applying to Circle: not named: $OUT";; esac

# build.sh runs it once per chain, with every patch of the chain (the files on disk) in the order of the chain
for chain in "tcp:$TCP" "http:$HTTP" "udp:$UDP"; do
  c=${chain%%:*}; names=${chain#*:}
  line=$(grep '^\$PC/apply_chain.sh ' ../build.sh | grep "circle-$c-" || true)
  [ "$(echo "$line" | grep -c .)" -eq 1 ] || fail "build.sh: not one apply_chain.sh line for the $c chain"
  want=$(for nm in $names; do printf '$PC/circle-%s-%s.patch ' "$c" "$nm"; done)
  [ "$line" = "\$PC/apply_chain.sh \$PC/build/circle . ${want% }" ] || fail "build.sh: the $c chain is not $names, in this order: $line"
  [ "$(ls "$PD"/circle-"$c"-*.patch | wc -l | tr -d ' ')" = "$(echo $names | wc -w | tr -d ' ')" ] || fail "a circle-$c-*.patch on disk is not in the chain"
done
if grep -n 'circle-\(tcp\|http\|udp\)-[a-z]*.patch' ../build.sh | grep -v '^[0-9]*:#' | grep -v 'apply_chain.sh'; then
  fail "build.sh: a tcp, http or udp patch is applied outside apply_chain.sh"; fi
echo "test_apply_chain: ok"
