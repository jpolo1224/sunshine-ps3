#!/bin/bash
# crash.sh <out/boot-N>: what a run on the Odin left behind, with the crash's functions named.
O=$1; A="$HOME/Library/Android/sdk/platform-tools/adb -P 5038 -s ${ODIN:-192.168.1.208:44687}"; R=/storage/EAB4-B680/ARMSX3; mkdir -p "$O/run"
$A pull $R/config/dev_hdd0/game/SMSPS3001/USRDIR/log.txt "$O/run/" >/dev/null 2>&1
# the log keeps every run of the session: the last 12 MB hold this one
$A shell "tail -c 12000000 $R/cache/ARMSX3.log" > "$O/run/ARMSX3.log"; $A shell "tail -c 20000 $R/cache/TTY.log" > "$O/run/TTY.log"
ip() { sed -E 's/([0-9]{1,3}\.){3}[0-9]{1,3}/<ip>/g'; }
echo "#### log.txt"; tail -50 "$O/run/log.txt" | cut -c1-220 | ip; echo "#### TTY"; sed -n '/Sunshine for PS3/,$p' "$O/run/TTY.log" | tail -60 | cut -c1-220 | ip
echo "#### errors"; awk '/Booting|SMSPS3001.*EBOOT/{f=1} f' "$O/run/ARMSX3.log" | grep -aE "·F |·E |·U .*TODO|VM: Access|Unknown|Illegal" | cut -c1-230 | ip | tail -25
SY=$(ls -d "$HOME"/Library/Android/sdk/ndk/*/toolchains/llvm/prebuilt/*/bin | tail -1)/llvm-symbolizer
echo "#### call stack"; grep -aE "·F .*VM: Access" "$O/run/ARMSX3.log" | tail -1 | cut -c1-200
L=$(grep -anE "·F .*VM: Access" "$O/run/ARMSX3.log" | tail -1 | cut -d: -f1); [ -n "$L" ] && head -$L "$O/run/ARMSX3.log" | tail -400 | grep -aE "^0x[0-9a-f]+ \(0x0\) called|^> from" | awk '/called/{b=""} {b=b $0 "\n"} END{printf "%s", b}' | grep -oE "0x[0-9a-f]{8}" | awk 'NR==1||!/^0xd0/' | while read a; do echo "$a $("$SY" --obj="$O/sunshine.elf" $a | head -2 | tr '\n' ' ' | sed 's,/__w/[^ ]*/build/port/../../,,;s,/__w/[^ ]*/build/,,')"; done
echo "#### registers"; [ -n "$L" ] && head -$L "$O/run/ARMSX3.log" | tail -420 | grep -aE "^(r[0-9]+|lr|ctr|cia|pc): " | cut -c1-110
