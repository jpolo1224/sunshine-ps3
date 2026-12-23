#!/bin/bash
# eclipse-sources.sh <root>: Super Mario Eclipse's code and what it is built on, at the revisions the PC port pins
# (cmake/eclipse.cmake), fixed up by the PC port's own script. All GPL-3; none of it is kept in this repository.
set -e
R=$1; E=$R/build/eclipse; P=$R/ext/sms-pc-port; mkdir -p "$E"
get() { [ -d "$E/$1/.git" ] && return; git init -q "$E/$1"
  [ -n "$4" ] && { git -C "$E/$1" config core.sparseCheckout true; printf '/*\n!/%s/\n' $4 > "$E/$1/.git/info/sparse-checkout"; }
  git -C "$E/$1" fetch -q --depth 1 ${4:+--filter=blob:none} "$2" "$3"; [ -n "$4" ] && git -C "$E/$1" remote add origin "$2"
  git -C "$E/$1" -c advice.detachedHead=false checkout -q -f FETCH_HEAD; }
pin() { sed -n "s/.*\"$1|\([^|]*\)|\([0-9a-f]*\).*/\1 \2/p" "$P/cmake/eclipse.cmake"; }
get eclipse $(pin eclipse) & get bse $(pin bse) compiler & get moveset $(pin moveset) & get shi $(pin shi) & wait
for n in eclipse bse moveset shi; do echo "$n $(git -C "$E/$n" rev-parse --short HEAD) $(du -sm "$E/$n" | cut -f1) MB"; done
python3 "$P/platform/mods/eclipse/fixup_sources.py" "$E/eclipse" "$E/bse" "$E/shi" "$E/moveset"
