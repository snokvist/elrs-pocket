# Not made here

Copies, so that this repository builds by itself. Nothing is fetched.

| Folder | From | Commit | |
|---|---|---|---|
| `fpvnow/` | [snokvist/fpvNOW](https://github.com/snokvist/fpvNOW) | `3f2e4d36` | The ExpressLRS decoder and the hop follower. GPL-2.0-only. **Changed here on 2026-12-30:** `src/elrs_follow.*` and its test follow links of version 4 too. fpvNOW has its own way for that since its #87 (2026-12-29): it finds the version by itself, and tells a receiver's answers by their time. **The two do not fit: do not run `update-fpvnow.sh` before `src/radio` is changed for it** |
| `edgetx-sounds/` | [EdgeTX/edgetx-sdcard-sounds](https://github.com/EdgeTX/edgetx-sdcard-sounds), `SOUNDS/en` | `dee92eb5` | Nine of its words. Changed here on 2026-12-28: the silence before and after them cut off, and written as 16-bit WAV at 16 kHz. GPL-2.0 |
| `../chip/` | [snokvist/waybeam-sdr](https://github.com/snokvist/waybeam-sdr), `cypress/` and `src/cyw43*` | `95ff7b69` | The Wi-Fi chip's driver patch, programs and scripts. Since then changed here: one class for the way to the chip, and the transmitter's sender in C++. GPL-2.0-only; the driver patch ISC; from [cyw43-fun](https://github.com/MakerClassCZ/cyw43-fun): MIT, `../chip/firmware/LICENSE.cyw43-fun` |
| `../src/app/fb.*`, `lease.*`, `font_data.h` | [snokvist/wsdr-pocket](https://github.com/snokvist/wsdr-pocket) | `c175d95` | The screen. GPL-2.0-only; the font is Terminus, SIL Open Font License 1.1 |

**What is to be better in the decoder is changed in fpvNOW** and then copied: `third_party/update-fpvnow.sh CHECKOUT` does it and says the commit to write here.

ExpressLRS itself (GPL-3.0) was read, and used to check this one's packets against. None of it is in here. Infineon's firmware is not either: the
one that is installed on the board is used.
