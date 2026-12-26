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

### LED signal meter

While RADAR is open, the nine LEDs show how strong the selected device's signal
is, so you can follow it without watching the screen: one red LED means barely
heard, then yellow, and all nine up to green mean you are right next to it. They
go dark when the signal is lost. Lock on the device first: the meter then stays
on it, and reacts faster for access points.

### Seen-before alert

RADAR remembers the addresses it hears on the SD card, in `/trick/seen.bin`. When
it hears one that it also heard on an earlier visit, it shows SEEN BEFORE!, beeps
and flashes all nine LEDs blue for 2.5 seconds. Any button except B hides it
early. Each address alerts once per visit, and several at once share one alert.

A visit starts when you open RADAR. Reopening it within 10 minutes continues the
same visit, unless the POOM restarted. Without an SD card nothing is remembered.
Bluetooth devices that keep changing their address, such as phones, cannot be
recognised and show CHANGING ADDRESS.

## SEEN BEFORE

Lists the remembered addresses, the most recently heard first, with the number of
visits. Mute your own router and devices here, or they alert on every visit.

| Button | Action |
| --- | --- |
| UP / DOWN | Choose an address |
| A | Mute it (marked M), or unmute it |
| RIGHT | Forget all addresses, after a confirmation |
| B | Back |

The memory holds 4096 addresses. When it is full, the one not heard for longest
makes room, but muted ones stay.

## HEARTBEAT SENSOR

Uses Wi-Fi sensing (CSI). The POOM lies still and listens to Wi-Fi transmitters.
Someone who moves near the straight path between a transmitter and the POOM
changes how that signal arrives, also through ordinary walls.

- **One router**: tells that something moves, not where.
- **Two to four transmitters in different places, on one channel**: each path is a
  rough zone. The screen says NEAR and the name of the path that is disturbed
  clearly most, or ZONE UNCLEAR.

[Zone senders](../../zone-sender/README.md) are the best transmitters: any ESP32
board, such as an ESP-WROOM-32S, with the small program in `zone-sender/`.
Several ordinary networks also work if they share a channel and stand in
different places.

1. Open HEARTBEAT SENSOR and wait for the list. Zone senders are on top and
   already ticked. Tick others with A, up to four on one channel.
2. Press RIGHT. Put the POOM down where it can stay, and step away within 10
   seconds.
3. Keep still, away from the paths, for the 30 seconds in which it learns how
   quiet the room is.
4. The bars show how much each path is disturbed. The heart and the beep mean
   confirmed movement.

| Button | Action |
| --- | --- |
| UP / DOWN | Choose a network |
| A | Tick it; on the measuring screen, learn the quiet room again |
| RIGHT | Start |
| B | Back |

Picking up the POOM hides the result, and after 2 seconds it learns again,
because its own movement looks like everyone moving.

What it cannot do:

- It gives no position, distance, direction or number of people, and it does not
  measure heartbeats or breathing.
- Pets, fans and doors count as movement. Someone who keeps still is not noticed.
- Two people in two zones, or one person near the POOM where all paths meet,
  usually give ZONE UNCLEAR.
- NO DATA means that the network sends nothing that carries channel information.
  This is common for 2.4 GHz routers, whose beacons use an old rate. Try the 5
  GHz network or a zone sender.
- Do not rely on it for safety or rescue.

### LD2450 radar add-on

The last line of the list opens an optional screen for a **HLK-LD2450** 24 GHz
radar module, the only part here that measures positions: up to three moving
targets, up to 6 m away and 60 degrees to either side. It sends them over its own
Bluetooth, so nothing is wired to the POOM. It needs 5 V and a supply of at least
200 mA. The Qwiic port does not suit it: that is I2C, and the radar speaks serial.

Hold the powered radar next to the POOM until it is found, then press A. The POOM
remembers it. To change radars, open the screen with the old one switched off and
press RIGHT (FORGET).

| Button | Action |
| --- | --- |
| UP / DOWN | FLIP: swap left and right, if the radar is mounted upside down |
| RIGHT | HELD: the radar is fixed to the POOM, so blips are hidden while you move. FIXED: the radar stands still on its own |

Without a radar, A starts a demo with invented blips. It is marked DEMO and NOT
REAL the whole time.

## LED PAINT

Sets the nine LEDs one at a time, for finer control than SETTINGS > LED RGB (which
sets the whole strip to one colour).

The top row shows the nine LEDs: filled means on, an outline means off, and a line
marks the one you are editing. Below it are the chosen LED and its red, green and
blue (0 to 255).

| Button | Action |
| --- | --- |
| UP / DOWN | Move between the rows: LED, RED, GREEN, BLUE |
| LEFT / RIGHT | On the LED row, choose which LED; on a colour row, change that value |
| A | Turn the chosen LED on or off |
| B | Save and go back |

Setting a colour turns that LED on. The pattern is saved and comes back the next
time you open LED PAINT. The rest of the time the menu runs its own colour cycle on
the LEDs, so the pattern shows while this screen is open and not after you leave.
The colours are shown at half brightness.

## FLASHLIGHT

Lights the first six LEDs (1 to 6) white as a torch. LEDs 7 to 9 stay off.

| Button | Action |
| --- | --- |
| UP / DOWN | Brightness up or down, in steps of 10% |
| B | Back |

The brightness is saved and comes back next time. Like LED PAINT, the light shows
while this screen is open; the menu's own LED colour cycle takes over after you
leave.

## NIGHTLIGHT

The same as FLASHLIGHT, with the same buttons, but LEDs 1 to 6 are red. It keeps
its own brightness, so changing one light does not change the other.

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
