# Measurements

One Cardputer Zero was used for all of it, with receivers in the same building. [Back to the README](../README.md)

**Until 2026-12-30 the Wi-Fi chip was run by a changed copy of the kernel's driver, and now by a loader of its own.** The decoder, the packets and the programs on the chip are the same. All of this was measured with
that driver, but for the rows of the table from "The Wi-Fi chip without a driver of ours" on (`ctest` needs no chip).

**Power, estimated:** -18 dBm at 2/8, -6 dBm at 8/8.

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

## What was tried

| (2026-12-28) | |
|---|---|
| Channels into packets, and out of them, against ExpressLRS 3.6.4's own code, two phrases, "hybrid" and "wide" switches (2026-12-28) | 99630 of 99630 the same |
| The same at 100 and 333 Hz, 40 phrases: sent; and received with 8, 12 and 16 channels (2026-12-28) | 158880 and 360000, all the same but for AUX1 with 16 channels, which is on or off here |
| TRANSMIT from the app, keys pressed by a program, to a real ExpressLRS receiver (2026-12-28) | each key as it should be; longest gap 41 ms |
| RECEIVE from a radio in the same room, half a minute each (2026-12-28) | 50 Hz: 1106 of 1107 packets; 100: 1689 of 1689; 250: 5341 of 5349; 333: 6742 of 6744; 500: 10687 of 10691 |
| The radio changed from 500 to 100 Hz meanwhile (2026-12-28) | the channels are back after 3.3 s |
| USB serial port with a real computer, RECEIVE at 500 Hz (2026-12-28) | 372 channel frames a second (375 are sent), longest gap 12 ms |
| The app killed while armed and sending (2026-12-28) | the receiver said "disarmed" 60 ms later; off the air after 0.3 s, Wi-Fi back |
| USB serial port with a virtual computer on the board itself (usbip), transmitter off (2026-12-28) | channels arrive there, sticks from there are used; pulled out and plugged in again: goes on |
| The same port with the switch at "host" (2026-12-28) | comes and goes, Ethernet stays |
| Receive and transmit in turns, also in the middle of a start, transmitter off (2026-12-28) | each as told, no error |
| TRANSMIT at 100 and 333 Hz to a real ExpressLRS receiver (2026-12-28) | 64 of 75 jumps of a stick; the 11 others: 10 came before it had the link (once it took 5.3 s), 1 not cleared up. Armed four times at each, disarmed each time |
| Flight data: a computer in the place of a flight controller at the receiver's USB port (2026-12-28) | at all six rates each frame as it was said, 1 to 2.5 s old (medians) |
| Telemetry from a receiver in the same room (2026-12-28) | read at all six rates, the first 0.5 to 2.5 s after it began to send; the quality it reports: 99 to 100 % |
| RECEIVE from a real radio with Model Match on, at 100 and 250 Hz (2026-12-29) | the link comes by itself, "OTHER MODEL" with the right number, no stick handed on before A; then 2568 of 2569 packets; remembered after a restart; another model, with another rate, and back: right |
| TRANSMIT with a phrase whose chirps are mirrored (every second one), to a real ExpressLRS receiver, 20 s each at 50, 250 and 500 Hz (2026-12-29) | 60 of 60 jumps of a stick, quality 100 % |
| Its answers at 500 Hz, one in 8 packets, a minute each (2026-12-29) | in the same room 3654 of 3745; 90 of the 91 others were missed by a fault that is mended since, and are read from their recordings now. In another room, the receiver at the limit of what it hears (-82 to -116 dBm): 3553 of 3751 |
| RECEIVE going through the motions of an answer, transmitter off, on the board, up to 125 a second (2026-12-29) | all at their time; it does not hear from 0.35 ms before to 0.15 ms after one (0.25 when it looks at the temperature) |
| RECEIVE from a real radio on 3.x, AUX1 on and off by hand, some 5 s each time (2026-12-30; the build with 4.x in it, listening only) | 50 Hz: 6 times, 250 Hz: 10, 500 Hz: 7. Each "on" had its "off", none came by itself, and none is missing by the even time between them (4.1 to 5.6 s); they were not counted at the radio. Looked at in the program, not at a serial port. That a damaged packet neither arms nor disarms is only shown in `link_test`: none can be made to come |
| The same at 100 and 333 Hz, 8 channels, counted at the radio (2026-12-30) | 10 times on and off at each, every one came, none by itself; AUX2 too |
| The same with fpvNOW's decoder, 3.x (2026-12-30) | AUX1 on and off 20 times at 50 Hz, 10 at 150, 250 and 333, 11 at 500; at least 1.1 s between two changes, so none came by itself. As many as were made at the radio; at 500 Hz they were not counted for sure. AUX2 too. Found again after each change of the rate in 0.2 to 3.7 s |
| TRANSMIT on 4.x to the same receiver with fpvNOW's decoder, six rates, 1/8 power, disarmed (2026-12-30) | 266 of 266 jumps of a stick, 48 of 48 of AUX2, no wrong frame in 10819; 24 of 24 battery frames came back. Delay (medians, with the network in it), 50 to 500 Hz: 26, 15, 14, 9.0, 6.4 and 5.2 ms |
| TRANSMIT on 3.x to the same receiver, now with the official 3.6.4, with fpvNOW's decoder, six rates, 1/8 power, disarmed (2026-12-30) | 269 of 269 jumps of a stick, 48 of 48 of AUX2, no wrong frame in 10801; 24 of 24 battery frames came back. Delay (medians, with the network in it), 50 to 500 Hz: 22, 14, 13, 8.6, 6.3 and 5.0 ms |
| RECEIVE answering a real radio (2026-12-30; 1:4, and 1:2 for some 5 s after it connects; lowest power) | it shows signal strength and link quality at all six rates. 500 Hz, ten minutes: 223872 of 223995 packets read, 75551 answers, 9 left out, the chip at 50 °C at most. 333, 250 and 100 Hz, some 30 s each: 3 or 4 packets missed; 50 Hz, 25 s: 5. 150 Hz was only tried for 8 s, nearly all of it at 1:2: 25 missed, all in the first second |
| The same, with a made flight controller on a pseudo terminal in place of the USB port, and changes in the radio's menu (2026-12-30) | battery, GPS and flight mode show up on the radio; at 500 Hz another telemetry ratio, "Send VTx" and another model, and back: the connection came back each time |
| UART on the top connector to a computer (FT232R adapter; 2026-12-30), transmitter off | without the connector's 5 V nothing comes through, either way. With it, 200 of 200 lines each way at 115200, 400000, 420000 and 921600 baud. TRANSMIT at 50, 250 and 500 Hz with 250 CRSF frames a second from there: all sticks looked at were right, the timing frames came back whole; when the computer fell silent it stopped sending. The 5 V go off at the end, also when the radio program is killed |
| The whole way round on one computer (2026-12-30): 400 CRSF frames a second into the UART on the top connector, over the air at 1/8 power, disarmed, to a real receiver (RadioMaster XR2) in the same room, and back by a small board that passes its serial port on over USB (in the delays, too); some 7 s at each of the six rates | 264 of 264 jumps of a stick and 48 of 48 of AUX2, no wrong frame in 10843, quality 99 to 100 %. Delay (medians, a source that does not follow the timing frames), 50 to 500 Hz: 28, 17, 13, 7.7, 6.4 and 4.9 ms. Battery frames given to the receiver came back at the UART in 0.4 to 2.4 s. When the computer fell silent the receiver's channels stopped 0.5 s later |
| **ExpressLRS 4.1.0**, TRANSMIT to a real receiver (RadioMaster XR2, official build) in the same room, 1/8 power, disarmed (2026-12-30); some 7 s at each of the six rates. The sticks came to the board over the network | 261 of 261 jumps of a stick and 48 of 48 of AUX2, no wrong frame in 10818. Quality 94 to 100 %, but for one moment with 58 % at 50 Hz. Delay (medians, with the network in it), 50 to 500 Hz: 24, 16, 15, 8.7, 6.7 and 5.3 ms. Battery frames given to the receiver came back in 0.4 to 1.3 s, 24 of 24. Armed and disarmed 20 times each at 50, 250 and 500 Hz with nothing at the receiver, three times by stopping while armed: 120 of 120 came, after 27, 10 and 6 ms, and none by itself in 11758 frames. (RECEIVE on 4.x: see further down.) |
| The radio program started by systemd (0.1.0) in place of sudo, still with the driver used before, on the board, transmitter off (2026-12-30) | RECEIVE searches 3.9 s after the app asks for it, 9 s when it was left just before. The app killed while it sends: the radio program ends after 0.5 s, Wi-Fi and USB port back 3 s later. The service stopped while it sends or starts: the same, in 3.5 and 5.4 s. 500 Hz, 11 s: 5657 to 5659 of some 5786 slots filled, 5521 to 5546 with the newest sticks; with sudo 5657, and 5546 to 5549. A user outside `plugdev` is refused. |
| The Wi-Fi chip without a driver of ours (2026-12-30), on the board, transmitter off, beside the driver used before | a gigabyte of samples in 100 s with every core and the SD card busy: no gap. RECEIVE searches after 2.0 s (driver: 3.9), and the Wi-Fi is back 1.3 s after the end (3.1). 500 Hz, 11 s: 5701 of 5782 slots filled, 5593 with the newest sticks (5704 of 5837, 5567). **CPU** while receiving: 41 % of one of the four cores (48 %), the whole board 45 % (64 %); when read by hand, without DMA, 88 % and 93 %. Killed 25 times in the middle of a read: it started again each time, and the Wi-Fi came back. Now and then the start takes 2.7 s longer: the kernel's Wi-Fi driver seems to wait for an answer while it is unloaded. |
| The same over the air on 3.x (2026-12-30), nothing armed | TRANSMIT to a real receiver (RadioMaster XR2), 1/8 power, some 7 s at each of the six rates: 263 of 263 jumps of a stick, 48 of 48 of AUX2, no wrong frame in 10667, 24 of 24 battery frames came back; quality 96 to 100 %, but for one moment with 79 % at 333 Hz. Delay (medians, with the network in it), 50 to 500 Hz: 23, 14, 13, 7.9, 6.9 and 4.9 ms. RECEIVE from a real radio, AUX1 by hand: 8 times on and off at 50 Hz, 10 at 250 and 500; the count at the radio was not sure, and none is missing by the even time between them. Answering it at 500 Hz, 1:16, lowest power, two minutes: 53667 of 53680 packets read, 6133 answers, 1 left out, the link never lost, and the radio showed steady telemetry |
| **ExpressLRS 4.1.0**, RECEIVE from a real transmitter module, listening only (the installed 0.1.0, with the loader; 2026-12-30). The module: a RadioMaster XR2 with the official transmitter build ("RX as TX"), 13 dBm, in the same room; a computer in place of the handset moved its sticks and switches and compared; some 9 s at each of the six rates | 174 of 174 jumps of the sticks, 48 of 48 of AUX1, 42 of 42 of AUX2, nothing wrong in 1630 lines, AUX1 never by itself; quality 100 %. Delay to the computer (medians, with the network and up to 35 ms between two lines in it), 50 to 500 Hz: 28, 49, 48, 24, 27 and 26 ms. Found again some 6 s after each change of the rate |
| The same, answering at the lowest power (2026-12-30): 1:128 at 500 Hz and 1:64 at 250; 1:8 at 500, 333 and 150; 1:2 at 100 and 50; 7 to 8 s each | 166 of 166 jumps of the sticks, 49 of 49 of AUX1, 39 of 39 of AUX2, nothing wrong. The module shows the connection each time, at 1:8 and 1:2 with 100 % for both ways; at 1:128 and 1:64 with 40 and 75 % for the way back: it counts over 100 answers, and that many had not come yet |
| The same, its other settings (2026-12-30) | "Hybrid" switches at 250 Hz, listening only: 34 of 34 changes. Armed by another switch than AUX1, at 333 Hz, read from a pseudo terminal in place of the serial port: 16 of 16 right. 12 and 16 channels at 333 Hz: refused, with the message, 8 s after the start. Model Match at 250 Hz, answering: no channel and no answer until the model was accepted, and none after it was taken back; with it off all came |
| The same, answering at 500 Hz, 1:16, lowest power, for five minutes, AUX1 changed every 1.3 s (2026-12-30) | 137227 of 137238 packets read, 9415 answers in that time, 1 left out before it, the link never lost; 938 of 938 jumps of the sticks, 236 of 236 of AUX1, 234 of 234 of AUX2, nothing wrong in 8363 lines, AUX1 never by itself. The module: 100 % for both ways at the end |
| **ExpressLRS 4.1.0**, TRANSMIT with the loader to the same XR2 with the official receiver build, 1/8 power, disarmed (2026-12-30); some 7 s at each of the six rates | 265 of 265 jumps of a stick, 48 of 48 of AUX2, no wrong frame in 10742, quality 94 to 100 % once the link had stood for two seconds; 24 of 24 battery frames came back, in 0.4 to 1.5 s. Delay (medians, with the network in it), 50 to 500 Hz: 24, 17, 12, 8.5, 6.4 and 5.2 ms. When the computer fell silent the receiver's channels stopped 0.5 s later |
| `ctest` | the decoder on made signals, a receiver that answers, the whole receiver on made signals, packets, ports, keys; and what must never be sent (armed after a silence, right after a start or after "disarmed" while the board is held up; old packets, damaged tones, anything after a stop), on a chip that is only memory |

**Not tried yet with the loader:** TRANSMIT armed, on 3.x or 4.x; on 3.x, RECEIVE from a real radio at 100, 150 and 333 Hz, and answers at other rates than 500 Hz or for longer than two minutes; the serial ports with something connected.

**Not tried yet at all:** a whole radio with 4.x (RECEIVE: only a transmitter module with a computer for its handset); RECEIVE's answers at more than the lowest power, over a distance, for longer than ten minutes, or with a real flight controller; TRANSMIT to a real receiver that is set to a model; RECEIVE from a radio with 12 or 16 channels, on 3.x, and on 4.x at 100 Hz (it should refuse them, as at 333 Hz); on 4.x, a flight controller's telemetry in RECEIVE's answers; sticks from a real computer over USB; the UART with a flight controller or a
radio; timing frames with a real EdgeTX radio; range, long runs.
