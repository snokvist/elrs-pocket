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
<p align="center"><sub>The app's own screens. The link in them is made up, and the frame is not a drawing of the board.</sub></p>

ExpressLRS normally needs a LoRa radio chip. The Cardputer Zero has none, but its Wi-Fi chip can be turned into a software-defined radio, and
elrs-pocket makes and reads the LoRa signal in software.

- **RECEIVE** follows your radio by its binding phrase, shows sticks and link, and gives the channels out as CRSF, like a receiver. It can also answer, so that the radio shows a connection and telemetry.
- **TRANSMIT** sends sticks to a real ExpressLRS receiver, from the keys or from CRSF on a serial port, and shows the telemetry that comes back.

> [!WARNING]
> This is a bench tool, built with a lot of help from AI. Do not fly with it. Take the propellers off, and set up and try your receiver's failsafe
> first. Its transmitter is weak, and its range has not been measured. Which rules apply to a transmitter where you are is for you to know.

## What works

2.4 GHz, at 50, 100, 150, 250, 333 and 500 Hz. Not F500, F1000 or 900 MHz.

| | ExpressLRS 3.x | ExpressLRS 4.x |
|---|---|---|
| **TRANSMIT** to a real receiver | yes, all six rates | yes, all six rates |
| **RECEIVE** from a real radio | yes, all six rates | yes, all six rates. 8 channels only at 100 and 333 Hz |
| **Answering** the radio | yes, all six rates | yes, all six rates |

- At 500 Hz it read 223,872 of 223,995 packets from a radio in the same room, over ten minutes, while answering it at the lowest power.
- From the sticks at the serial port to a real receiver's output: 22 to 28 ms at 50 Hz, 5 ms at 500 Hz (medians). From a source that follows its timing frames 13 and 4 ms; a real radio has not been tried there.
- What it received on 4.x came from a transmitter module with the official ExpressLRS 4.1.0, a few seconds at each rate and five minutes at 500 Hz. A computer moved its sticks; a whole radio with 4.x has not been tried.
- One damaged packet alone neither arms nor disarms. That is shown in tests only: none can be made to come over the air.

One board was used for all of it, with receivers in the same building. The way the app runs the Wi-Fi chip is new since 2026-12-30, and most of this was measured before. Since then: TRANSMIT,
disarmed, on 3.x and 4.x at all six rates; RECEIVE on 4.x at all six, on 3.x at 50, 250 and 500 Hz; answering on 4.x at all six, five minutes of it at 500 Hz, and on 3.x two minutes at 500 Hz. [Every test, and what has not been tried](docs/measurements.md)

## Install

You need a **Cardputer Zero**, on M5Stack's own system image. It was tried with kernel `6.18.39+rpt-rpi-v8`, which all of them from September to December 2026 have. The Zero-Lite has the same Wi-Fi,
but has not been tried.

```sh
curl -LO https://github.com/snokvist/elrs-pocket/releases/latest/download/elrs-pocket_arm64.deb
sudo apt install ./elrs-pocket_arm64.deb
```

**ELRS** is then on the HOME screen. To remove it: `sudo apt remove elrs-pocket`.

**What it does to your board**

- **Wi-Fi is off while the app runs**, and SSH over Wi-Fi with it. It comes back some 3 s after you leave; if not, a restart brings it back.
- While it runs, the app's radio part has the Wi-Fi chip in place of the kernel, with a changed copy of its firmware in memory. Nothing installed is touched, and no driver is added.
- The radio part runs as root, started by systemd when the app asks for it. The app itself does not. Whoever is in the group `plugdev`, as the board's own user is, can start it.
- **It needs the Wi-Fi firmware 7.95.75**, which the system has. Should an update bring another one, the app says so, and the Wi-Fi comes back when you leave. It then needs a new release. A new kernel should not matter, but no other one has been tried.

## Quick start

Start **ELRS**, and type your binding phrase. **Tab** changes the page.

**RECEIVE:** switch your radio on. The page finds it by itself.

**TRANSMIT:** propellers off. Switch your real radio off, power the receiver, then press **Enter**.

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

> [!IMPORTANT]
> **Before RECEIVE answers a radio, take the power off the real receiver.** Two that answer at once disturb each other.

## Connect it

The channels go out as CRSF on both ports at once. TRANSMIT takes sticks from either.

| Port | Where | |
|---|---|---|
| **USB** | the right USB-C port, with the switch on the left side at **slave** | a serial port on the computer, any baud rate |
| **UART** | Grove: yellow = TX, white = RX, black = GND | 3.3 V, 420000 baud, not inverted |

Without a link no channels come out, which is what a flight controller's failsafe waits for. It has not been tried with a real flight controller yet.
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
