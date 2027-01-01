# Using it

The keys, and what the app shows, says and sends. [Back to the README](../README.md)

## Keys

The board has no Wi-Fi while the app runs; it comes back some 3 s after. The first time, the app asks for the binding phrase.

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
| R | packets a second: 50, 100, 150, 250, 333, 500. (100 and 333 are ExpressLRS's "Full" rates: 8 channels with 10 bits, and AUX1 in every packet) |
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

<img alt="The RECEIVE page: OTHER MODEL, the radio is there, but for model 5" src="images/other-model.png" width="430">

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

## RECEIVE answers the radio

<img alt="The RECEIVE page while it answers: ANSWERING at the top" src="images/answering.png" width="430">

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

## When something is wrong

| The page says | |
|---|---|
| "the installed firmware is ..; this needs 7.95.75" | an update has changed the Wi-Fi's firmware. Look for a newer release of elrs-pocket. The Wi-Fi comes back when you leave |
| "The radio's service does not run" | restart the board. If that does not help, install the package again |
| "This user may not use the radio" | put the user in the group: `sudo adduser NAME plugdev`, then restart |
| "the Wi-Fi chip is in use by wsdr-pocket" | leave that app first |
| "the chip is too hot" | it stops at 85 °C by its own sensor. Let it cool down |
| "The Wi-Fi did not come back" | restart the board |

What the radio part says besides: `journalctl -u 'elrs-pocket@*'`. When RECEIVE ends it says there how often the Wi-Fi chip left samples out, which damages packets: it should be 0 times. With answers on, one of the two counts is only of the time since the last answer. Which version it is: `dpkg -s elrs-pocket`.
