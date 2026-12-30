<h1 align="center">elrs-pocket</h1>
<p align="center">An ExpressLRS receiver and transmitter in your pocket, on the M5Stack Cardputer Zero's own Wi-Fi chip. No radio module.</p>
<p align="center">
    <a href="LICENSE"><img alt="License: GPL-2.0-only" src="https://img.shields.io/badge/license-GPL--2.0--only-ff5a1f"></a>
    <a href="https://github.com/snokvist/elrs-pocket/releases"><img alt="GitHub release" src="https://img.shields.io/github/v/release/snokvist/elrs-pocket?logo=github&color=ff5a1f"></a>
</p>

<p align="center">
    <img alt="The RECEIVE page: sticks, link quality and level" src="docs/images/receive.png" width="430">
    <img alt="The TRANSMIT page: sticks, power, and what the receiver answers" src="docs/images/transmit.png" width="430">
</p>
<p align="center"><sub>Screenshots with sample data</sub></p>

ExpressLRS normally needs a LoRa radio chip. The Cardputer Zero has none, but its Wi-Fi chip can be turned into a software-defined radio, and
elrs-pocket makes and reads the LoRa signal in software.

- **RECEIVE** follows your radio by its binding phrase, shows sticks and link, and gives the channels out as CRSF, like a receiver. It can also answer, so that the radio shows a connection and telemetry.
- **TRANSMIT** sends sticks to a real ExpressLRS receiver, from the keys or from CRSF on a serial port, and shows the telemetry that comes back.

> [!WARNING]
> **TRANSMIT controls every powered receiver that has your binding phrase.** Unplug your other craft first, and take the propellers off the one you test.

## What works

2.4 GHz, at 50, 100, 150, 250, 333 and 500 Hz. Not F500, F1000 or 900 MHz.

| | ExpressLRS 3.x | ExpressLRS 4.x |
|---|---|---|
| **TRANSMIT** to a real receiver | yes, all six rates | yes, all six rates |
| **RECEIVE** from a real radio | yes, all six rates | yes, all six rates. 8 channels only at 100 and 333 Hz |
| **Answering** the radio | yes, all six rates | yes, all six rates |

- **Reception:** 223,872 of 223,995 packets at 500 Hz, over ten minutes in the same room, while answering.
- **Delay**, from sticks at the serial port to a real receiver's output: 22 to 28 ms at 50 Hz, 5 ms at 500 Hz.
- **Power:** about -6 dBm at most (estimated), enough for the bench, not for flying. The range has not been measured.
- **4.x reception** was tested with an ExpressLRS 4.1.0 transmitter module driven by a computer, not yet with a complete radio.

[Every test, and what has not been tried](docs/measurements.md)

## Install

You need a **Cardputer Zero** with M5Stack's own system image. Tested with kernel `6.18.39+rpt-rpi-v8`, which the images from September to December 2026 have. The Zero-Lite is untested.

```sh
curl -LO https://github.com/snokvist/elrs-pocket/releases/latest/download/elrs-pocket_arm64.deb
sudo apt install ./elrs-pocket_arm64.deb
```

**ELRS** is then on the HOME screen. To remove it: `sudo apt remove elrs-pocket`.

**What it does to your board**

- **Wi-Fi is off while the app runs**, and SSH over Wi-Fi with it. It comes back some 3 s after you leave.
- The app loads a changed copy of the Wi-Fi firmware into the chip's memory. No installed file is changed, and no driver is added.
- Only the radio part runs as root. systemd starts it when the app asks, for users in the group `plugdev`; the board's own user is in it.
- It needs Wi-Fi firmware 7.95.75, which the system image has. If an update replaces it, the app says so, and you need a newer release.

## Quick start

Start **ELRS**, and type your binding phrase. **Tab** changes the page.

**RECEIVE:** switch your radio on. The page finds it by itself. To answer the radio with `T`, unplug the real receiver first: two that answer at once disturb each other.

**TRANSMIT:** switch your real radio off, power the receiver, then press **Enter**.

| Key | |
|---|---|
| `Tab` | the other page |
| `P` | another binding phrase |
| `X` | ExpressLRS 3.x or 4.x |
| `T` | RECEIVE: answer the radio, off at first. TRANSMIT: telemetry on or off |
| `V` | power, for whatever sends |
| `A` | RECEIVE: accept the model, when the radio's Model Match is on |
| `R`, `O` | TRANSMIT: packet rate; where the sticks come from |
| `Enter`, `Esc` | TRANSMIT: begin, stop |
| **`Space`** | **disarm at once, throttle to 0** |
| `Esc` `Esc` | leave |

Flying keys, arming, sounds and Model Match: [Using it](docs/using.md)

## Connect it

The channels go out as CRSF on both ports at once. TRANSMIT takes sticks from either.

| Port | Where | |
|---|---|---|
| **USB** | the right USB-C port, with the switch on the left side at **slave** | a serial port on the computer, any baud rate |
| **UART** | Grove: yellow = TX, white = RX, black = GND | 3.3 V, 420000 baud, not inverted |

Without a link no channels come out, so a flight controller goes into failsafe. A real one has not been tried yet.

The top connector, baud rates and timing: [The serial ports](docs/serial-ports.md)

## Documentation

- [Using it](docs/using.md): each key, sounds, Model Match, ExpressLRS 4.x, telemetry
- [The serial ports](docs/serial-ports.md)
- [Measurements](docs/measurements.md): delay, each test, what has not been tried
- [How it works](docs/how-it-works.md)
- [Building from source](docs/build.md)

## Related projects

- [waybeam-sdr](https://github.com/snokvist/waybeam-sdr/tree/main/cypress): the Wi-Fi chip as a receiver for anything at 2.4 GHz. The radio part here comes from it.
- [fpvNOW](https://github.com/snokvist/fpvNOW): where the ExpressLRS decoder comes from.
- [Wilo-lora-interop](https://github.com/davidbuzz/Wilo-lora-interop): the same idea on a Pico 2 W and an ESP32-S3.
- [esp32-s3-elrs-receiver](https://github.com/villimikko/esp32-s3-elrs-receiver), [ChiplessLRS](https://github.com/HoarderSam/ChiplessLRS): receivers on ESP32 chips.

## License

GPL-2.0-only. How the chip is tuned and programmed comes from [cyw43-fun](https://github.com/MakerClassCZ/cyw43-fun) by Vladimír Smitka (MIT). The words are
[EdgeTX](https://github.com/EdgeTX/edgetx-sdcard-sounds)'s, the font is Terminus. [All parts by others](third_party/README.md)

Not connected with the ExpressLRS project or M5Stack. None of ExpressLRS's code and none of Infineon's firmware is in here.
