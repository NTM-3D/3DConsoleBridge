# NTM-3D capture firmware 1.0-rc1

Firmware for capture cards with the MacroSilicon MS2130 or MS2130S chip. It passes HDMI 1.4 frame-packed 3D
(PS3, Xbox 360, 3D Blu-ray) to the PC, with the 3D EDID built in.

| Card | USB ID | File |
|---|---|---|
| MS2130 | `345f:2130` | `ntm3d-MS2130-1.0-rc1.bin` |
| MS2130S | `345f:2132` | `ntm3d-MS2130S-1.0-rc1.bin` |

The files are not interchangeable. Device Manager shows the USB ID under Details > Hardware Ids.

| Source | Size on the PC (YUY2, USB 3.0) |
|---|---|
| 1080p 3D, 23.976 or 24 Hz | 1920x2206: 1080 lines left eye, 45 lines band, 1080 lines right eye, 1 black line |
| 720p 3D, 59.94 or 60 Hz | 1280x1470: 720 lines, 30 lines band, 720 lines |

The normal sizes, such as 1920x1080, are still there for OBS and other programs.
Both chips can hold only 2048 lines of a picture, so 1080p 3D is stored in 2046 lines and enlarged again.
That softens it slightly from top to bottom.

## Flashing on Windows

Download the zip from [Releases](https://github.com/NTM-3D/3DConsoleBridge/releases): it has these files and the `tools` folder used below.

At your own risk. Connect only the card you are flashing, and close every program that uses it.
Open PowerShell in this folder. Keep the backup: it is the way back to the original firmware.

### MS2130

```powershell
.\tools\open-ms2130-flash.exe -r backup-MS2130.bin      # go on only if it says "valid image"
.\tools\open-ms2130-flash.exe ntm3d-MS2130-1.0-rc1.bin
```

### MS2130S with its original firmware

The flasher above can't reach that firmware on Windows. Use `ms213x_flash` 0.10 from
https://github.com/steve-m/ms213x_flash for the first time. It does **not** check which card it writes to, so make sure
that the card's USB ID is `345f:2132`.

```powershell
.\ms213x_flash.exe ntm3d-MS2130S-1.0-rc1.bin            # saves a backup first, then writes and verifies
```

### MS2130S that already runs this firmware or open-ms213x

```powershell
.\tools\open-ms2130-flash.exe ntm3d-MS2130S-1.0-rc1.bin
```

### Afterwards

Wait until the tool says that it has verified the flash, then unplug the card and plug it in again.
**Leave the MS2130S connected to a running PC for at least 5 seconds each time you plug it in.** Otherwise it starts as its
loader (`345f:0001`) next time and has to be flashed again:
`.\tools\open-ms2130-flash.exe -b ms2130s ntm3d-MS2130S-1.0-rc1.bin`
(this rescue has not been tried on Windows yet).

## Checking a card

Play a film or game, close other capture programs and run `.\tools\card-test.exe`. It takes about six minutes, changes
nothing on the card and counts missing frames. It takes 1080p and 720p, 2D and 3D.

## What has been tested

One card of each kind. The MS2130S was used on two Windows PCs, A and B.

| | MS2130 | MS2130S |
|---|---|---|
| 1080p 3D film | 3 minutes, 0 frames missing | 5 minutes, 0 frames missing |
| 720p 3D game | picture seen, no long test | PC A: 8 missing in 4 minutes; PC B: 0 in 4 minutes |
| 1080p 2D | no long test | PC A: 2 missing in 76 s, then 0 in 35 s; PC B: 0 in 84 s |
| 720p 2D, shown at 1920x1080 | no long test | PC A: 35 missing in 2 minutes, **open**; PC B: not played |

The MS2130S figures for 720p and 2D come from the log of 3DConsoleBridge, not from card-test. It is not known yet whether
the card or PC A (its USB port or cable, for example) lost those frames.

## Source and licence

Based on [open-ms213x](https://github.com/columna1/open-ms213x) by columna1, MIT licence, see `LICENSE`. The changes are
under the same licence. Each firmware file is built from commit `2d1ccf3f0bed` of open-ms213x plus its patch:

```sh
git checkout 2d1ccf3f0bed
git apply MS2130.patch     # then: make BOARD=ms2130
git apply MS2130S.patch    # or this one instead: make BOARD=ms2130s
```

Built with SDCC 4.6.0. A rebuild differs from these files in 7 bytes: the version stamp and the checksums. `source/card_test.c` goes into the `tools` folder of open-ms213x; build it there with mingw-w64:

```sh
x86_64-w64-mingw32-gcc -O2 -static card_test.c -o card-test.exe -lsetupapi -lhid -lmf -lmfplat -lmfreadwrite -lmfuuid -lole32 -luuid
```
