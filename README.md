# TV remote

A universal remote for the M5Stack CoreS3 that finds the TV first. It listens over Bluetooth and Wi-Fi for smart TVs nearby, lists them, and sends the right codes for the one you pick, so there's no code search.

![The remote controlling an LG](docs/screen.png)

## Hardware

- M5Stack CoreS3.
- M5Stack IR Unit on Port A. Its LED is on GPIO 2 and its receiver on GPIO 1.

Point the IR Unit at the TV. Like any remote, it needs a clear line to the TV.

## Using it

The screen lists the TVs found nearby, with how each was found and its signal strength. A TV not heard for a minute drops off. Tap a TV to control it; if you haven't tapped one, the buttons control the loudest.

The buttons are Power, Input, Back, Select, Vol -, Vol +, Mute and Captions. Power, Mute and Captions toggle, and Input steps to the next input, as on the TV's own remote. A button with no code for that make is greyed out.

If the IR Unit isn't plugged in, every button greys out and the screen says "Plug the IR Unit into Port A". It checks once a second, so plugging it in brings the buttons back.

## How it finds TVs

- **Bluetooth names.** Many smart TVs advertise a name such as "[LG] webOS TV" or "Samsung Q60 TV". A name counts when it has the word TV (or a TV platform name such as webOS, BRAVIA or VIDAA) and a make the app has codes for.
- **LG's Bluetooth company ID.** LG TVs often advertise with no name but with LG's company ID. LG uses that ID on other products too, so these rows show "LG" rather than "LG TV".
- **Wi-Fi Direct.** TVs that support screen mirroring broadcast a network such as "DIRECT-xx-[LG] webOS TV", which a plain Wi-Fi scan sees without joining anything.

A TV with neither Bluetooth nor Wi-Fi isn't found, so this remote can't control it.

## The codes

`firmware/src/remote_codes.h` holds codes for 81 makes, from [Flipper-IRDB](https://github.com/Lucaslhm/Flipper-IRDB)'s TV remote files. `tools/remote_codes.py` groups each make's remotes by the protocol and address of their power code, keeps up to 3 groups per make, and takes the most common code for each button. 107 remotes result. Not every remote has every button: Captions in particular is only in 30 of them.

To rebuild the file from Flipper-IRDB, pinned to the commit it was built from:

```bash
sh tools/build_codes.sh
```

Codes are sent with [IRremote](https://github.com/Arduino-IRremote/Arduino-IRremote).

## Checking it

Over USB serial:

- `shot` sends the screen (`python3 tools/screenshot.py /dev/cu.usbmodem101 out.png`);
- `tap X Y` touches it;
- `heard` lists the TVs found;
- `ir` says whether the IR Unit is plugged in;
- `check` sends every code, or `check <make>` one make's, printing what the IR Unit's own receiver decoded.

## Build

```bash
cd firmware
pio run -t upload
```

## Credits

- Codes: [Flipper-IRDB](https://github.com/Lucaslhm/Flipper-IRDB) (CC0).
- Libraries: [M5Unified](https://github.com/m5stack/M5Unified), [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino), [IRremote](https://github.com/Arduino-IRremote/Arduino-IRremote).

## Licence

MIT. See [LICENSE](LICENSE). The codes in `firmware/src/remote_codes.h` come from Flipper-IRDB, which is CC0.
