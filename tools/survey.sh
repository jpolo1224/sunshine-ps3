#!/bin/bash
# survey.sh <root>: compiles Sunshine for PS3 file by file and reports what fails and why. No disc image involved.
set -o pipefail
export R=$1; export P=$R/ext/sms-pc-port D=$R/ext/sms-pc-port/decomp O=$R/build; mkdir -p "$O/o"
python3 "$R/tools/patch-decomp.py" "$P" "$O" || exit 1
export CC=$PS3DEV/ppu/bin/ppu-gcc CXX=$PS3DEV/ppu/bin/ppu-g++
$CC --version | head -1
echo 'const char a[]="あ";' > "$O/sjis.c"
if $CC -finput-charset=UTF-8 -fexec-charset=CP932 -c "$O/sjis.c" -o "$O/sjis.o" 2>"$O/sjis.err"; then echo "Shift-JIS strings: compiler"; SJIS="-finput-charset=UTF-8 -fexec-charset=CP932"; else echo "Shift-JIS strings: NOT in this compiler, needs the mirror"; cat "$O/sjis.err"; SJIS=; fi
SUB="include libs/dolphin/include libs/JSystem/include libs/THPPlayer/include libs/PowerPC_EABI_Support/include libs/TRK_MINNOW_DOLPHIN/include libs/OdemuExi2/include"
for d in $SUB; do PI="$PI -I$O/patched/$d"; DI="$DI -I$D/$d"; done
LIM="-DLLONG_MAX=__LONG_LONG_MAX__ -DLLONG_MIN=-__LONG_LONG_MAX__-1LL -DULLONG_MAX=__LONG_LONG_MAX__*2ULL+1ULL"
DEF="-DGEKKO -DTARGET_PC -DVERSION_GMSE01 -DBUILD_VERSION=2 -DNDEBUG=1 -DTARGET_PS3=1"
BASE="-O2 -mcpu=cell -mminimal-toc -fno-strict-aliasing -fwrapv -fsigned-char -ffp-contract=off -fno-stack-protector"
export GAME="$BASE -w $SJIS -include $P/src/port_compat.h -I$P/platform/gx/port_include -I$P/platform/gx/include -I$P/src/port_include $PI $DI -I$P/src -I$P/sdk/include $DEF $LIM"
export PLAT="$BASE -w -DSMS_PORT_SOURCE -include $R/ps3/compat/ps3compat.h -I$R/ps3/compat -I$P/platform -I$P/platform/gx/include -I$P/platform/mods/include -I$P/ext -I$P/sdk/include -I$P/src -I$P/src/port_include $DI -I$PSL1GHT/ppu/include -I$PS3DEV/portlibs/ppu/include $DEF -DSMS_AUDIO_DSP_HLE=1 $LIM"
export GX="$BASE -w -DSMS_PORT_SOURCE -include $R/ps3/compat/ps3compat.h -I$R/ps3/compat -I$P/platform/gx/include -I$P/platform/gx/src -I$P/platform/gx/port_include -I$P/src/port_include -I$D/include -I$D/libs/dolphin/include -I$P/src -I$PSL1GHT/ppu/include -I$PS3DEV/portlibs/ppu/include $DEF $LIM"
{ sed 's/^/game /' "$O/game.txt"
  for f in menu_draw savestate_menu settings_menu pause_tracker pause_quit radar; do echo "game c++ 0 $P/src/$f.cpp src/$f.cpp"; done
  (cd "$P"; ls ext/core/port_ext.cpp ext/*/game/*.cpp) | while read -r f; do echo "game c++ 0 $P/$f $f"; done
  echo "game c 0 $D/libs/dolphin/src/pad/Padclamp.c libs/dolphin/src/pad/Padclamp.c"
  cd "$P"; { find platform -name '*.c' -o -name '*.cpp'; ls ext/*/{net,sync,host}/*.cpp 2>/dev/null; } | grep -vE '/tests?/|/tools/|third_party|mods/eclipse|windows|platform/gx/' | sort | while read -r f; do case $f in *.c) echo "plat c 0 $P/$f $f";; *) echo "plat c++ 0 $P/$f $f";; esac; done
  echo "plat c++ 0 $P/src/port_main.cpp src/port_main.cpp"
  grep -oE 'src/[a-z_]+\.cpp' platform/gx/CMakeLists.txt | sort -u | sed 's,^,platform/gx/,' | while read -r f; do echo "gx c++ 0 $P/$f $f"; done
} | grep -E "^(${KINDS:-game|plat|gx}) " > "$O/files"
one() { read -r kind lang pch path name <<< "$1"; n=${name//\//_}
  case $kind in game) F=$GAME; X="-std=gnu++03 -fno-gnu-keywords -fpermissive -fno-threadsafe-statics"; C="-std=gnu99 -fcommon";;
    plat) F=$PLAT; X="-std=gnu++17 -include $R/ps3/compat/ps3_mutex.hpp"; C="-std=gnu99";; gx) F=$GX; X="-std=gnu++17 -include $R/ps3/compat/ps3_mutex.hpp"; C="-std=gnu99";; esac
  [ "$pch" = 1 ] && F="$F -include $D/include/SMS.pch"
  if [ "$lang" = c ]; then cmd="$CC $C"; else cmd="$CXX $X -x c++"; fi
  if $cmd $F -c "$path" -o "$O/o/$kind-$n.o" 2> "$O/o/$kind-$n.err"; then echo "OK $kind $name"; else echo "FAIL $kind $name"; fi; }
export -f one
tr '\n' '\0' < "$O/files" | xargs -0 -P "$(nproc)" -I{} bash -c 'one "$1"' _ {} > "$O/result"
for k in game plat gx; do echo "== $k: $(grep -c "^OK $k " "$O/result") of $(grep -c "^$k " "$O/files") files compile"; done
for k in game plat gx; do echo "== $k: first error in each failing file, grouped"
  grep "^FAIL $k " "$O/result" | while read -r _ _ f; do grep -m1 -E "error:|Error:" "$O/o/$k-${f//\//_}.err" | sed -E 's/^[^ ]+: //'; done | sort | uniq -c | sort -rn | head -40; done
echo "== failing files"; grep ^FAIL "$O/result" | sort | head -150
echo "== every error, counted"; cat "$O"/o/*.err | grep -oE "(fatal )?error: .*" | sort | uniq -c | sort -rn | head -60
for k in game plat gx; do "$PS3DEV"/ppu/bin/ppu-size "$O"/o/$k-*.o | awk -v k=$k 'NR>1{t+=$1;d+=$2;b+=$3} END{printf "== %s: code %.1f MB, data %.1f MB, zeroed %.1f MB\n",k,t/1e6,d/1e6,b/1e6}'; done
exit 0
