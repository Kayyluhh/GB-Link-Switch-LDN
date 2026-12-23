# M5Stack StickS3

The bridge firmware for the [M5Stack StickS3](https://docs.m5stack.com/en/core/StickS3)
(SKU K150), wired to a GB-Link through its Grove port, with the link's state on the screen.

Runs on a real StickS3: the screen works, and so does the link with the web page carrying a
GB-Link's traffic over USB. **The Grove port's wires have not been tried yet.** The pins come
from M5Stack's schematic and the screen and power settings from M5Stack's own drivers.

![The status screens: radio ready, the details page, keys needed, searching, room found, a trade, a room open, a multi battle, no GB-Link](../../../images/sticks3-screens.png)

## Wiring

| StickS3 Grove port | Wire (M5Stack cable) | GB-Link |
| --- | --- | --- |
| G9 | yellow | GP9 |
| G10 | white | GP8 |
| GND | black | GND |
| 5V | red | **not connected** |

Power the GB-Link from its own USB. The StickS3 runs from its battery or its own USB. The
firmware also turns the Grove port's 5 V output off, but leave the red wire out all the same:
with the output off, the pin is a power *input* to the StickS3.

The yellow and white wires may be the other way round: the firmware looks for the GB-Link's
output on both, and while it hears nothing it tries both ways, a few seconds each. The
details page says *(swapped)* when they are. This is tested against a model of a GB-Link, not
a real one yet.

### Other pins

Hold the front button for a second for the [menu](#menu). Its *GB-Link* row offers the Grove
port or two pins of the Hat connector: G1 to G8, G43 and G44, any two, except that G43 cannot be the one from GP8
(the chip prints on it as it starts). G43 to GP9 and G44 from GP8 is the pair to prefer. The
front button moves down, the side button changes; *Save, restart* keeps the choice.

![The menu: the Grove port, the Hat with G43 and G44, the Hat with G2 and G6](../../../images/sticks3-menu.png)

G1 to G4 are also where a GBA can be wired to the board itself (below). With the GB-Link on
any of them that is off.

## Installing

In the web page of this repository (not <https://switch.gblink.io>, whose ESP32-S3 firmware
has no StickS3 screen and expects the GB-Link on other pins):

    python3 -m http.server -d web 8000

1. Open <http://localhost:8000> in Chrome or Edge.
2. In step 1 pick *M5Stack StickS3* under *Firmware for*.
3. Connect the StickS3 over USB-C. Hold its power button until the green LED blinks, then
   let go: it is in download mode.
4. Press *Install firmware*. If the board does not answer afterwards, click its power button
   once to reset it.
5. Drop `prod.keys` on the page.

By hand, from the repository's root:

    esptool --chip esp32s3 write-flash 0x0 web/firmware/bridge/m5sticks3/bootloader.bin 0x8000 web/firmware/bridge/m5sticks3/partition-table.bin 0x10000 web/firmware/bridge/m5sticks3/ldn_bridge.bin

To build it, from `firmware/`: `tools/build.sh M5STICKS3`, then `tools/package_web.py --only M5STICKS3`.

### With bmorcelli's Launcher

[Launcher](https://github.com/bmorcelli/Launcher) keeps itself and several firmwares on one
StickS3. Install `web/firmware/bridge/m5sticks3/ldn_bridge.bin` with it, from its WebUI or an
SD card. The web page's *Install firmware* and the `esptool` command above replace Launcher
instead. In the emulator, the bootloader and partition layout of Launcher's StickS3 release
started this firmware from an app slot. It works that way on a real StickS3. Builds before
23 December 2026 crash as the web page connects (an interrupt watchdog reset, from USB
interrupts that Launcher leaves enabled).

- Every power-on or reset shows Launcher first; it then starts the bridge.
- Send `prod.keys` from the web page while the bridge is running, not Launcher. The keys go
  in the settings storage all of Launcher's firmwares share, so Launcher's *Format NVS*
  erases them, and any of those firmwares could read them.
- Leave the 5V wire out: when it starts, Launcher switches the Grove port's 5 V on to look
  for a keyboard. It also uses G9 and G10 for that, so for a moment it can pull G10 low while
  the GB-Link holds it high. A 1 kΩ resistor in the white wire limits the current, or connect
  the GB-Link once the bridge is running. On the Hat, Launcher holds G2, G7, G8 and G43 high.

## Buttons

| Button | |
| --- | --- |
| Front (KEY1) | the next page: status, details |
| Front, held for a second | the menu |
| Side (KEY2) | brightness: medium, bright, off, low |
| Side, held for a second | turns the picture around |
| Power | one click resets, two turn the StickS3 off (the power chip's doing) |

On battery the screen dims a minute after the last change; the next press only wakes it.
Brightness and orientation are remembered.

## Menu

*Rotate* turns the picture a quarter turn at a time, 1 to 4; 2 and 4 are upright. It applies
at once and is remembered. The rows below it choose the GB-Link's pins
([Other pins](#other-pins)), which takes a restart. Holding the front button, or a minute
without a press, closes the menu.

![Upright: radio ready, the details page, keys needed, GB-Link silent, room found, a trade, the menu](../../../images/sticks3-upright.png)

## After a crash

If the firmware crashed, the next start shows where for 30 seconds, or until a button is
pressed, and prints the same to USB once a second. The first line is the reason; the numbers
after it are code addresses, core 0's then core 1's, which `xtensa-esp32s3-elf-addr2line`
turns into source lines with the `ldn_bridge.elf` of the build named on the screen.

## Wired straight to a GBA

As on other boards, with no GB-Link the StickS3 can be the wireless adapter itself, on the
pins of its top connector: SC on G1, SI on G2, SO on G3, SD on G4 (see
[Wired to the GBA](../../README.md#wired-to-the-gba)). Until a GBA uses them the screen says
*no GB-Link*.

## Console

`LDN_INFO` adds a line `LDN_BOARD m5sticks3`. A second after start the board prints
`LDN_BOARD m5sticks3 power=1 screen=1`; a 0 means that the power chip did not take its
settings (its registers follow, after `pm1`) or the screen's bus could not be set up. The panel itself cannot report back.
