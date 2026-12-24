#!/bin/bash
# build.sh <root> [compile N of M | link]: Sunshine for PS3. No disc image involved.
set -o pipefail
export R=$1 MODE=$2; PART=${3:-0}; PARTS=${5:-1}
export P=$R/build/port D=$R/ext/sms-pc-port/decomp O=$R/build; mkdir -p "$O/o"
python3 "$R/tools/patch-decomp.py" "$R/ext/sms-pc-port" "$O" && python3 "$R/tools/patch-port.py" "$R/ext/sms-pc-port" "$O" || exit 1
CCACHE=$(command -v ccache)
export CC="$CCACHE $PS3DEV/ppu/bin/ppu-gcc" CXX="$CCACHE $PS3DEV/ppu/bin/ppu-g++"
$CC --version | head -1
echo 'const char a[]="あ";' > "$O/sjis.c"
if $CC -finput-charset=UTF-8 -fexec-charset=CP932 -c "$O/sjis.c" -o "$O/sjis.o" 2>"$O/sjis.err"; then echo "Shift-JIS strings: compiler"; SJIS="-finput-charset=UTF-8 -fexec-charset=CP932"; else echo "Shift-JIS strings: NOT in this compiler, needs the mirror"; cat "$O/sjis.err"; SJIS=; fi
SUB="include libs/dolphin/include libs/JSystem/include libs/THPPlayer/include libs/PowerPC_EABI_Support/include libs/TRK_MINNOW_DOLPHIN/include libs/OdemuExi2/include"
for d in $SUB; do PI="$PI -I$O/patched/$d"; DI="$DI -I$D/$d"; done
LIM="-DPS3_THREAD_STACK=262144 -DLLONG_MAX=__LONG_LONG_MAX__ -DLLONG_MIN=-__LONG_LONG_MAX__-1LL -DULLONG_MAX=__LONG_LONG_MAX__*2ULL+1ULL"
DEF="-DGEKKO -DTARGET_PC -DVERSION_GMSE01 -DBUILD_VERSION=2 -DNDEBUG=1 -DTARGET_PS3=1"
BASE="-O2 -g1 -mcpu=cell -mminimal-toc -fno-strict-aliasing -fwrapv -fsigned-char -ffp-contract=off -fno-stack-protector"
export GAME="$BASE -w $SJIS -I$R/ps3/thp -include $P/src/port_compat.h -I$P/platform/gx/port_include -I$P/platform/gx/include -I$P/src/port_include $PI $DI -I$P/src -I$P/sdk/include $DEF $LIM"
export PLAT="$BASE -w -DSMS_PORT_SOURCE -include $R/ps3/compat/ps3compat.h -I$R/ps3/compat -I$R/ps3/src -I$P/platform -I$P/platform/gx/include -I$P/platform/mods/include -I$P/ext -I$P/sdk/include -I$P/src -I$P/src/port_include $DI -I$PSL1GHT/ppu/include -I$PS3DEV/portlibs/ppu/include $DEF -DSMS_AUDIO_DSP_HLE=1 $LIM"
export GX="$BASE -w -DSMS_PORT_SOURCE -include $R/ps3/compat/ps3compat.h -I$R/ps3/compat -I$R/ps3/src -I$P/platform/gx/include -I$P/platform/gx/src -I$P/platform/gx/port_include -I$P/src/port_include -I$D/include -I$D/libs/dolphin/include -I$P/src -I$PSL1GHT/ppu/include -I$PS3DEV/portlibs/ppu/include $DEF $LIM"
export PS3="$BASE -w -include $R/ps3/compat/ps3compat.h -I$R/ps3/compat -I$R/ps3/src -I$PSL1GHT/ppu/include -I$PS3DEV/portlibs/ppu/include $LIM"
{ sed 's/^/game /' "$O/game.txt"
  for f in menu_draw savestate_menu settings_menu pause_tracker pause_quit radar; do echo "game c++ 0 $P/src/$f.cpp src/$f.cpp"; done
  (cd "$P"; ls ext/core/port_ext.cpp ext/*/game/*.cpp) | while read -r f; do echo "game c++ 0 $P/$f $f"; done
  echo "game c 0 $D/libs/dolphin/src/pad/Padclamp.c libs/dolphin/src/pad/Padclamp.c"
  cd "$P"; { find platform -name '*.c' -o -name '*.cpp'; ls ext/*/{net,sync,host}/*.cpp 2>/dev/null; } | grep -vE '/tests?/|/tools/|third_party|mods/eclipse|windows|platform/gx/' | sort | while read -r f; do case $f in *.c) echo "plat c 0 $P/$f $f";; *) echo "plat c++ 0 $P/$f $f";; esac; done
grep -oE 'src/[a-z_]+\.cpp' platform/gx/CMakeLists.txt | sort -u | grep -vE 'gl_loader|gx_(cheat_menu|warp_menu|quit_prompt|savestate_overlay|ext_overlay|autosave_overlay|coop_overlay|glthread|hdr|hires|overlay|platform|render|shader|texture|mod_layer)' | sed 's,^,platform/gx/,' | while read -r f; do echo "gx c++ 0 $P/$f $f"; done
  echo "gx c++ 0 $P/platform/gx/src/gx_texcodec.cpp platform/gx/src/gx_texcodec.cpp"
  for f in Base Geometry Light Pixel Tev Transform; do echo "gd c 0 $D/libs/dolphin/src/gd/GD$f.c gd/GD$f.c"; done
  for f in THPDec THPAudio; do echo "game c 0 $O/patched/libs/dolphin/src/thp/$f.c thp/$f.c"; done
  for f in port_shims sdk_extras rawdata rawfn_trampolines; do k=game; [ $f = rawfn_trampolines ] && k=game11; echo "$k c++ 0 $P/platform/mods/eclipse/$f.cpp mods/$f.cpp"; done
  echo "ps3 c 0 $R/ps3/src/ps3_files.c ps3/ps3_files.c"; echo "ps3 c 0 $R/ps3/src/fp_tidy.c ps3/fp_tidy.c"; echo "ps3 c 0 $R/ps3/src/ps3_thp.c ps3/ps3_thp.c"
  ls "$R"/ps3/src/*.cpp | while read -r f; do case $f in */ps3_*) k=ps3;; */gx_*) k=gx;; *) k=plat;; esac; echo "$k c++ 0 $f ps3/$(basename "$f")"; done
  echo "ps3 c 0 $R/ps3/compat/ps3compat.c ps3/ps3compat.c"; echo "ps3 c 0 $R/ps3/compat/copy.c ps3/copy.c"
} > "$O/files"
wc -l < "$O/files"
# the PS3's own files keep the toolkit's 64-bit names: they do not see the game's headers
if [ "$MODE" != link ]; then
xargs -d '\n' -I{} echo {} < "$O/files" | while read -r l; do set -- $l; echo "$(stat -c %s "$4") $l"; done | sort -rn | cut -d' ' -f2- | awk -v p="$PART" -v n="$PARTS" '(NR-1)%n==p%n' > "$O/part"
one() { read -r kind lang pch path name <<< "$1"; n=${name//\//_}
  case $kind in game) F=$GAME; X="-std=gnu++03 -fno-gnu-keywords -fpermissive -fno-threadsafe-statics"; C="-std=gnu99 -fcommon";;
    game11) F=$GAME; X="-std=gnu++11 -fno-gnu-keywords -fpermissive -fno-threadsafe-statics -fno-access-control";;
    plat) F=$PLAT; X="-std=gnu++17 -include $R/ps3/compat/ps3_mutex.hpp"; C="-std=gnu99";; ps3) F=$PS3; X="-std=gnu++17 -include $R/ps3/compat/ps3_mutex.hpp"; C="-std=gnu11";; gd) F="$GX -fcommon -include $P/platform/gx/src/gd_host_prefix.h"; C="-std=gnu99";; gx) F=$GX; X="-std=gnu++17 -include $R/ps3/compat/ps3_mutex.hpp"; C="-std=gnu99";; esac
  [ "$pch" = 1 ] && F="$F -include $D/include/SMS.pch"
  if [ "$lang" = c ]; then cmd="$CC $C"; else cmd="$CXX $X -x c++"; fi
  if $cmd $F -c "$path" -o "$O/o/$kind-$n.o" 2> "$O/o/$kind-$n.err"; then echo "OK $kind $name"; else echo "FAIL $kind $name"; fi; }
