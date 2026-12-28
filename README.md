# elrs-pocket

The M5Stack Cardputer Zero as an **ExpressLRS receiver and transmitter**, by its own Wi-Fi chip. No radio module, no adapter.

- **RECEIVE:** hears a radio with your binding phrase, shows its sticks and the link, and gives the channels out as CRSF, as a receiver does.
- **TRANSMIT:** sends sticks to whatever is bound to the phrase: from the board's keys, or from CRSF that comes in on a serial port.
- On both pages the channels go out on **two serial ports at once**: the right USB-C port, where a computer sees a serial port, and the UART on
  the Grove port.

It needs nothing but the board: no wsdr-pocket, no waybeam-sdr. ExpressLRS 3.x, 2.4 GHz, **50 Hz**.

**It is a bench tool.** The transmitter is weak (estimated: -18 dBm at 2/8, -6 dBm at 8/8), has no telemetry, and was tried with one receiver in one
room. Take the propellers off, and set up and try the receiver's failsafe first. Which rules apply to a transmitter where you are is for you to know.

## Using it

The board has no Wi-Fi while the app runs; it comes back some 5 s after. The first time, the app asks for the binding phrase.

| Key | |
|---|---|
| Tab | the other page |
| P | another phrase |
| U, B | the UART on or off; its baud rate (420000, 400000, 115200, 921600) |
| Esc Esc | leave |
| Fn+P | a picture of the screen, into the home folder |
| **TRANSMIT** | |
| O | where the sticks come from: keys, USB, UART |
| V | power: 1, 2, 4 or 8 of the amplifier's 8 stages |
| Enter | begin to send. It never begins by itself |
| Esc | stop. The last packets say "disarmed" |

With the sticks from the keys, while it sends:

| | |
|---|---|
| W S | throttle; it stays where it is |
| A D, I K, J L | yaw, pitch, roll: half the way, with Shift all of it |
| Enter, held for a second, throttle at 0 | **armed** (AUX1) |
| Space | **disarmed, throttle at 0, at once** |
| 2 3 4 | AUX2, AUX3, AUX4 |

## The serial ports

CRSF, 8N1, both directions, the same on both.

| Port | Where | |
|---|---|---|
| USB | the **right USB-C** port | `/dev/ttyACM*` on Linux, a COM port on Windows; any baud rate |
| UART | Grove: **yellow = TX, white = RX**, black = GND. Also pins 12 (TX) and 14 (RX) of the top connector | **3.3 V**, `/dev/serial0`. Not inverted |

- **USB works only with the switch on the board's left side at "slave" (left/up).** The board's USB-A, left USB-C and Ethernet are off then: that is how
  the board is wired. At "host" everything else works, the UART too, and the page says "no computer".
- **Going out:** a channel frame for each packet (50 a second). While receiving also link statistics, five a second, with quality 0 when there is no
  link; channel 15 is the quality and 16 the level, as ExpressLRS's receivers have it. **Without a link no channel frames come out**: that is what a flight
  controller's failsafe waits for. A receiver's first frame waits until each switch has been heard once.
- **Coming in** (TRANSMIT, with O at USB or UART): channel frames, at least two a second. It begins to send when AUX1 is low. When none comes for half a
  second it stops sending; it begins again by itself once they are back, with AUX1 low.
- While receiving, what comes in is not used: there is no telemetry.
- The Grove port's 5 V is off, and this app leaves it so (Settings > ExtPort). Do not switch it on if what you connect has power of its own.
- The UART's bits were measured 1 to 2.5 % longer than they should be, which serial receivers allow for.
- If M5Stack's ADB is on, the USB port is taken, and this app does without.

## What was tried (one board, 2026-12-28)

| | |
|---|---|
| Channels into packets, and out of them, against ExpressLRS 3.6.4's own code, two phrases, "hybrid" and "wide" switches | 99630 of 99630 the same |
| TRANSMIT from the app, keys pressed by a program, to a real ExpressLRS receiver | each key as it should be; longest gap 41 ms |
| The app killed while armed and sending | the receiver said "disarmed" 60 ms later; off the air after 0.3 s, Wi-Fi back |
| Sticks in by serial, on a pseudo terminal, transmitter off | begins only disarmed; stops after 0.5 s of silence |
| USB serial port on the board, switch at "host" | comes and goes, Ethernet stays |
| `ctest` | the decoder on made signals, packets, ports, keys |

**Not tried yet:** RECEIVE with a radio on the air in this app (the same decoder and chip code got 2384 of 2385 packets in wsdr-pocket); USB with a
computer at the other end; the UART with anything connected; the keys by hand; a phrase whose chirps are mirrored (every second one) with a real receiver.

## Building

```sh
cmake -B build && cmake --build build -j && ctest --test-dir build      # any Linux: needs fftw3f
```

For the board, cross-built (an arm64 compiler, and a sysroot or multiarch with fftw3f):

```sh
cmake -B build-arm64 -DCMAKE_TOOLCHAIN_FILE=your-arm64.cmake && cmake --build build-arm64 -j
ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- chip/driver/build.sh KDIR linux/drivers/net/wireless/broadcom/brcm80211
packaging/package.sh build-arm64 out && scp -r out pi@BOARD:elrs-pocket && ssh pi@BOARD sudo elrs-pocket/install.sh
```

The driver has to be built for exactly the kernel that runs, and again after each kernel update; the installer refuses another one's. More about it, and
how the chip is made to do this: [waybeam-sdr's cypress/](https://github.com/snokvist/waybeam-sdr/tree/main/cypress).

## How it is made

```
elrs-pocket (the launcher's user)  --lines-->  elrs-radio.sh (root)  ->  elrs-radio  ->  the Wi-Fi chip
 src/app: screen, keys, settings                packaging: Wi-Fi off      src/radio        chip/
                                                and on, USB port               \->  USB and UART, CRSF
```

`elrs-radio` can do without the app: `src/radio/main.cpp` lists what it takes and says.

GPL-2.0-only. What is from elsewhere: [third_party/README.md](third_party/README.md).
