# 3DConsoleBridge

3DConsoleBridge lets you play native 3D console games (PS3, PS4, Xbox 360 and others) on modern 3D displays: glasses-free screens, AR glasses, and 3D TVs and monitors. A cheap HDMI capture card with custom firmware brings the console's full 3D signal to the PC, and one Windows program shows it on your display.

It works without modifying the console, and you can still record or stream with standard software such as OBS. How it all works, and what was tried on the way, is in the [technical notes](TECHNICAL.md).

## Download

- Program for Windows: [3DConsoleBridge v1.2.0](https://github.com/NTM-3D/3DConsoleBridge/releases/tag/v1.2.0)
- Firmware for the capture card: [3DConsoleBridge firmware v1.1.1](https://github.com/NTM-3D/3DConsoleBridge/releases/tag/firmware-1.1.1). Read the warning below before you flash it.

> [!CAUTION]
> **Flashing firmware is risky and can permanently break (brick) your capture card.** It may also void the warranty.
> - You do it entirely at your own risk. I can't promise that it works on your card, or that a broken card can be rescued.
> - The firmware and tools come as they are, without any warranty. I am not liable for damaged devices, lost data or anything else that results from using them.
> - Back up the original firmware first, and keep the backup.
> - Use only the file made for the exact chip in your card. The MS2130 and MS2130S files are not interchangeable.
> - Don't unplug the card or turn off the PC while it is being flashed.
>
> If you can't accept losing the card, don't flash it.

> **Looking for the old files?** The ShaderGlass shader, the EDID patcher and the earlier firmware are in the [`legacy` branch](https://github.com/NTM-3D/3DConsoleBridge/tree/legacy), with their original guide. This repository also replaces [3DConsoleBridge-SR](https://github.com/NTM-3D/3DConsoleBridge-SR) and [3DConsoleBridge-AR](https://github.com/NTM-3D/3DConsoleBridge-AR).

<table>
  <tr>
    <td><img src="Images/main_window.png" width="200" alt="Main window of 3DConsoleBridge"></td>
    <td><img src="Images/overlay_3d.png" width="550" alt="3D game with the overlay, one image per eye"></td>
  </tr>
  <tr>
    <td>Main window</td>
    <td>A 720p 3D game in Half Side by Side, with the overlay on</td>
  </tr>
</table>

---

## Table of contents

- [What's new](#whats-new)
- [What you need](#what-you-need)
- [Hardware connection](#hardware-connection)
- [Flash the capture card](#flash-the-capture-card)
- [Use 3DConsoleBridge](#use-3dconsolebridge)
- [Record](#record)
- [3D TV size settings](#3d-tv-size-settings)
- [EDID details](#edid-details)
- [Demo videos](#demo-videos)
- [Hardware examples](#hardware-examples)
- [Build it yourself](#build-it-yourself)
- [Credits](#credits)
- [Licence](#licence)

---

## What's new

| | Before | Now |
|---|---|---|
| **1080p 3D from the card** | Squeezed into 1920x1080 | 1920x2206, at the console's own 23.976 fps |
| **720p 3D from the card** | Squeezed into the normal capture sizes | 1280x1470, at the console's own 59.94 or 60 fps |
| **Firmware** | Original firmware with a changed EDID | Custom firmware based on open-ms213x, with the 3D EDID built in |
| **Programs** | ShaderGlass, or separate SR and AR programs | One program for all displays |
| **Switching between 2D and 3D** | By hand, with a key | Automatic |
| **Sound** | Not handled by the SR and AR programs | Played with the picture |
| **Recording** (new in 1.1) | With OBS | Built in, in 3D and at full size while you play. OBS still works. |

---

## What you need

- A PS3, PS4, Xbox 360 or other console with 3D games.
- An [HDMI splitter](#hardware-examples) between the console and the capture card, needed with both cards for a PS3 and every other source that sends HDCP. See [Hardware connection](#hardware-connection).
- A USB 3.0 capture card with a MacroSilicon **MS2130** or **MS2130S** chip, on a USB 3.0 port. The full 3D sizes don't fit through USB 2.0, and the program warns you if the card runs at that speed.
- A PC with Windows 10 version 1809 or later and a DirectX 11 graphics card.
- A display:
  - a glasses-free display with [LeiaSR](https://github.com/LeiaInc/LeiaSR-Runtime/releases) or [DisplayXR](https://github.com/DisplayXR/displayxr-runtime/releases),
  - AR glasses that take full side-by-side 3D, such as XREAL,
  - or a 3D TV or monitor.

---

## Hardware connection

> **Tip:** Plug the card straight into its own USB 3 port, not into a hub. If frames go missing or the card drops off USB, try another port and cable first.

**MS2130 and MS2130S capture cards** are connected the same way:
```
PS3/PS4/Xbox 360 etc → HDMI splitter → MS2130 or MS2130S capture card → PC
```

> [!IMPORTANT]
> **Both cards need the HDMI splitter for every source that sends HDCP copy protection.** This firmware doesn't support HDCP, so without the splitter you get a **black screen**.
> - A PS3 always sends HDCP, so it always needs the splitter.
> - A console that doesn't send HDCP can also go straight into either card. On a PS4, you can turn HDCP off: Settings > System > Enable HDCP.

**Another capture card, with an EDID emulator:**
```
PS3/PS4/Xbox 360 etc → HDMI splitter → EDID emulator → Your capture card → PC
```

Another card can't use this firmware, but 3DConsoleBridge also accepts 3D that a card has squeezed into 1920x1080. A cheap EDID emulator makes the console send 3D: write `NTM3D_edid.bin` from the [`legacy` branch](https://github.com/NTM-3D/3DConsoleBridge/tree/legacy) to it with ToastyX's [EDID/DisplayID Writer](https://www.monitortests.com/forum/Thread-EDID-DisplayID-Writer).

---

## Flash the capture card

> **Tested:** both cards work in 1080p and 720p, in 2D and 3D. On a second PC the MS2130S lost single frames, and the likely cause is that PC, its USB port or the cable. The card also lost its USB connection once on that PC, during a 1080p 3D film. Its firmware kept running and it came back by itself after 11 seconds, but what broke the connection is still open. See [what has been tested](firmware/README.md#what-has-been-tested).

> **⚠️ Warning:** Flashing can brick your card, and you do it at your own risk, without any warranty or liability from me. Read the [full warning](#3dconsolebridge) at the top first. Keep the backup that the tool makes, and use only the file for your exact chip.

> [!IMPORTANT]
> **After the first flash, unplug the card from the PC and plug it back in.** Until you do, it keeps running the old firmware, without the new 3D sizes. Wait for the line that starts with `Done.` before you unplug it.

The same tool flashes both cards. It finds the card, refuses a file made for the other one, saves a backup of the firmware on it, writes the new one and checks it.

1. Download [firmware v1.1.1](https://github.com/NTM-3D/3DConsoleBridge/releases/tag/firmware-1.1.1) and unzip it.
2. Connect only the card you want to flash, and close every program that uses it.
3. Open PowerShell in the folder and run the line for your card:

   ```powershell
   .\tools\open-ms2130-flash.exe 3DConsoleBridge-MS2130-1.1.1.bin       # MS2130
   .\tools\open-ms2130-flash.exe 3DConsoleBridge-MS2130S-1.1.1.bin      # MS2130S
   ```

4. Wait for the last line, which starts with `Done.` With the backup, this takes two to three minutes. Don't unplug the card before that.
5. **If the tool asks for it, unplug the card from the PC and plug it back in.** Until you do, it keeps running the old firmware, without the new 3D sizes. If the last line is `Done. The card is running the new firmware.`, you don't need to.
6. **MS2130S:** if you had to replug it, leave it plugged into the running PC for at least 5 seconds the first time. If it is unplugged sooner, it only starts in recovery mode and has to be flashed again. After that first start, you can unplug it at any time.

Every flash saves the firmware that is on the card as `backup-....bin` in the folder. Keep the one from your first flash: it is your card's original firmware and the way back to it. See [firmware/README.md](firmware/README.md#if-something-goes-wrong) if something goes wrong.

### Capture sizes for 3D

| Console sends | Card delivers (YUY2, USB 3.0) |
|---|---|
| 1080p 3D frame packing, 23.976 or 24 Hz | 1920x2206: both eyes, the 45 blank lines between them, and one black line |
| 720p 3D frame packing, 59.94 or 60 Hz | 1280x1470: both eyes and the 30 blank lines between them |

The normal sizes, such as 1920x1080, are still there. In 1080p 3D the picture is very slightly softened, because the chips can only store 2046 of the 2205 lines and stretch them back.

---

## Use 3DConsoleBridge

1. Download [3DConsoleBridge v1.2.0](https://github.com/NTM-3D/3DConsoleBridge/releases/tag/v1.2.0), unzip it and start `3DConsoleBridge.exe`. It picks the capture card by itself.
2. Pick the output mode and the display.
3. Press **Start**.

- **Detects 3D by itself.** It follows the console between 2D and 3D, and recognises Frame Packing, Half Side-by-Side and Half Top-and-Bottom.
- **Output modes:** LeiaSR, DisplayXR, Full or Half Side by Side (Full for AR glasses), Full or Half Over/Under, Row Interlaced, Column Interlaced, Checkerboard, Anaglyph Red/Cyan and 2D. You can change them while playing.
- **Switches your display** to the resolution and refresh rate that match what the console sends, in 2D and 3D, or to the ones you choose, and back afterwards.
- **Remembers your choices per display:** the output and the resolutions, so AR glasses and a TV can share one PC.
- **Keeps the aspect ratio** on every display.
- **Even motion.** Every frame gets the same time on screen. Where the refresh rate of the display doesn't fit the video, the refresh between two frames shows a mix of both.
- **Low latency.** With this firmware, both cards pass each frame on without holding it back, in 2D and 720p 3D.
- **Plays the sound** of the card on the default speaker in Windows, in time with the picture.
- **Records while you play**, in 3D and with sound. See [Record](#record).
- **Overlay** with measured values only: input format and size, frame rate, the display's true refresh rate, latency, and lost, skipped and uneven frames. On a 3D output it floats slightly in front of the picture, in 2D as well.
- **Recovers by itself** when the signal changes or breaks. If the card is disconnected, playback carries on once it is back.
- **Portable.** It is one file with nothing to install, and it saves its settings only in its own folder. If something goes wrong, turn on **Advanced > Debug log** and attach `3DConsoleBridge.log` to your issue.

| Key | Action |
|---|---|
| `1` | Show the opposite of what was detected (2D/3D), until the console next changes |
| `2` | Overlay on/off |
| `3` | Start and stop recording |
| `Esc` | Stop |

The settings under Advanced can normally stay as they are. The program finds out most of them by itself.

<img src="Images/advanced_settings.png" width="200" alt="The window with the Advanced settings open">

So far it has been used on a glasses-free monitor, with both LeiaSR and DisplayXR, on XREAL glasses, and on a passive 3D 4K TV from LG with Row Interlaced. Reports from other 3D TVs and monitors are welcome.

[More about the program](app/README.md): sound, recording, stutter, refresh rates and how detection works.

---

## Record

Press Record or key 3 while you play. 3DConsoleBridge saves the video and sound of the capture card as MP4 in the folder `Recordings` next to the program. It doesn't matter what you play on: on a glasses-free display or AR glasses you still get a normal 3D video. The overlay is not in the recording.

<img src="Images/recording_settings.png" width="200" alt="The window with the Recording settings open">

- 3D format: Full or Half Side by Side, or Full or Half Over/Under. In Full Side by Side, 1080p 3D becomes 3840x1080 and 720p 3D becomes 2560x720.
- H.265 or H.264. H.264 opens in more programs, but its files are nearly twice as large.
- Signal changes: a new file each time the console changes between 2D and 3D, the resolution or the frame rate, or one file for everything. With a new file each time, 2D parts are saved as normal 2D video. One file for everything stays in the 3D format you chose, and 2D parts show the same picture to both eyes.
- "Only record 3D" leaves out everything in 2D, such as menus.

Tested on NVIDIA and AMD graphics cards. Stop the recording before you turn off the PC, because a file is only complete then.

[More about recording](app/README.md#recording): file sizes, and what happens when the signal is lost.

### Record using OBS

The card still offers its normal sizes, so OBS can use it directly as a video capture device. To play in 3DConsoleBridge and record at the same time, let several programs use the card: [Enable or Disable Multiple Apps to Use Camera in Windows 11](https://www.elevenforum.com/t/enable-or-disable-multiple-apps-to-use-camera-in-windows-11.31199/).

---

## 3D TV size settings

The card presents itself as a 24 inch TV. This was chosen to match the original PS3 3D display, the screen most developers probably made sure their games looked correct on. The PS3, and likely other consoles, use the TV size to scale the 3D depth. If you always thought that the 3D was weak on the PS3, you probably had this set to the "correct" size for your TV.

The God of War: Chains of Olympus video below is an example of strong 3D depth. It was played using 17 inches.

These images show the difference between 17, 27 and 47 inches. No other settings have been changed.

- **17 inch:**  
  ![17 Inch Freeview](Images/17inch_freeview.jpg)  
  [HSBS version](Images/17inch_HSBS.png)

- **27 inch:**  
  ![27 Inch Freeview](Images/27inch_freeview.jpg)  
  [HSBS version](Images/27inch_HSBS.png)

- **47 inch:**  
  ![47 Inch Freeview](Images/47inch_freeview.jpg)  
  [HSBS version](Images/47inch_HSBS.png)

Feel free to experiment with the TV size setting on the PS3. In my limited testing, going lower than around 17 inches can start introducing visual glitches or bugs.

---

## EDID details

The EDID tells the console what the "TV" can do. It is built into the firmware, so there is nothing to load separately. It is based on the EDID from the HyperHDR firmware, with the 3D parts extracted from my LG 65UF852V, and some settings adjusted to better suit the use of 3D.

It also identifies as an Acer Passive 3D display to the 3D Vision driver, making it output interlaced 3D Vision that can be transformed into half SBS using [3DVision4All](https://github.com/oneup03/3DVision4All).

---

## Demo videos

> These videos were made with the [legacy version](https://github.com/NTM-3D/3DConsoleBridge/tree/legacy). The new version delivers the full 3D resolution, so it should look sharper than this.

### Xbox 360
<table>
  <tr>
    <td>
      <b>Halo Anniversary</b><br>
      <a href="https://www.youtube.com/watch?v=l8bQE9-gguo">
        <img src="https://img.youtube.com/vi/l8bQE9-gguo/0.jpg" width="240">
      </a>
    </td>
  </tr>
</table>

---

### PS3
<table>
  <tr>
    <td>
      <b>Uncharted 3</b><br>
      <a href="https://www.youtube.com/watch?v=It2Peu-Q7K8">
        <img src="https://img.youtube.com/vi/It2Peu-Q7K8/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>God of War: Chains of Olympus</b><br>
      <a href="https://www.youtube.com/watch?v=xAMcjXU_OB0">
        <img src="https://img.youtube.com/vi/xAMcjXU_OB0/0.jpg" width="240">
      </a>
    </td>
  </tr>
</table>

---

### PS4
<table>
  <tr>
    <td>
      <b>Sniper Elite 3</b><br>
      <a href="https://youtu.be/QWE5edPFfxs">
        <img src="https://img.youtube.com/vi/QWE5edPFfxs/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>Sniper Elite 4</b><br>
      <a href="https://youtu.be/2uSgk88DkMA">
        <img src="https://img.youtube.com/vi/2uSgk88DkMA/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>Zombie Army Trilogy</b><br>
      <a href="https://www.youtube.com/watch?v=urB5LrObXTU">
        <img src="https://img.youtube.com/vi/urB5LrObXTU/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>CastleStorm</b><br>
      <a href="https://youtu.be/GCA31Vt5NrY">
        <img src="https://img.youtube.com/vi/GCA31Vt5NrY/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>Rocketbirds 2: Evolution</b><br>
      <a href="https://youtu.be/_T1hZoRtauk">
        <img src="https://img.youtube.com/vi/_T1hZoRtauk/0.jpg" width="240">
      </a>
    </td>
  </tr>

  <tr>
    <td>
      <b>Super Startdust Ultra</b><br>
      <a href="https://youtu.be/cJP8-uVn25Q">
        <img src="https://img.youtube.com/vi/cJP8-uVn25Q/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>Bound</b><br>
      <a href="https://youtu.be/L1L6WFZeQXM">
        <img src="https://img.youtube.com/vi/L1L6WFZeQXM/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>Trine 1</b><br>
      <a href="https://youtu.be/SZzJ8aL_8Xg">
        <img src="https://img.youtube.com/vi/SZzJ8aL_8Xg/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>Trine 2</b><br>
      <a href="https://youtu.be/WxPMwBdvEy8">
        <img src="https://img.youtube.com/vi/WxPMwBdvEy8/0.jpg" width="240">
      </a>
    </td>
    <td>
      <b>Trine 3</b><br>
      <a href="https://youtu.be/MzyVPAE1heM">
        <img src="https://img.youtube.com/vi/MzyVPAE1heM/0.jpg" width="240">
      </a>
    </td>
  </tr>
</table>

---

## Hardware examples

MS2130-based capture card:  
<img src="Images/BENFEI_MS2130.jpg" width="200">

EDID emulator:  
<img src="Images/EDID_emulator.png" width="200">

HDMI splitter that will strip HDCP:  
<img src="Images/HDMI_splitter.png" width="200">

---

## Build it yourself

- **3DConsoleBridge:** see [app/README.md](app/README.md#building).
- **Firmware:** see [firmware/README.md](firmware/README.md#source-and-licence).

[TECHNICAL.md](TECHNICAL.md) explains how the firmware and the program work, what was tried, what did not work, and why the current solutions were chosen.

---

## Credits

- [open-ms213x by columna1](https://github.com/columna1/open-ms213x), the open firmware that ours is based on
- [ms213x_flash](https://github.com/steve-m/ms213x_flash) and [ms2130_patcher](https://github.com/steve-m/ms2130_patcher) by steve-m
- HyperHDR discussions [#729](https://github.com/awawa-dev/HyperHDR/discussions/729) and [#499](https://github.com/awawa-dev/HyperHDR/discussions/499?sort=new#discussioncomment-15833082)
- [3DToElse.fx (BlueSkyDefender)](https://github.com/BlueSkyDefender/Depth3D/blob/master/Other%20%20Shaders/3DToElse.fx)
- [3D-Skills by oneup03](https://github.com/oneup03/3D-Skills)
- [SR-lib by bo3b](https://github.com/bo3b/SR-lib) and the [LeiaSR SDK](https://github.com/LeiaInc/LeiaSR-Runtime)
- [DisplayXR](https://github.com/DisplayXR/displayxr-extensions) and the [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK)
- [Dear ImGui](https://github.com/ocornut/imgui)
- [EDID/DisplayID Writer](https://www.monitortests.com/forum/Thread-EDID-DisplayID-Writer) and [AW EDID Editor](https://www.analogway.com/products/aw-edid-editor)

## Licence

This repository is under the [GPL-3.0](LICENSE). The firmware in `firmware/` is based on open-ms213x and is under the [MIT licence](firmware/LICENSE).

---

For troubleshooting or questions, open an issue in this repository.
