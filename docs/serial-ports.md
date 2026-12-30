# The serial ports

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

[Back to the README](../README.md)
