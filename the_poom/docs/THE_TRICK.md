# THE TRICK

ESP SDR has its own page: [TRICK_ESP_SDR.md](TRICK_ESP_SDR.md).

RADAR and WIFI MAP only receive and scan. The POOM has no compass or GPS, so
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

## HEARTBEAT SENSOR

A sweep screen like the heartbeat sensor in games: a pulse runs outwards, blips
show where people move, and a beep gets higher as the nearest one gets closer.

The POOM's own radio cannot locate people, so this needs a **HLK-LD2450** 24 GHz
radar module. It reports up to three moving targets, up to 6 m away and 60
degrees to either side. It sends them over its own Bluetooth, so nothing is wired to
the POOM. The module only needs 5 V power on its 5V and GND pins. Its supply
should manage at least 200 mA. The POOM's Qwiic
port does not suit it: that is I2C, and the radar speaks serial.

1. Power the radar and open HEARTBEAT SENSOR.
2. Hold the radar next to the POOM until it is found, then press A. The POOM
   remembers it and reconnects by itself from then on. To change radars, open
   HEARTBEAT SENSOR with the old one switched off and press RIGHT (FORGET).
3. Point the side with the antennas where you want to look.

| Button | Action |
| --- | --- |
| UP / DOWN | FLIP: swap left and right, if the radar is mounted upside down |
| RIGHT | HELD: the radar is fixed to the POOM, so blips are hidden while you move. FIXED: the radar stands still on its own |

What it cannot do:

- It detects movement, not heartbeats. Pets, fans and curtains also show up, and
  someone who keeps still fades out.
- It is made to be mounted firmly. In the hand, stop and hold still to scan.
- Walls and metal weaken or block it. Do not rely on it for safety or rescue.

Without a radar, A starts a demo with invented blips. It is marked DEMO and NOT
REAL the whole time.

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

The direction, distance, address-memory and radar-decoding logic has no hardware
dependencies: see `tests/host/test_trick_core.c` and `test_trick_ld2450.c` for
the commands that run the tests.

## Switched off: seen-before alert

A RADAR alert for addresses heard on an earlier visit, and a SEEN BEFORE list to
manage them, are in the source but not in the firmware. RADAR stores no
addresses. To bring both back, set `TRICK_SEEN_ENABLED` to 1 in
`applications/poom_app_pack/include/trick_seen.h` and rebuild.
