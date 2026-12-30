# elrs-pocket

The M5Stack Cardputer Zero as an **ExpressLRS receiver and transmitter**, by its own Wi-Fi chip. No radio module, no adapter.

- **RECEIVE:** hears a radio with your binding phrase, shows its sticks and the link, and gives the channels out as CRSF, as a receiver does.
  If you switch it on, it also answers the radio, which then shows a connection.
- **TRANSMIT:** sends sticks to whatever is bound to the phrase: from the board's keys, or from CRSF that comes in on a serial port.
- On both pages the channels go out on **two serial ports at once**: the right USB-C port, where a computer sees a serial port, and the UART on
  the Grove port. (When sticks come in by one of them, they go out by the other only.)

It needs nothing but the board: no wsdr-pocket, no waybeam-sdr. ExpressLRS **3.x or 4.x** (key X), 2.4 GHz: it sends and receives at **50, 100, 150, 250,
333 and 500 Hz**. (100 and 333 are its "Full" rates: 8 channels with 10 bits and AUX1 in every packet.)

**It is a bench tool.** The transmitter is weak (estimated: -18 dBm at 2/8, -6 dBm at 8/8), and was tried with one receiver in one
room. Take the propellers off, and set up and try the receiver's failsafe first. Which rules apply to a transmitter where you are is for you to know.

## Using it

The board has no Wi-Fi while the app runs; it comes back some 5 s after. The first time, the app asks for the binding phrase.

| Key | |
|---|---|
| Tab | the other page |
| P | another phrase |
| U, B | the UART on or off; its baud rate (420000, 400000, 115200, 921600) |
| E E | the UART on the top connector as well. **This puts 5 V on that connector's pin 6.** Off at first, and kept until E, once, or U switches it off |
| X | ExpressLRS 3.x or 4.x, for both pages: the two do not hear each other. 3.x at first |
| M | sounds on or off, while it sends too |
| Esc Esc | leave |
| A | RECEIVE, when the radio's Model Match is on: accept this model's sticks, or no more |
| T | RECEIVE: answer the radio, or only listen. Off at first. V is its power then, as when it sends |
| Fn+P | a picture of the screen, into the home folder |
| **TRANSMIT** | |
| O | where the sticks come from: keys, USB, UART |
| R | packets a second: 50, 100, 150, 250, 333, 500 |
| V | power: 1, 2, 4 or 8 of the amplifier's 8 stages |
| T | telemetry on or off |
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

## Model Match

With it on, the radio says which model its sticks are for, and a receiver that is set to another one hands nothing on. So does this:

- **RECEIVE** shows "OTHER MODEL" and the model's number (EdgeTX's "receiver number"), and no channels go out; the link statistics say quality 0, as without a link. **A** accepts the
  model, and is kept with the phrase; A again takes it back. The radio can change its model at any time: it counts from its next sync packet on.
- With Model Match off, all is handed on, also after a model has been accepted (a receiver that is set to a model would hand nothing on then). Model 63 looks the same as "off": ExpressLRS sends the same for both.
- **TRANSMIT** sends as with Model Match off. A receiver that has been set to a model hears that, and hands nothing on: "heard OTHER MODEL". Switch Model Match off in the
  radio's ExpressLRS menu while that receiver is connected to it: this takes the number out of the receiver.

## ExpressLRS 4.x

The same rates on the same radio signal; the packets are others: another sync channel and hop order, the packet's number in its checksum, other sync packets and telemetry.

- **"Armed" is a bit of its own.** TRANSMIT sets it by AUX1, as a radio does that has no other arming switch set. At 100 and 333 Hz AUX1 goes as a channel as well.
- RECEIVE hands AUX1 on as the packets have it, and "armed" on channel 14, as a real receiver does. A radio can take it from another switch: the page and the sounds go by AUX1 alone.
- AUX2 to AUX8 have 64 steps with "wide" switches.
- **RECEIVE takes the sticks from every other packet.** A receiver's answer looks the same as a packet with sticks, and what tells them apart, the telemetry ratio, is said so seldom that it can
  be missed. But an answer always has an even number, which is in its checksum: what has an odd one is the radio's. So 250 Hz gives new sticks 125 times a second, and AUX1 on or off counts
  after two of these: up to three packets later.
