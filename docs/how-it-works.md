# How it works

[Back to the README](../README.md)

```
elrs-pocket (the launcher's user)  --lines-->  elrs-radio.sh (root)  ->  elrs-radio  ->  the Wi-Fi chip
 src/app: screen, keys, settings    a socket    packaging: Wi-Fi off      src/radio        chip/
                                                and on, USB port               \->  USB and UART, CRSF
```

- **The app** has no rights of its own. It connects to `/run/elrs-pocket.sock`; systemd then starts `elrs-radio.sh` as root (`elrs-pocket.socket`, `elrs-pocket@.service`). Whoever is in the
  group `plugdev` may connect. When the app is left, or killed, the connection ends, and with it the radio.
- **The script** switches the chip from Wi-Fi to radio, makes the serial port on USB, runs `elrs-radio`, and puts everything back, however that ended. Should `elrs-radio` hang when the service is stopped, it is killed after 10 s: the chip then ends a transmission by itself.
- **`elrs-radio`** can do without the app: `src/radio/main.cpp` lists what it takes and says.

## The chip

The Wi-Fi chip is an Infineon CYW43439, with an ARM core and a small processor for its radio, the PSM. ExpressLRS on 2.4 GHz is LoRa, 812 kHz wide, which no Wi-Fi chip knows. But the chip can hand
out what its receiver hears before it becomes Wi-Fi, and send what stands in its sample memory.

- `sdr-up.sh` takes the chip's SD controller from the kernel's Wi-Fi driver, and gives it to programs by the kernel's own `uio_pdrv_genirq`. `sdr-down.sh` gives it back.
- `chip/cyw43_host.cpp` drives that controller. It starts the chip with a copy of the installed firmware that has one word changed, so that it runs at 164 MHz in place of 82.
- The samples come by the SoC's DMA, on its channel 14, into memory that Linux does not use: were the program killed in the middle, nothing of Linux's is written over. Without that they are read by hand, which takes 88 % of a core in place of 41.
- **Receiving:** a program on the chip brings the radio's 20 million samples a second down to 5 million around the channel. `elrs-radio` reads them, 10 MB/s, and finds the LoRa symbols with FFTs. The hops are made on the chip, at a given sample.
- **Sending:** the chip holds the tones a LoRa packet is made of, and a list of packets with their times. A program for the PSM plays them. The chip's own watchdog and that program end a packet that does not end by itself, and nothing is sent when no new packets come.
- Following a link, and the packets, are fpvNOW's (`third_party/fpvnow/`) and `src/radio/packet.cpp`. ExpressLRS's own source was read for them, and used to check them against. None of it is in here.

What the registers do, and how all this was found: [waybeam-sdr's `cypress/`](https://github.com/snokvist/waybeam-sdr/tree/main/cypress), and [cyw43-fun](https://github.com/MakerClassCZ/cyw43-fun) before it.
