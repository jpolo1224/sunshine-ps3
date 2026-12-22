#!/bin/bash
# install.sh <unpacked package>: puts EBOOT.BIN on the Odin, unless a game is running there.
A="$HOME/Library/Android/sdk/platform-tools/adb -P 5038 -s ${ODIN:-192.168.1.208:44687}"; R=/storage/EAB4-B680/ARMSX3; G=$R/config/dev_hdd0/game/SMSPS3001/USRDIR
$A get-state >/dev/null || exit 1
last=$($A shell "tail -c 3000000 $R/cache/ARMSX3.log" | grep -aE "Quit with|Booting|SYS: Path: |Boot successful" | tail -1 | cut -c1-120)
echo "last event: $last"
if [ -n "$($A shell pidof com.armsx3)" ] && ! grep -q "Quit with" <<<"$last" && [ "$2" != force ]; then echo "NOT INSTALLED: a game looks open"; exit 1; fi
$A push "$1/USRDIR/EBOOT.BIN" $G/EBOOT.BIN 2>&1 | tail -1
a=$($A shell "md5sum $G/EBOOT.BIN" | cut -d' ' -f1); b=$(md5 -q "$1/USRDIR/EBOOT.BIN"); [ "$a" = "$b" ] && echo "installed $a" || echo "MISMATCH $a $b"