- **RECEIVE reads 8 channels only at 100 and 333 Hz.** With 12 or 16 every packet has one half of them, AUX1 or the sticks in one half only, and those could stay away for a while. It says so, and stops: with 16 at once, with 12
  as soon as the other half comes (when telemetry is off that can take some 10 s, and channels 9 to 12 are low until then).
- When the radio's switch mode is changed while it sends, AUX2 and up can be wrong until its next sync packet, as in a real receiver.

## Sounds

As with a radio in the hands, by the board's own speaker (its volume: the board's settings). The words are EdgeTX's own.

| | |
|---|---|
| "telemetry connected", "telemetry recovered" | RECEIVE: the radio's link is there, or there again. TRANSMIT: the receiver answers, or answers again |
| "telemetry lost" | the link is lost |
| "RF signal low", "RF signal critical" | link quality under 70 % (each 10 s), under 50 % (each 5 s) |
| "armed", "disarmed" | AUX1 |
| two tones up, two down | TRANSMIT: on the air, off the air |
| "switch warning" | told to send, but AUX1 is on: it waits until that is off |
| two long tones down | no sticks come in, or no more |
| "warning" | an error; the page says which |

"Disarmed" is said only when it comes over the air: a link lost while armed says "lost" and no more, until it is back.

## RECEIVE answers the radio

**T** on the RECEIVE page. A receiver that answers is a transmitter: it is off until you switch it on, and "ANSWERING" stands at the top while it does.

- **The real receiver must have no power.** Two that answer at once disturb each other, and both would hand the sticks on.
- The radio gets link statistics: quality, level (good to some 5 dB; never said to be over -10 dBm, as some radios turn their power down then), and that the model matches. The
  signal-to-noise ratio is only worked out from the level.
- What the radio sends to its receiver (a setting from its menu, say) is confirmed, and nothing is done with it. Unconfirmed, the radio would repeat it in every second packet.
- What a flight controller says at one of the serial ports (battery, GPS, flight mode) goes to the radio, some seconds old at the usual telemetry ratios.
- It answers only in the slots the radio leaves free ("250 Hz, 1:64" on the page; "never": telemetry is off in the radio), only while it hears it, and never for a model that has not
  been accepted.
- For an answer the chip stops listening for its length and some 0.6 ms more. The packets before and after it are not lost by that.
- It stops by itself when the chip is too hot, until it has cooled down, and for good when its program finds that a packet did not end as it should; the chip's own watchdog is behind that.

## Telemetry

As ExpressLRS does it, one packet in so many is left out, and the receiver answers in its place: 1 in 16 at 50 Hz, 32 at 100 and 150, 64 at 250, 128 at 333 and 500.
The chip turns from sending to receiving in 0.15 ms and back in 0.17 ms.

- The page says how the receiver hears this transmitter: "heard 100%, -74 dBm". "No answer" when five in a row have not come (1.1 to 1.9 s, as a module has it): it is not there, does not hear
  us, or its telemetry is off ("Force telemetry OFF" in its settings).
- The radio, at the port the sticks come from, gets link statistics as from a module (CRSF 0x14), four a second, only while answers come in. The power, and the
  signal-to-noise ratio of the way back, are not known: 0. Not tried with a real radio.
- **What the flight controller says** (battery, GPS, flight mode, vario ..) goes to the same radio as it came, one CRSF frame at a time, once it is whole and
  its checksum is right. Not channels, link statistics or timing: those are never taken from the air. The page shows the voltage and the mAh used, the flight mode and the number of satellites: grey after 20 s without news, gone after 60.
- It is slow, as with a module at these ratios: a frame each 0.8 s at 100 and 333 Hz, 1.3 to 2.2 s at the others; long ones (60 bytes) up to 8 s. When the
  app has just been started, the first one can take 10 to 16 s: the receiver still waits for an answer to what it said last.
- The packet right after an answer can have sticks that are one packet older.

## Delay

It hands on what it gets as soon as it can, as an ExpressLRS module and receiver do.

**TRANSMIT**, from the sticks at the serial port to a real receiver's output (medians, some 20 jumps of a stick each):

