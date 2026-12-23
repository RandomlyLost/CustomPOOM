# THE TRICK

ESP SDR has its own page: [TRICK_ESP_SDR.md](TRICK_ESP_SDR.md).

RADAR and WIFI MAP only receive and scan. They have no compass or GPS, so
directions are relative to you, and distances are estimates from signal
strength. Walls, bodies and transmit power can change a distance by a factor of
two or more.

## RADAR

1. Open RADAR and hold still for a second while the motion sensor settles.
2. Hold the POOM in front of you and turn around once, slowly (20 to 30
   seconds). Your body blocks signals from behind, so each signal peaks when you
   face its source.
3. Dots show devices whose direction is known: up is the way you face, further
   out is further away. The selected device is the larger, blinking one. Until
   its direction is known it is a dotted ring at its estimated distance.

| Button | Action |
| --- | --- |
| UP / DOWN | Next stronger / weaker device |
| LEFT / RIGHT | Switch between Wi-Fi and Bluetooth LE |
| A | Lock on the selected device; a locked access point updates about ten times a second |
| B | Unlock, or leave |

Lock on a device before turning for the best direction. "NO CLEAR DIRECTION"
means the signal did not change enough during the turn, which is common indoors
where signals bounce. Directions expire after 45 seconds. Bluetooth Classic
devices are not shown: the ESP32-C5 has no Bluetooth Classic radio.

## Seen-before alert

With an SD card in, RADAR remembers every address it hears. When one was already
heard on an earlier visit it beeps twice and shows SEEN BEFORE!. A visit is one
use of RADAR; reopening it within ten minutes continues the same visit.

- Phones and many other devices change their Bluetooth address every few
  minutes. RADAR marks these CHANGING ADDRESS and does not remember them.
- SEEN BEFORE lists what is remembered with the number of visits. A mutes a
  device (marked M), such as your own router, and RIGHT clears the list.
- Up to 4096 addresses are kept in `/trick/seen.bin`; then the oldest go first.

## WIFI MAP

1. Hold still for a moment, then walk with the POOM pointing where you walk.
2. The line is your path and the arrow is you. Spots where the selected access
   point was heard more strongly are drawn larger, and a circle marks its
   estimated position once you have walked past enough of it.
3. A saves the map to `/trick/map_001.csv` (then 002 and so on). Leaving saves
   unsaved walks of 5 points or more.

The path is counted steps of 0.7 m plus turns, so it drifts on long walks. An
access point is always placed within the area you walked: walk around it, not
only past one side.

UP / DOWN pick another access point.

## Tests

The direction, distance and address-memory logic has no hardware dependencies:
see `tests/host/test_trick_core.c` for the command that runs its tests.
