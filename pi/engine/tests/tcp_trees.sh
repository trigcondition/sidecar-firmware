#!/bin/sh
# tcp_trees.sh CIRCLE_ROOT OUT FILE...: the Circle sources test_tcp_closewait.cpp needs, in one tree per patch set under OUT:
#   full            every pi/circle/circle-tcp-*.patch applied (the test must pass)
#   base            none (the test must fail)
#   no-<name>       all but one (the test must fail: each patch is covered by a scenario of its own)
# A tree that already has some of the patches (a build's copy) is first taken back to the unpatched file by reversing them
# (last first). A patch that no longer applies to a newer Circle stops here with patch's own message.
set -e
ROOT=$1; OUT=$2; shift 2
PATCHDIR=$(cd "$(dirname "$0")/../../circle" && pwd)
# name:marker, in the order build.sh applies them; the marker is a phrase of the patch's own added text (build.sh greps for it)
PATCHES="closewait:a CLOSE issued earlier
finretx:only the first transmission of our FIN
timeouts:A local tuning, not a bug fix"
rm -rf "$OUT"; mkdir -p "$OUT/pristine"
cp -R "$ROOT/include" "$OUT/pristine/"
for f in "$@"; do mkdir -p "$OUT/pristine/$(dirname "$f")"; cp "$ROOT/$f" "$OUT/pristine/$f"; done
names=$(echo "$PATCHES" | sed 's/:.*//')
for n in $(echo "$names" | sed '1!G;h;$!d'); do   # reversed
  m=$(echo "$PATCHES" | sed -n "s/^$n://p")
  if grep -q "$m" "$OUT/pristine/lib/net/tcpconnection.cpp"; then (cd "$OUT/pristine" && patch -s -R -p1 < "$PATCHDIR/circle-tcp-$n.patch"); fi
done
variant() {   # variant NAME PATCH...
  v=$1; shift
  cp -R "$OUT/pristine" "$OUT/$v"
  for n in "$@"; do (cd "$OUT/$v" && patch -s -p1 < "$PATCHDIR/circle-tcp-$n.patch"); done
}
variant full $names
variant base
for skip in $names; do variant "no-$skip" $(echo "$names" | grep -vx "$skip"); done