| | 50 Hz | 100 Hz | 150 Hz | 250 Hz | 333 Hz | 500 Hz |
|---|---|---|---|---|---|---|
| a source that follows the timing frames | 13.4 ms | 10.0 | 8.4 | 5.8 | 4.5 | 4.0 |
| one that does not (200 frames a second) | 23 | | | | | |
| of that, on the air | 10.8 | 7.6 | 5.9 | 3.3 | 2.4 | 1.5 |

- There is no queue: the newest sticks are taken 0.35 ms before each packet goes out, somewhat earlier while the board is very busy. Should they not be
  in the chip in time, the packet goes out with those of the one before: the chip has 30 to 40 ms of packets in store, all of them made anew each time.
  Once a packet has said "disarmed", none from before it goes out any more, whatever holds the board up.
- **Timing frames:** the port the sticks come from gets CRSF frames 0x3A, five a second, as from a module. A radio with EdgeTX sends its sticks right
  before they are needed then (tried with a made radio, not with a real one).
- AUX1 is in each packet, AUX2 to AUX8 take turns: up to 14 packets more. At 100 and 333 Hz AUX2 to AUX5 are in each packet too, and AUX6 to AUX8 are not sent.
- **A new rate:** a receiver stays at the rate it had last, and the one tried here did not look for others within 45 s. So before it sends, the app tells it
  on all the others where to go (0.5 s). The link then begins on the channel where receivers wait: most are there 0.1 s later, some after one more round of the channels (1 to 3 s). When the rate was changed it first waits until the receiver has given up the old link (4 s).

**RECEIVE:** 1.9 ms from a packet's end to the serial port at 50 Hz, 1.4 at 250 (made packets, on the board). A change of AUX1, on or off, takes
one more packet with sticks that gets through (on a weak link that can take a while: some 0.2 s at 50 Hz with nine of ten lost): a damaged one can pass its short checksum by chance, and one alone neither arms nor disarms. (With 4.x at 100 and 333 Hz that is "armed", and AUX1 when it moves by more than an eighth of its way.)

What is between a serial port and the air has realtime priority. With all four CPUs counting, or with four programs
reading files, 99 % of the packets had the newest sticks (250 and 500 Hz); none was missed.

## The serial ports

CRSF, 8N1, both directions, the same on both.

| Port | Where | |
|---|---|---|
| USB | the **right USB-C** port | `/dev/ttyACM*` on Linux, a COM port on Windows; any baud rate |
| UART | Grove: **yellow = TX, white = RX**, black = GND. With E E also the top connector: **pin 12 = TX, 14 = RX, 4 = GND** | **3.3 V** on Grove, `/dev/serial0`. Not inverted |

- **USB works only with the switch on the board's left side at "slave" (left/up).** The board's USB-A, left USB-C and Ethernet are off then: that is how
  the board is wired. At "host" everything else works, the UART too, and the page says "no computer".
- **Going out:** a channel frame for each packet (at 500 a second 115200 baud is too slow). While receiving also link statistics, five a second, with quality 0 when there is no
  link; channel 15 is the quality and 16 the level, as ExpressLRS's receivers have it (not when the radio sends 16 channels). **Without a link no channel frames come out**: that is what a flight
  controller's failsafe waits for. The first frame waits until each switch has been heard once (at 100 and 333 Hz
  up to eight packets: a radio with 8 channels does not say that there are no more).
- **8, 12 or 16 channels** (100 and 333 Hz): only the radio's sync packets say whether there are 16. **Change the number with the motors off.** What does not fit is held
  back until two of them have said so: at once, or some seconds later when packets are lost. (On a weak link that can happen from 8 to 12, too.) Not everything
  shows before that. From 12 to 16: channels 9 to 12 are on the sticks. From 16 to 12, 16 to 8 or 8 to 16: channels from the sixth on can be another's.
- **AUX1 is on or off**, with 16 channels too: every packet says which.
- **USB with nobody reading:** nothing is kept while no computer is connected. When one is, but no program reads the port, some 20 frames wait in the USB
  controller: a program that opens the port later should throw away what comes in the first 0.1 s.
- **Coming in** (TRANSMIT, with O at USB or UART): channel frames, at least three a second. It begins to send when AUX1 is low, and says "disarmed" in all packets of the first 0.1 s in any case. When none comes for half a
  second it stops sending; it begins again by itself once they are back **and AUX1 has been low**. The same if AUX1 goes high while the chip still starts.
  The port they come from does not get the channels back: an echo would keep them alive.
