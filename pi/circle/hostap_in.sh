#!/bin/sh
# hostap_in.sh TREE CACHE REV: put the hostap checkout CACHE (rsta2/hostap at the pinned commit REV, made once on the host by
# pi/circle/hostap_cache.sh, sources only) into TREE/addon/wlan/hostap, unless TREE has it already (wpa_supplicant/Makefile.circle). A Circle
# build tree is a plain copy of the clean tree, which has no hostap, and build.sh makes (and remakes) trees inside a
# container with no git credentials: the copy has to come from the cache. Needs no network. A cache that is not
# clean at REV (another commit, an edit, build products of some tree) is refused: it would hand them to every tree.
set -eu
[ $# -eq 3 ] || { echo "usage: hostap_in.sh TREE CACHE REV" >&2; exit 2; }
TREE=$1; CACHE=$2; REV=$3; DEST=$TREE/addon/wlan/hostap
[ -d "$TREE/addon/wlan" ] || { echo "hostap_in: $TREE is not a Circle tree (no addon/wlan)" >&2; exit 1; }
[ -f "$DEST/wpa_supplicant/Makefile.circle" ] && exit 0
[ -f "$CACHE/wpa_supplicant/Makefile.circle" ] || { echo "hostap_in: no hostap checkout at $CACHE: the Circle tree $TREE would build without it (build.sh clones it on the host first)" >&2; exit 1; }
G="git -c safe.directory=*"   # (the cache belongs to the host's user, the container runs as root)
[ "$($G -C "$CACHE" rev-parse HEAD 2>/dev/null)" = "$REV" ] && [ -z "$($G -C "$CACHE" status --porcelain --ignored 2>/dev/null)" ] \
  || { echo "hostap_in: $CACHE is not a clean hostap checkout at $REV (another commit, an edit, or build products): not copied into $TREE" >&2; exit 1; }
rm -rf "$DEST" && cp -a "$CACHE" "$DEST"
