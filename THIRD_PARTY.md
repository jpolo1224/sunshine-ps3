# What this port is built from

| Project | License |
| --- | --- |
| [sms-pc-port](https://github.com/chasem-dev/sms-pc-port) and sms-mod-sdk, by chasem-dev and contributors | MIT |
| [Super Mario Sunshine decompilation](https://github.com/doldecomp/sms), by the doldecomp contributors | CC0 1.0 |
| [Super Mario Eclipse](https://github.com/JoshuaMKW/Super-Mario-Eclipse), by JoshuaMK and the Eclipse team | GPL-3.0 |
| [Better Sunshine Engine](https://github.com/DotKuribo/BetterSunshineEngine) | GPL-3.0 |
| [Better Sunshine Moveset](https://github.com/JoshuaMKW/BetterSunshineMoveset) | GPL-3.0 |
| [SunshineHeaderInterface](https://github.com/JoshuaMKW/SunshineHeaderInterface) | GPL-3.0 |
| Invite codes: the same format as [sms-launcher](https://github.com/chasem-dev/sms-launcher) | MIT |
| [Inter](https://github.com/rsms/inter), by The Inter Project Authors | SIL Open Font License 1.1 |
| [stb](https://github.com/nothings/stb), by Sean Barrett | Public domain or MIT |
| [PSL1GHT](https://github.com/ps3dev/PSL1GHT), by the PS3 homebrew community | MIT |
| [zlib](https://zlib.net), by Jean-loup Gailly and Mark Adler | zlib |

The code of Super Mario Eclipse and the three projects under it is fetched when the port is built, at the revisions
`tools/eclipse-sources.sh` pins, and becomes part of the program. So the finished package, `sunshine.pkg`, is under the
[GNU General Public License, version 3](COPYING.GPL-3.0). Its source is this repository and what its workflow fetches.