export -f one
tr '\n' '\0' < "$O/part" | xargs -0 -P "$(nproc)" -I{} bash -c 'one "$1"' _ {} > "$O/result"
echo "== $(grep -c ^OK "$O/result") of $(wc -l < "$O/part") files compile"
grep ^FAIL "$O/result" | while read -r _ k f; do echo "FAIL $k $f"; grep -m3 -E "error:|Error:" "$O/o/$k-${f//\//_}.err"; done
# The game's own operator new and delete allocate from its heaps: only game code may use them
for a in _Znwm:new _Znam:new_array _ZdlPv:delete _ZdaPv:delete_array; do for d in "" .; do echo "$d${a%:*} ${d}__sms_game_${a#*:}"; done; done > "$O/new.txt"
ls "$O"/o/game-*.o "$O"/o/game11-*.o 2>/dev/null | xargs -P "$(nproc)" -I{} "$PS3DEV"/ppu/bin/ppu-objcopy --redefine-syms="$O/new.txt" {}
grep -q ^FAIL "$O/result" && exit 1
exit 0
fi
n=$(ls "$O"/o/*.o | wc -l); echo "== $n objects for $(wc -l < "$O/files") files"
{ ls "$O"/o/*.o; ls "$O"/mods/bse_*.o "$O"/mods/moveset_*.o "$O"/mods/eclipse_*.o; } > "$O/objs"
"$PS3DEV"/ppu/bin/ppu-g++ -mcpu=cell -mhard-float -Wl,--wrap=fopen -Wl,--wrap=rename -Wl,-Map,"$O/sunshine.map" -Wl,--defsym=lbl_80004600=0x80004600 -o "$R/sunshine.elf" @"$O/objs" \
  -L"$PSL1GHT/ppu/lib" -L"$PS3DEV/portlibs/ppu/lib" -lrsx -lgcm_sys -lio -laudio -lnetctl -lnet -lsysmodule -lsysutil -lz -lrt -llv2 -lm > "$O/link.log" 2>&1
rc=$?
grep -oE "undefined reference to .*|cannot find .*|relocation truncated.*|multiple definition of [^;]*" "$O/link.log" | sort | uniq -c | sort -rn > "$O/missing.txt"
if [ $rc != 0 ]; then echo "== link failed: $(wc -l < "$O/missing.txt") different problems"; head -260 "$O/missing.txt"; tail -3 "$O/link.log"; exit 1; fi
"$PS3DEV"/ppu/bin/ppu-size "$R/sunshine.elf"
