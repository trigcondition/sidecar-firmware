#!/bin/bash
# pi/engine/tests/test_hostap_in.sh - pi/circle/hostap_cache.sh and hostap_in.sh (hostap into a Circle build tree from the
# host's cache), on temporary folders with fake local git repos as the hostap source, no network, no kernel built:
#   cache  a seed with a stray .o and .a in its work tree (a built tree's hostap) -> the cache has sources only; a seed whose
#          HEAD is another commit -> the cache is at the pin; a seed without the pin -> fails naming the seed, no cache left;
#          a seed without wpa_supplicant/Makefile.circle at the pin -> fails; a cache that is right is kept; a cache at
#          another commit, edited, or with a build product -> fails naming it (nothing is copied from it)
#   in     a fresh tree gets the cache; a tree that has hostap is left alone; a bad cache, no cache, a wrong REV and not a
#          Circle tree are refused, the tree unchanged
# and build.sh calls them: the cache from the host, the copy for an existing tree there and, for the tree the container
# makes, right after the copy of the clean Circle (a fresh tree was left without hostap when only an existing tree was cloned into).
set -euo pipefail
cd "$(dirname "$0")"
BS=$(cd .. && pwd)/build.sh; PD=$(cd ../../circle && pwd); HC=$PD/hostap_cache.sh; HI=$PD/hostap_in.sh
W=$(mktemp -d "${TMPDIR:-/tmp}/test_hostap_in.XXXXXX"); trap 'rm -rf "$W"' EXIT
fail() { echo "test_hostap_in: FAIL: $*"; exit 1; }
g() { git -c user.name=t -c user.email=t@example.invalid "$@"; }
try() { set +e; OUT=$("$@" 2>&1); RC=$?; set -e; }
# a fake hostap: commit A (the pin: has the Makefile), commit B on top; ignored build products in its work tree
mk_seed() {   # mk_seed DIR: pin in $PIN, HEAD at B
  mkdir -p "$1/wpa_supplicant" && cd "$1" && g init -q . && echo '*.o' > .gitignore && echo '*.a' >> .gitignore
  echo pinned > wpa_supplicant/Makefile.circle && g add -A && g commit -q -m a && PIN=$(g rev-parse HEAD)
  echo later > wpa_supplicant/later.c && g add -A && g commit -q -m b
  echo obj > wpa_supplicant/x.o && echo lib > wpa_supplicant/libwpa_supplicant.a; cd "$W"
}
cd "$W"; mk_seed "$W/seed"; PIN1=$PIN
# a seed with built objects, HEAD at another commit than the pin
"$HC" "$W/c1" "$PIN" "$W/seed" || fail "seed: exit $?"
[ "$(git -C "$W/c1" rev-parse HEAD)" = "$PIN" ] || fail "seed: the cache is not at the pin"
[ -z "$(git -C "$W/c1" status --porcelain --ignored)" ] && [ ! -e "$W/c1/wpa_supplicant/x.o" ] && [ ! -e "$W/c1/wpa_supplicant/libwpa_supplicant.a" ] \
  || fail "seed: the cache has build products or edits"