- While receiving, what comes in is only used when it answers the radio.
- **The top connector's UART pins are only connected while its 5 V output is on** (that is how the board is wired), and that is off after each start of the board. E, pressed twice,
  has the app switch it on: while the app runs and the UART is on, and off again after that, unless it was on before. The bottom line says TOP while it is on, and "no TOP" if it did not go on. Then there are 5 V on pin 6: connect nothing there that has power of
  its own, such as a USB adapter's VCC. The level of its signals has not been measured. It is the same UART as Grove's: use one of the two.
- The Grove port's 5 V is off, and this app leaves it so (Settings > ExtPort). Do not switch it on if what you connect has power of its own.
- The UART's bits were measured 1 to 2.5 % longer than they should be, which serial receivers allow for.
- If M5Stack's ADB is on, the USB port is taken, and this app does without.

## What was tried (one board, 2026-12-28)

| | |
|---|---|
| Channels into packets, and out of them, against ExpressLRS 3.6.4's own code, two phrases, "hybrid" and "wide" switches | 99630 of 99630 the same |
| The same at 100 and 333 Hz, 40 phrases: sent; and received with 8, 12 and 16 channels | 158880 and 360000, all the same but for AUX1 with 16 channels, which is on or off here |
| TRANSMIT from the app, keys pressed by a program, to a real ExpressLRS receiver | each key as it should be; longest gap 41 ms |
| RECEIVE from a radio in the same room, half a minute each | 50 Hz: 1106 of 1107 packets; 100: 1689 of 1689; 250: 5341 of 5349; 333: 6742 of 6744; 500: 10687 of 10691 |
| The radio changed from 500 to 100 Hz meanwhile | the channels are back after 3.3 s |
| USB serial port with a real computer, RECEIVE at 500 Hz | 372 channel frames a second (375 are sent), longest gap 12 ms |
| The app killed while armed and sending | the receiver said "disarmed" 60 ms later; off the air after 0.3 s, Wi-Fi back |
| USB serial port with a virtual computer on the board itself (usbip), transmitter off | channels arrive there, sticks from there are used; pulled out and plugged in again: goes on |
| The same port with the switch at "host" | comes and goes, Ethernet stays |
| Receive and transmit in turns, also in the middle of a start, transmitter off | each as told, no error |
| TRANSMIT at 100 and 333 Hz to a real ExpressLRS receiver | 64 of 75 jumps of a stick; the 11 others: 10 came before it had the link (once it took 5.3 s), 1 not cleared up. Armed four times at each, disarmed each time |
| Flight data: a computer in the place of a flight controller at the receiver's USB port | at all six rates each frame as it was said, 1 to 2.5 s old (medians) |
| Telemetry from a receiver in the same room | read at all six rates, the first 0.5 to 2.5 s after it began to send; the quality it reports: 99 to 100 % |
| RECEIVE from a real radio with Model Match on, at 100 and 250 Hz (2026-12-29) | the link comes by itself, "OTHER MODEL" with the right number, no stick handed on before A; then 2568 of 2569 packets; remembered after a restart; another model, with another rate, and back: right |
| TRANSMIT with a phrase whose chirps are mirrored (every second one), to a real ExpressLRS receiver, 20 s each at 50, 250 and 500 Hz (2026-12-29) | 60 of 60 jumps of a stick, quality 100 % |
| Its answers at 500 Hz, one in 8 packets, a minute each | in the same room 3654 of 3745; 90 of the 91 others were missed by a fault that is mended since, and are read from their recordings now. In another room, the receiver at the limit of what it hears (-82 to -116 dBm): 3553 of 3751 |
| RECEIVE going through the motions of an answer, transmitter off, on the board, up to 125 a second | all at their time; it does not hear from 0.35 ms before to 0.15 ms after one (0.25 when it looks at the temperature) |
| RECEIVE from a real radio on 3.x, AUX1 on and off by hand, some 5 s each time (2026-12-30; the build with 4.x in it, listening only) | 50 Hz: 6 times, 250 Hz: 10, 500 Hz: 7. Each "on" had its "off", none came by itself, and none is missing by the even time between them (4.1 to 5.6 s); they were not counted at the radio. Looked at in the program, not at a serial port. That a damaged packet neither arms nor disarms is only shown in `link_test`: none can be made to come |
| The same at 100 and 333 Hz, 8 channels, counted at the radio (2026-12-30) | 10 times on and off at each, every one came, none by itself; AUX2 too |
| The same with fpvNOW's decoder, 3.x (2026-12-30) | AUX1 on and off 20 times at 50 Hz, 10 at 150, 250 and 333, 11 at 500; at least 1.1 s between two changes, so none came by itself. As many as were made at the radio; at 500 Hz they were not counted for sure. AUX2 too. Found again after each change of the rate in 0.2 to 3.7 s |
| TRANSMIT on 4.x to the same receiver with fpvNOW's decoder, six rates, 1/8 power, disarmed (2026-12-30) | 266 of 266 jumps of a stick, 48 of 48 of AUX2, no wrong frame in 10819; 24 of 24 battery frames came back. Delay (medians, with the network in it), 50 to 500 Hz: 26, 15, 14, 9.0, 6.4 and 5.2 ms |
| TRANSMIT on 3.x to the same receiver, now with the official 3.6.4, with fpvNOW's decoder, six rates, 1/8 power, disarmed (2026-12-30) | 269 of 269 jumps of a stick, 48 of 48 of AUX2, no wrong frame in 10801; 24 of 24 battery frames came back. Delay (medians, with the network in it), 50 to 500 Hz: 22, 14, 13, 8.6, 6.3 and 5.0 ms |
| RECEIVE answering a real radio (2026-12-30; 1:4, and 1:2 for some 5 s after it connects; lowest power) | it shows signal strength and link quality at all six rates. 500 Hz, ten minutes: 223872 of 223995 packets read, 75551 answers, 9 left out, the chip at 50 °C at most. 333, 250 and 100 Hz, some 30 s each: 3 or 4 packets missed; 50 Hz, 25 s: 5. 150 Hz was only tried for 8 s, nearly all of it at 1:2: 25 missed, all in the first second |
| The same, with a made flight controller on a pseudo terminal in place of the USB port, and changes in the radio's menu | battery, GPS and flight mode show up on the radio; at 500 Hz another telemetry ratio, "Send VTx" and another model, and back: the connection came back each time |
| UART on the top connector to a computer (FT232R adapter; 2026-12-30), transmitter off | without the connector's 5 V nothing comes through, either way. With it, 200 of 200 lines each way at 115200, 400000, 420000 and 921600 baud. TRANSMIT at 50, 250 and 500 Hz with 250 CRSF frames a second from there: all sticks looked at were right, the timing frames came back whole; when the computer fell silent it stopped sending. The 5 V go off at the end, also when the radio program is killed |
| The whole way round on one computer (2026-12-30): 400 CRSF frames a second into the UART on the top connector, over the air at 1/8 power, disarmed, to a real receiver (RadioMaster XR2) in the same room, and back by a small board that passes its serial port on over USB (in the delays, too); some 7 s at each of the six rates | 264 of 264 jumps of a stick and 48 of 48 of AUX2, no wrong frame in 10843, quality 99 to 100 %. Delay (medians, a source that does not follow the timing frames), 50 to 500 Hz: 28, 17, 13, 7.7, 6.4 and 4.9 ms. Battery frames given to the receiver came back at the UART in 0.4 to 2.4 s. When the computer fell silent the receiver's channels stopped 0.5 s later |
| **ExpressLRS 4.1.0**, TRANSMIT to a real receiver (RadioMaster XR2, official build) in the same room, 1/8 power, disarmed (2026-12-30); some 7 s at each of the six rates. The sticks came to the board over the network | 261 of 261 jumps of a stick and 48 of 48 of AUX2, no wrong frame in 10818. Quality 94 to 100 %, but for one moment with 58 % at 50 Hz. Delay (medians, with the network in it), 50 to 500 Hz: 24, 16, 15, 8.7, 6.7 and 5.3 ms. Battery frames given to the receiver came back in 0.4 to 1.3 s, 24 of 24. Armed and disarmed 20 times each at 50, 250 and 500 Hz with nothing at the receiver, three times by stopping while armed: 120 of 120 came, after 27, 10 and 6 ms, and none by itself in 11758 frames. RECEIVE on 4.x: made signals only |
| The Wi-Fi chip without a driver of ours (2026-12-30), on the board, transmitter off, beside the driver used before | a gigabyte of samples in 100 s with every core and the SD card busy: no gap. RECEIVE searches after 2.0 s (driver: 3.9), and the Wi-Fi is back 1.3 s after the end (3.1). 500 Hz, 11 s: 5701 of 5782 slots filled, 5593 with the newest sticks (5704 of 5837, 5567). **CPU** while receiving: 41 % of one of the four cores (48 %), the whole board 45 % (64 %); when read by hand, without DMA, 88 % and 93 %. Killed 25 times in the middle of a read: it started again each time, and the Wi-Fi came back. Now and then the start takes 2.7 s longer: the kernel's Wi-Fi driver seems to wait for an answer while it is unloaded. |
| The same over the air on 3.x (2026-12-30), nothing armed | TRANSMIT to a real receiver (RadioMaster XR2), 1/8 power, some 7 s at each of the six rates: 263 of 263 jumps of a stick, 48 of 48 of AUX2, no wrong frame in 10667, 24 of 24 battery frames came back; quality 96 to 100 %, but for one moment with 79 % at 333 Hz. Delay (medians, with the network in it), 50 to 500 Hz: 23, 14, 13, 7.9, 6.9 and 4.9 ms. RECEIVE from a real radio, AUX1 by hand: 8 times on and off at 50 Hz, 10 at 250 and 500; the count at the radio was not sure, and none is missing by the even time between them. Answering it at 500 Hz, 1:16, lowest power, two minutes: 53667 of 53680 packets read, 6133 answers, 1 left out, the link never lost, and the radio showed steady telemetry |
| `ctest` | the decoder on made signals, a receiver that answers, the whole receiver on made signals, packets, ports, keys; and what must never be sent (armed after a silence, right after a start or after "disarmed" while the board is held up; old packets, damaged tones, anything after a stop), on a chip that is only memory |

