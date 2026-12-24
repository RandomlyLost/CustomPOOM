# Zone sender

Turns a cheap ESP32 board (such as an ESP-WROOM-32S on a development board) into
a transmitter for **THE TRICK > HEARTBEAT SENSOR** on the POOM. The POOM then
notices movement near the straight path between the board and itself. With two to
four boards, the path that is disturbed most is a rough zone.

## Set up

1. In `src/main.cpp`, give each board its own `ZONE_NAME`, for example KITCHEN and
   HALL. Leave `ZONE_CHANNEL` the same on all of them.
2. Connect the board and upload with PlatformIO: `pio run -t upload` in this
   folder. The serial monitor (115200) should show `sent` going up and `failed`
   at or near 0.
3. Power the boards from any USB charger. No computer is needed after that.

With the Arduino IDE, paste `src/main.cpp` into a sketch for "ESP32 Dev Module".

## Where to put them

- Put the POOM in the middle and the boards around it, 3 to 6 m away, about chest
  height, away from metal. Zones are the lines from the POOM to each board.
- Spread the boards out. Two boards in the same direction are one zone.
- Nothing may move by itself near the lines: fans, curtains, pets.
- One board can only tell that something moves. Use two or more for zones.

A Raspberry Pi Pico W is not supported here.

## What it sends

A network called `ZONE-<name>` with a random password, which nobody can join, and
20 tiny frames a second. It does not listen to or store anything.
