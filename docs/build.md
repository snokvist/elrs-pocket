# Building from source

[Back to the README](../README.md)

## The programs and their tests

On any Linux with cmake, a C++20 compiler and fftw3's single-precision library (`libfftw3-dev`):

```sh
cmake -B build && cmake --build build -j && ctest --test-dir build
```

- `link` and `follow` run anywhere, half a minute each.
- `radio` and `radio4` run the radio program on a made-up chip and **measure times**: some 50 s each, one after the other. They want a computer with some 12 cores that does nothing else. On two cores, or beside other work, they fail with
  "this computer is too slow", or with too few answers.
- The app opens on a PC too: `build/elrs-pocket --fb none`. `--radio build/fake-radio` gives it the made-up chip.

## The package

**As it is released:** on Debian 13 for arm64, for example a Raspberry Pi with the 64-bit system, or a container. As root: it installs what it needs. Not on the Cardputer Zero, whose memory is too small.

```sh
sudo packaging/build-all.sh out      # out/elrs-pocket_arm64.deb
```

`.github/workflows/build.yml` does just that.

**Cross-built on a PC,** with an arm64 compiler and a sysroot that has fftw3f:

```sh
cmake -B build-arm64 -DCMAKE_TOOLCHAIN_FILE=your-arm64.cmake && cmake --build build-arm64 -j
packaging/package.sh build-arm64 out
```

## The kernel and the firmware

- **Nothing is built for a kernel.** It needs `uio_pdrv_genirq`, and for DMA `/dev/mem` and `/dev/vcio`. Raspberry Pi's kernel has them. Tried with `6.18.39+rpt-rpi-v8` only.
- **The Wi-Fi firmware has to be 7.95.75:** the programs on the chip use its addresses. It is not in the package; the installed one is used. For another version these have to be found anew.

## The programs on the chip

`chip/cyw43_fw.h` and `chip/cyw43_tx_fw.h` hold them, built. `chip/firmware/build.sh` and `chip/tx/build.sh` make them anew, with a compiler for Cortex-M3.

## A release

1. The version is in `CMakeLists.txt`. Tag the commit `v` and that version: without the tag the package calls itself older than the release.
2. Take the package the build made for the tag, and try it on a board.
3. Publish it as a release, **not as a pre-release**: the README's link leads to the latest release only.

M5Stack's Store has not been looked into. `packaging/deb/` puts files where M5Stack's own packages have them.

## Pictures

`docs/frame.py SCREEN.png OUT.png` puts a frame around what Fn+P saves. It needs Pillow.
