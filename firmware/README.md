# 3DConsoleBridge capture firmware 1.0

> [!CAUTION]
> **Flashing firmware is risky and can permanently break (brick) your capture card.** It may also void the warranty.
> - You do it entirely at your own risk. I can't promise that it works on your card, or that a broken card can be rescued.
> - The firmware and tools come as they are, without any warranty. I am not liable for damaged devices, lost data or anything else that results from using them.
> - Back up the original firmware first, and keep the backup.
> - Use only the file made for the exact chip in your card. The MS2130 and MS2130S files are not interchangeable.
> - Don't unplug the card or turn off the PC while it is being flashed.
>
> If you can't accept losing the card, don't flash it.

Firmware for capture cards with the MacroSilicon MS2130 or MS2130S chip. It passes HDMI 1.4 frame-packed 3D
(PS3, Xbox 360, 3D Blu-ray) to the PC, with the 3D EDID built in.

| Card | USB ID | File |
|---|---|---|
| MS2130 | `345f:2130` | `3DConsoleBridge-MS2130-1.0.bin` |
| MS2130S | `345f:2132` | `3DConsoleBridge-MS2130S-1.0.bin` |

The files are not interchangeable. Device Manager shows the USB ID under Details > Hardware Ids.

| Source | Size on the PC (YUY2, USB 3.0) |
|---|---|
| 1080p 3D, 23.976 or 24 Hz | 1920x2206: 1080 lines left eye, 45 lines band, 1080 lines right eye, 1 black line |
| 720p 3D, 59.94 or 60 Hz | 1280x1470: 720 lines, 30 lines band, 720 lines |

The normal sizes, such as 1920x1080, are still there for OBS and other programs.
Both chips can hold only 2048 lines of a picture, so 1080p 3D is stored in 2046 lines and enlarged again.
That softens it slightly from top to bottom.

**No HDCP:** this firmware doesn't support HDCP copy protection on either card. Every source that sends HDCP needs an HDMI splitter in between,
otherwise the screen stays black. A PS3 always sends it. On a PS4, you can turn it off: Settings > System > Enable HDCP.

## Flashing on Windows

Download the zip from [Releases](https://github.com/NTM-3D/3DConsoleBridge/releases): it has these files and the `tools` folder used below.

> [!IMPORTANT]
> **After the first flash, unplug the card from the PC and plug it back in.** Until you do, it keeps running the old firmware, without the new 3D sizes.
> Wait for `Verified: the flash matches the image` before you unplug it.

**Read the warning at the top first.** The same tool flashes both cards. It finds the card, refuses a file made for the other one,
saves the original firmware, writes the new one and checks it.

1. Connect only the card you want to flash, and close every program that uses it.
2. Open PowerShell in this folder and run the line for your card:

   ```powershell
   .\tools\open-ms2130-flash.exe 3DConsoleBridge-MS2130-1.0.bin       # MS2130
   .\tools\open-ms2130-flash.exe 3DConsoleBridge-MS2130S-1.0.bin      # MS2130S
   ```

3. Wait for `Verified: the flash matches the image`. The first time, this takes about three minutes. Don't unplug the card before that.
4. **Unplug the card from the PC and plug it back in.** This starts the new firmware. The tool asks for it with
   `Unplug and replug the card to start it`. You can only skip this if it says `The card restarted and runs the new firmware`,
   which can happen when you update a card that already has this firmware.
5. **MS2130S:** leave it plugged into the running PC for at least 5 seconds now, and every time you plug it in. Otherwise it has to be flashed again.

Keep the file `backup-....bin` that the tool saves in this folder. It is your card's original firmware. To put it back, give its name to
the tool instead of the new firmware's. When the card already runs this firmware, the tool doesn't save it again.

### If something goes wrong

- **The writing stopped halfway:** leave the card plugged in and run the same command again. Add `-B` if the tool says that it can't make a backup.
- **The card starts as its loader** (USB ID `345f:0001` for the MS2130S, `534d:2130` for the MS2130): name the card in the command. This has not been tried on
  Windows with these cards yet.

  ```powershell
  .\tools\open-ms2130-flash.exe -b ms2130 3DConsoleBridge-MS2130-1.0.bin
  .\tools\open-ms2130-flash.exe -b ms2130s 3DConsoleBridge-MS2130S-1.0.bin
  ```

## Checking a card

Play a film or game, close other capture programs and run `.\tools\card-test.exe`. It takes about six minutes, changes
nothing on the card and counts missing frames. It takes 1080p and 720p, 2D and 3D.

## What has been tested

Both cards were tested in 1080p and 720p, in 2D and 3D. Where frames were counted, the table says how many were missing. "Missing" means frames that never reached the PC.

| | MS2130 | MS2130S |
|---|---|---|
| 1080p 3D | 3 minutes, 0 missing | 5 minutes, 0 missing |
| 720p 3D | works | 5 minutes, 0 missing |
| 720p 2D, shown at 1920x1080 | works | 5 minutes, 0 missing |
| 1080p 2D | works | 84 seconds, 0 missing (counted by the PC app) |

On a second PC the same MS2130S lost single frames in 720p (35 in 2 minutes of 2D, 8 in 4 minutes of 3D) and in 1080p 2D
(2 in 76 seconds). As the card lost none on the first PC, the second PC, its USB port or the cable is the likely cause, but
that has not been confirmed. On that PC the card also dropped off USB
once and came back by itself after 11 seconds.

**Tip:** plug the card straight into its own USB 3 port, not into a hub. If `card-test` reports gaps or the card drops off USB, try another port and cable first.

## Source and licence

Based on [open-ms213x](https://github.com/columna1/open-ms213x) by columna1, MIT licence, see `LICENSE`. The changes are
under the same licence. Each firmware file is built from commit `2d1ccf3f0bed` of open-ms213x plus its patch:

```sh
git checkout 2d1ccf3f0bed
git apply MS2130.patch     # then: make BOARD=ms2130
git apply MS2130S.patch    # or this one instead: make BOARD=ms2130s
```

The flash tool is built from the source with `MS2130S.patch`: `make flash-tool-win`. It works for both cards.

Built with SDCC 4.6.0. A rebuild differs from these files in 7 bytes: the version stamp and the checksums. `source/card_test.c` goes into the `tools` folder of open-ms213x; build it there with mingw-w64:

```sh
x86_64-w64-mingw32-gcc -O2 -static card_test.c -o card-test.exe -lsetupapi -lhid -lmf -lmfplat -lmfreadwrite -lmfuuid -lole32 -luuid
```
