#!/bin/bash
# eclipse-build.sh <root>: compiles the mods with clang, which they are written for, for the PS3 (the PC port's platform/mods/eclipse/lib/CMakeLists.txt)
R=$1; T=clang; export M=$R/ext/sms-pc-port/platform/mods E=$R/build/eclipse O=$R/build/mods; mkdir -p "$O"
S=$E/shi/include; SHI="-I$S -I$S/JSystem -I$S/Dolphin -I$S/SMS -I$S/Kamek -I$S/Kuribo"
DEF='-DNDEBUG=1 -DNTSCU -DKURIBO_NO_TYPES -DBETTER_SMS_VERSION="v2.0" -DBETTER_SMS_CUSTOM_MUSIC=1 -DBETTER_SMS_EXTRA_SHINES=1 -DBETTER_SMS_EXTRA_OBJECTS=1 -DBETTER_SMS_EXTRA_COLLISION=1 -DBETTER_SMS_EXTENDED_RENDER_DISTANCE=1 -DBETTER_SMS_SLOT_B_SUPPORT=1 -DBETTER_SMS_SHADOW_MARIO_HEALTHBAR=1 -DSUPER_MARIO_ECLIPSE_VERSION="v1.1"'
OPT="-O2 -g1 -w -funsigned-char -fms-extensions -fno-exceptions -fno-strict-aliasing -fwrapv -ffp-contract=off -fno-stack-protector -include $M/eclipse/shim/sms_mod_prelude.h"
CXXO="-fno-threadsafe-statics -faligned-new=4 -fno-sized-deallocation -std=gnu++20"
CC=clang; CXX=clang++; V=$(ls "$PS3DEV"/ppu/powerpc64-ps3-elf/include/c++ | head -1); I=$PS3DEV/ppu/powerpc64-ps3-elf/include
CARCH="--target=powerpc64-unknown-linux-gnu -mabi=elfv1 -mcpu=970 -mno-altivec -fno-pic -nostdlibinc -fno-use-init-array -isystem $I"
ARCH="--target=powerpc64-unknown-linux-gnu -mabi=elfv1 -mcpu=970 -mno-altivec -fno-pic -nostdinc++ -nostdlibinc -fno-use-init-array -isystem $I/c++/$V -isystem $I/c++/$V/powerpc64-ps3-elf -isystem $I"
CXXO="-fno-threadsafe-statics -fnew-alignment=4 -fno-aligned-new -fno-sized-deallocation -std=gnu++20"
$CXX --version | head -1
{ echo "bse $E/bse/src/cstd/stdlib.c"
  for d in src src/camera src/collision src/debug src/level_select src/libs src/moveset src/objects src/patches src/patches/collision src/physics src/shine src/sunscript src/toolbox src/yoshi; do ls "$E/bse/$d"/*.c "$E/bse/$d"/*.cpp 2>/dev/null | sed 's/^/bse /'; done
  ls "$E"/moveset/src/*.cpp "$E"/moveset/src/*/*.cpp 2>/dev/null | sed 's/^/moveset /'
  ls "$E"/eclipse/src/*.c "$E"/eclipse/src/*.cpp "$E"/eclipse/src/*/*.c "$E"/eclipse/src/*/*.cpp 2>/dev/null | sed 's/^/eclipse /'; } > "$O/files"
export CC CXX ARCH CARCH CXXO OPT DEF SHI
one() { read -r k f <<< "$1"; n=${f#$E/}; n=${n//\//_}
  case $k in bse) I="-I$E/bse/include/BetterSMS -I$E/bse/src -I$E/bse/include";; moveset) I="-I$E/moveset/include -I$E/bse/include -fvisibility=hidden -fvisibility-inlines-hidden";; *) I="-I$E/eclipse/include -I$E/bse/include -fvisibility=hidden -fvisibility-inlines-hidden";; esac
  D=(); for x in $DEF; do D+=("$x"); done
  if [ "${f##*.}" = c ]; then set -- $CC $CARCH $OPT -std=gnu11; else set -- $CXX $ARCH $OPT $CXXO; fi
  if "$@" "${D[@]}" -I"$M/eclipse/shim" -I"$M/include" $I $SHI -c "$f" -o "$O/$n.o" 2> "$O/$n.err"; then echo "OK $k $n"; else echo "FAIL $k $n"; fi; }
export -f one
tr '\n' '\0' < "$O/files" | xargs -0 -P "$(nproc)" -I{} bash -c 'one "$1"' _ {} > "$O/result"
echo "== $T: $(grep -c ^OK "$O/result") of $(wc -l < "$O/files") files compile"
for k in bse moveset eclipse; do echo "   $k: $(grep -c "^OK $k " "$O/result") ok, $(grep -c "^FAIL $k " "$O/result") not"; done
cat "$O"/*.err | grep -E 'error:' | sed -E "s#$E/##g; s/:[0-9]+:[0-9]+:/:/" | sort | uniq -c | sort -rn | head -70 | cut -c1-260
grep -q ^FAIL "$O/result" && exit 1
python3 "$R/tools/eclipse-names.py" "$O" "$R/ext/sms-pc-port/cmake/eclipse.cmake" "$O" || exit 1
# Their static constructors run when the mods start (modhooks.cpp), not when the program does
for m in bse moveset eclipse; do ls "$O/$m"_*.o | xargs -P "$(nproc)" -n 1 "$PS3DEV/ppu/bin/ppu-objcopy" --redefine-syms="$O/$m.names" --rename-section .ctors=sms_mod_ctors || exit 1; done
"$PS3DEV/ppu/bin/ppu-objdump" -h "$O"/*.o | grep -oE ' \.?(sms_mod_)?ctors[^ ]*| \.init_array[^ ]*| \.t(bss|data)[^ ]*' | sort | uniq -c
