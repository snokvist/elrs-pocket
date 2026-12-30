# Not made here

Copies, so that this repository builds by itself. Nothing is fetched. The rest is snokvist's, GPL-2.0-only.

| Folder | From | Commit | |
|---|---|---|---|
| `fpvnow/` | [snokvist/fpvNOW](https://github.com/snokvist/fpvNOW) | `1a2bbc2d` | The ExpressLRS decoder and the hop follower. GPL-2.0-only. Not changed here |
| `edgetx-sounds/` | [EdgeTX/edgetx-sdcard-sounds](https://github.com/EdgeTX/edgetx-sdcard-sounds), `SOUNDS/en` | `dee92eb5` | Nine of its words. Changed here on 2026-12-28: the silence before and after them cut off, and written as 16-bit WAV at 16 kHz. GPL-2.0 |
| `../chip/` | [snokvist/waybeam-sdr](https://github.com/snokvist/waybeam-sdr), `cypress/` and `src/cyw43*` | `95ff7b69` | The Wi-Fi chip's driver patch, programs and scripts. Since then changed here: one class for the way to the chip, and the transmitter's sender in C++. GPL-2.0-only; the driver patch ISC, as brcmfmac is: `../LICENSES/brcmfmac-ISC.txt`; from [cyw43-fun](https://github.com/MakerClassCZ/cyw43-fun): MIT, `../chip/firmware/LICENSE.cyw43-fun` |
| `../src/app/fb.*`, `lease.*`, `font_data.h` | [snokvist/wsdr-pocket](https://github.com/snokvist/wsdr-pocket) | `c175d95` | The screen. GPL-2.0-only; the font is Terminus Font, SIL Open Font License 1.1: `../LICENSES/Terminus-OFL-1.1.txt` |

**What is to be better in the decoder is changed in fpvNOW** and then copied: `third_party/update-fpvnow.sh CHECKOUT` does it and says the commit to write here.

ExpressLRS itself (GPL-3.0) was read, and used to check this one's packets against. None of it is in here. Infineon's firmware is not either: the
one that is installed on the board is used.

## In the package

| Files | Licence |
|---|---|
| `elrs-pocket`, the scripts, the units, the icon | GPL-2.0-only. The letters in `elrs-pocket`: OFL-1.1 |
| `elrs-radio` | GPL-2.0-only, with fpvNOW's decoder. The programs for the Wi-Fi chip in it are in part cyw43-fun's: MIT |
| `brcmfmac.ko`, `brcmfmac-cyw.ko` | ISC. Linux's driver, changed ([where from](https://github.com/snokvist/elrs-pocket/blob/main/docs/build.md#the-driver)) |
| `sounds/` | GPL-2.0, EdgeTX's, changed |

fftw (GPL-2.0-or-later) is the system's own. The texts are beside this file, in `/usr/share/doc/elrs-pocket/`. The source is this repository, at the commit the version names.