**Not tried yet:** 4.x from a real radio (RECEIVE); RECEIVE's answers at more than the lowest power, over a distance, for longer than ten minutes, or with a real flight controller; TRANSMIT to a real receiver that is set to a model; RECEIVE from a radio with 12 or 16 channels; sticks from a real computer over USB; the UART with a flight controller or a
radio; timing frames with a real EdgeTX radio; range, long runs.

## Building

```sh
cmake -B build && cmake --build build -j && ctest --test-dir build      # any Linux: needs fftw3f
```

For the board, cross-built (an arm64 compiler, and a sysroot or multiarch with fftw3f):

```sh
cmake -B build-arm64 -DCMAKE_TOOLCHAIN_FILE=your-arm64.cmake && cmake --build build-arm64 -j
packaging/package.sh build-arm64 out && rsync -a --delete out/ pi@BOARD:elrs-pocket/ && ssh pi@BOARD sudo elrs-pocket/install.sh
```

Nothing in it is made for one kernel: the Wi-Fi's SD controller is given to `elrs-radio` by the kernel's own `uio_pdrv_genirq`, and `chip/cyw43_host.cpp` drives it, and
loads the Wi-Fi firmware that is installed. (It was tried with 6.18.39+rpt-rpi-v8 only.) **That firmware has to be version 7.95.75**, as Raspberry Pi OS has it: with another one the app says so, and the Wi-Fi
comes back. Samples are read by the SoC's DMA, on channel 14, into memory Linux does not use; that needs `/dev/mem`. Without it they are read by hand, which takes 88 % of a core. How the chip
is made to do this: [waybeam-sdr's cypress/](https://github.com/snokvist/waybeam-sdr/tree/main/cypress), which still has that driver.

## How it is made

```
elrs-pocket (the launcher's user)  --lines-->  elrs-radio.sh (root)  ->  elrs-radio  ->  the Wi-Fi chip
 src/app: screen, keys, settings                packaging: Wi-Fi off      src/radio        chip/
                                                and on, USB port               \->  USB and UART, CRSF
```

`elrs-radio` can do without the app: `src/radio/main.cpp` lists what it takes and says.

GPL-2.0-only. What is from elsewhere: [third_party/README.md](third_party/README.md).
