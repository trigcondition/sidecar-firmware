#!/bin/sh
# hostap_cache.sh CACHE REV SOURCE: make sure CACHE is a clean checkout of hostap at exactly REV (sources only), cloned from
# SOURCE (a URL, or the hostap repo of an existing Circle tree: a local clone, no network, which takes tracked content only and
# so never a build product of that tree: its .o files and libwpa_supplicant.a belong to one configuration).
#   CACHE there and right (HEAD is REV, nothing modified, untracked or ignored, wpa_supplicant/Makefile.circle in) -> kept
#   CACHE there and not right -> fail, naming it (a hand edit, another commit, build products: remove it, or look first)
#   CACHE not there -> cloned into CACHE.tmp.PID, REV checked out, verified the same way, then moved into place: an
#   interrupted run leaves nothing under CACHE's name; a SOURCE that lacks REV or is not right fails naming SOURCE
set -eu
[ $# -eq 3 ] || { echo "usage: hostap_cache.sh CACHE REV SOURCE" >&2; exit 2; }
CACHE=$1; REV=$2; SOURCE=$3
G="git -c safe.directory=*"
# right DIR: HEAD is REV and the tree is clean (--ignored: no build products either)
right() { [ -f "$1/wpa_supplicant/Makefile.circle" ] && [ "$($G -C "$1" rev-parse HEAD 2>/dev/null)" = "$REV" ] \
  && [ -z "$($G -C "$1" status --porcelain --ignored 2>/dev/null)" ]; }
if [ -e "$CACHE" ]; then
  right "$CACHE" || { echo "hostap_cache: $CACHE is not a clean hostap checkout at $REV (another commit, an edit, or build products): remove it and build again" >&2; exit 1; }
  exit 0
fi
TMP=$CACHE.tmp.$$; trap 'rm -rf "$TMP"' EXIT; trap 'exit 1' INT TERM
rm -rf "$TMP"
$G clone -q --no-hardlinks "$SOURCE" "$TMP" || { echo "hostap_cache: cannot clone hostap from $SOURCE" >&2; exit 1; }
$G -C "$TMP" checkout -q "$REV" 2>/dev/null || { echo "hostap_cache: $SOURCE has no commit $REV" >&2; exit 1; }
right "$TMP" || { echo "hostap_cache: the clone of $SOURCE at $REV is not a clean hostap checkout (no wpa_supplicant/Makefile.circle?)" >&2; exit 1; }
mv "$TMP" "$CACHE"