[ ! -e "$W/c1/wpa_supplicant/later.c" ] || fail "seed: the cache has the seed's later commit"
ls -d "$W"/c1.tmp.* >/dev/null 2>&1 && fail "seed: a temporary folder is left"
# a seed's uncommitted edit does not reach the cache
echo edit >> "$W/seed/wpa_supplicant/Makefile.circle"; "$HC" "$W/c2" "$PIN" "$W/seed" || fail "edited seed: exit $?"
grep -q edit "$W/c2/wpa_supplicant/Makefile.circle" && fail "edited seed: the edit is in the cache"
# a right cache is kept
"$HC" "$W/c1" "$PIN" "$W/nowhere" || fail "right cache: exit $?"
# a seed that lacks the pin
mk_seed "$W/seed2"; PIN=$PIN1; try "$HC" "$W/c3" 0123456789abcdef0123456789abcdef01234567 "$W/seed2"
[ $RC -eq 1 ] && case $OUT in *"$W/seed2"*) ;; *) false;; esac || fail "no pin in the seed: exit $RC: $OUT"
[ ! -e "$W/c3" ] && ! ls -d "$W"/c3.tmp.* >/dev/null 2>&1 || fail "no pin in the seed: something is left"
# a seed whose pin has no Makefile.circle
mkdir "$W/seed3" && cd "$W/seed3" && g init -q . && echo x > f && g add -A && g commit -q -m a && P3=$(g rev-parse HEAD); cd "$W"
try "$HC" "$W/c4" "$P3" "$W/seed3"; [ $RC -eq 1 ] && [ ! -e "$W/c4" ] || fail "no Makefile.circle: exit $RC: $OUT"
# a cache that is not right: another commit, an edit, a build product
for bad in commit edit product; do
  rm -rf "$W/bc"; cp -R "$W/c1" "$W/bc"
  case $bad in commit) g -C "$W/bc" checkout -q --detach "$(git -C "$W/seed" rev-parse HEAD)" 2>/dev/null || { git -C "$W/bc" fetch -q "$W/seed" && g -C "$W/bc" checkout -q --detach FETCH_HEAD; };;
    edit) echo x >> "$W/bc/wpa_supplicant/Makefile.circle";; product) echo o > "$W/bc/wpa_supplicant/y.o";; esac
  try "$HC" "$W/bc" "$PIN" "$W/seed"
  [ $RC -eq 1 ] && case $OUT in *"$W/bc"*) ;; *) false;; esac || fail "bad cache ($bad): exit $RC: $OUT"
  mkdir -p "$W/t-$bad/addon/wlan"; try "$HI" "$W/t-$bad" "$W/bc" "$PIN"
  [ $RC -eq 1 ] && [ ! -e "$W/t-$bad/addon/wlan/hostap" ] || fail "bad cache ($bad) copied: exit $RC: $OUT"
done
# hostap_in.sh
mkdir -p "$W/tree/addon/wlan"
"$HI" "$W/tree" "$W/c1" "$PIN" || fail "fresh tree: exit $?"
[ -f "$W/tree/addon/wlan/hostap/wpa_supplicant/Makefile.circle" ] && [ -d "$W/tree/addon/wlan/hostap/.git" ] || fail "fresh tree: not copied"
[ ! -e "$W/tree/addon/wlan/hostap/wpa_supplicant/x.o" ] || fail "fresh tree: a build product came along"
echo mine > "$W/tree/addon/wlan/hostap/mark"; "$HI" "$W/tree" "$W/nowhere" "$PIN" || fail "tree with hostap: exit $?"
[ -f "$W/tree/addon/wlan/hostap/mark" ] || fail "tree with hostap: replaced"
mkdir -p "$W/t2/addon/wlan"; try "$HI" "$W/t2" "$W/nocache" "$PIN"
[ $RC -eq 1 ] && case $OUT in *"$W/t2"*) ;; *) false;; esac && [ ! -e "$W/t2/addon/wlan/hostap" ] || fail "no cache: exit $RC: $OUT"
try "$HI" "$W/t2" "$W/c1" 0123456789abcdef0123456789abcdef01234567; [ $RC -eq 1 ] && [ ! -e "$W/t2/addon/wlan/hostap" ] || fail "wrong REV: exit $RC"
mkdir -p "$W/notcircle"; try "$HI" "$W/notcircle" "$W/c1" "$PIN"; [ $RC -eq 1 ] || fail "not a Circle tree: exit $RC"
# build.sh
grep -q '^"\$REPO/pi/circle/hostap_cache.sh" "\$HOSTAP_CACHE" \$HOSTAP_REV' "$BS" || fail "build.sh: no hostap_cache.sh call on the host"
grep -q '^\[ ! -d "\$BUILD/\$TREE" \] || "\$REPO/pi/circle/hostap_in.sh" .* \$HOSTAP_REV$' "$BS" || fail "build.sh: no hostap_in.sh for an existing tree"
n=$(grep -n 'rm -rf \$T && cp -a /repo/pi/circle/build/circle \$T' "$BS" | cut -d: -f1)
[ -n "$n" ] && sed -n "$((n + 1))p" "$BS" | grep -q 'hostap_in.sh \$T /repo/pi/circle/build/.hostap-.*HOSTAP_REV' || fail "build.sh: the tree the container makes gets no hostap_in.sh right after the copy"
grep -q 'cp -a "\$HOSTAP"' "$BS" && fail "build.sh: copies a tree's hostap with its build products"
echo "test_hostap_in: ok"
