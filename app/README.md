# 3DConsoleBridge

Play native 3D console games (PS3, PS4, Xbox 360 and others) on a glasses-free display (LeiaSR or DisplayXR), on AR glasses such as XREAL, or on a 3D TV or monitor. One program replaces the earlier 3DConsoleBridge-SR and 3DConsoleBridge-AR.

For the hardware, see the [main page](../README.md), and for the capture card's firmware, [firmware](../firmware/README.md).

## Features

- **Detects 3D by itself.** It switches between 2D and 3D when the console does, and recognises Frame Packing, Half Side-by-Side and Half Top-and-Bottom.
- **Output modes:** LeiaSR, DisplayXR, Full or Half Side by Side (Full for AR glasses), Full or Half Over/Under, Row Interlaced, Column Interlaced, Checkerboard, Anaglyph Red/Cyan and 2D. They can be changed while playing.
- **Works with today's cards,** which squeeze a frame-packed picture into 1920x1080, and accepts the full 1920x2205 and 1280x1470 (with up to three padding lines below, or 1920x2160 and 1280x1440 without the blank lines) from firmware that offers them. It cuts out the blank lines exactly.
- **Keeps the picture's shape** on every display, with black borders where it doesn't fit.
- **Switches the display** to the resolution and refresh rate that match what the console sends, in 2D and 3D, or to those of your choice, and back afterwards.
- **Even playback.** Every picture gets the same time on screen, however unevenly the frames arrive, and also when the display's refresh rate doesn't match.
- **Plays the card's sound** on Windows' default speaker, in time with the picture.
- **Records while you play** to MP4, video and sound of the capture card, in the 3D format of your choice, whatever the output is.
- **Overlay** with measured frame rates, latency, and lost, skipped and uneven frames.

## Requirements

- Windows 10 version 1809 or later. The N editions also need the Media Feature Pack from Windows' optional features. Nothing else has to be installed.
- A DirectX 11 GPU
- The capture card on a USB 3.0 port. If the window says "This card runs at USB 2.0 speed, too slow for 3D in full resolution.", try another port and cable.
- For LeiaSR output: a LeiaSR display and its [runtime](https://github.com/LeiaInc/LeiaSR-Runtime/releases). The program uses the interface of SDK 1.39 when the runtime has it, and the older one otherwise.
- For DisplayXR output: the [DisplayXR](https://github.com/DisplayXR/displayxr-runtime/releases) runtime. It doesn't have to be the active OpenXR runtime, so a VR headset can stay set up next to it.

These are two separate outputs, and neither stands in for the other. While playing, the window and the overlay show the version of the runtime that is in use. DisplayXR does its work inside this program, so its service doesn't have to run.

Everything else works without these.

## Usage

1. Start `3DConsoleBridge.exe`. Starting it again shows the window that is already open. It picks the capture card by itself.
2. Pick the output mode and display. A display that is far wider than normal, such as AR glasses in 3D mode, is picked automatically, and LeiaSR and DisplayXR find their own display. The output and the resolutions are remembered for each display, so picking a display brings back what you chose for it. LeiaSR and DisplayXR are greyed out where they aren't installed.
3. Press **Start**.

In the *Full* modes each eye keeps its shape, for displays with room for both, such as 3840x1080 on AR glasses. In the *Half* modes each eye is squeezed to half its size, and a 3D TV or monitor stretches it again.

If a game is ever detected wrongly, press **1**, or choose the input type under **Advanced**.

| Key | Action |
|---|---|
| `1` | Show the opposite of what was detected (2D/3D), until the console next changes |
| `2` | Overlay on/off |
| `3` | Start and stop recording |
| `Esc` | Stop |

The mouse pointer disappears from the picture after two seconds without moving.

### Sound

The sound of the capture card is heard on the speaker that is the default one in Windows, also when that changes, when it is connected later, or when glasses restart in their 3D mode. It waits for the picture, and follows the small difference between the clocks of card and speaker without gaps. A speaker that adds delay of its own, such as a Bluetooth one or a TV, can be corrected with **Advanced > Sound offset**. If Windows blocks the sound, allow desktop apps to use the microphone in its privacy settings: to Windows, a capture card is one.

### Recording

Press Record or key 3 while playing. The files go to the folder `Recordings` next to the program. What is recorded is the video and sound of the capture card, without the overlay, at the console's own size and frame rate. It doesn't matter which output or display you play on. The sound is recorded even if Sound is off.

Under Recording you choose, for the next recording:

- 3D format: Full or Half Side by Side, or Full or Half Over/Under. Full keeps every line and column: 3840x1080 or 1920x2160 for 1080p 3D, 2560x720 or 1280x1440 for 720p 3D.
- Video: H.265, or H.264 for programs that can't open H.265. H.264 files are nearly twice as large.
- Signal changes: *New file* starts another file each time the console changes between 2D and 3D, 720p and 1080p, or the frame rate. 2D then becomes a normal 2D video. *One file for everything* always uses 1080p per eye in the chosen 3D format: 720p is enlarged, and 2D stays in that 3D format too, with the same picture for both eyes.
- "Only record 3D" leaves out everything in 2D.

While a console switches, the signal comes and goes. Recording waits until it has been steady for 2 seconds, so the switch itself isn't recorded. If the same signal comes back, the same file goes on. A file that would be shorter than 5 seconds because the console changed again is not kept. After a minute without a signal the file is closed, and a new one starts when the signal is back.

The window shows the length of the current file and how many frames are missing in it. Recording needs about 9 GB per hour for 1080p 3D in H.265, 10 to 12 GB for games with 60 frames per second, and up to 22 GB for *One file for everything* in a Full format. It stops by itself when less than 1 GB is free. A file is only complete once recording has stopped, so stop it before turning off the PC.

### Stutter and lost frames

Press **2** for the overlay. On a 3D output it floats slightly in front of the picture, in 2D as well, by as much as you choose with **Advanced > Overlay pop-out**. All rates in it are measured. **Frame size** is what the console sends, if the card runs our firmware, and otherwise what the card delivers. The display's rate comes from timing its refreshes, because Windows only reports what it was asked for. FP stands for frame packing, SBS for Side by Side and TAB for Top and Bottom (Over/Under). **Latency** is the time from the card handing over a frame until the refresh that shows it.

While the console sends nothing, such as when a game switches the mode, the overlay says "no signal" and none of the counters below move. After that, and after every start or switch of the display, the measured values say "measuring" for 3 seconds, and the counters begin only then.

- **Lost frames**: the card's own timestamps have a gap, so the frame never reached the PC. Look at the USB port, cable or firmware.
- **Skipped frames**: the frame arrived, but was never shown.
- **Missed refreshes**: this PC was too late for a refresh of the display.
- **Uneven frames**: a frame stayed on screen for a longer or shorter time than it should. This is what stutter looks like, also when no frame is lost.

The debug log lists every uneven frame with its time and cause, see below.

Auto match picks the refresh rate that fits what the console sends, such as 119.88 Hz for 59.94 frames per second and 120 Hz for 60. With our firmware, the card reports the exact rate. Otherwise the program times the frames first, which takes about 7 to 9 seconds, and shows "Auto matching..." meanwhile. Same as desktop never switches the display, and you can also pick a fixed resolution and rate.

At any other rate, some frames would have to stay for one refresh longer than others. Instead, the refresh in which one frame ends and the next begins shows a mix of both, so each gets exactly its time. This starts by itself, for films and games alike, when the measured rates don't match and there are at least two refreshes per frame. It adds up to one refresh of delay. **Advanced > Blend for even motion** turns it off.

To keep the delay short, no finished frame waits for the display, and each one is chosen halfway to the refresh that shows it. A PC that can't keep up with that does it earlier, and if refreshes are still missed, the program works one refresh ahead. With LeiaSR it always does. That adds one refresh of delay, which is included in **Latency**.

With our firmware, the program switches the MS2130 to low latency in 2D and 720p 3D while you play, and back when you stop. That takes one frame of delay off inside the card. The MS2130S is always that fast.

### When the picture stops

If the stream breaks, the program keeps the last picture and opens the card again. If a full-size 3D format gives no picture after two tries, it uses 1920x1080 instead until you press Start again.

If the card is disconnected while playing, the picture says so, and playback carries on by itself in the same 3D format once the card is back. If the card is there but can't be opened for 30 seconds, for example because another program has it, the program stops and shows the error.

Only one program can use the card at a time, so close the Windows Camera app, OBS and ShaderGlass first.

### Settings and debug log

The program needs no installation. It writes only to its own folder, so it can be moved or deleted together with everything it has saved:

- `3DConsoleBridge.ini`: the settings
- `Recordings`: what you record
- `3DConsoleBridge.log`: only while **Advanced > Debug log** is on. It lists the card's formats, the display, every error, every uneven frame with its time and cause, transmission errors on the HDMI cable, and every change of the numbers in the overlay. It starts anew each time the program starts or the switch is turned on, and includes the details from the start of the program.

If nothing can be saved in the folder, the window says so. Move the program to one that you can write to then.

## How detection works

HDMI frame packing puts a blank band between the eyes: 45 lines of 2205, or 30 of 1470. That is 1/49 of the height either way, and stays 1/49 when the card scales the picture. Ten times a second the program looks for that band and checks that the pictures above and below it are the same scene, shifted sideways. Side-by-Side and Top-and-Bottom have no band, so there the halves have to match much better than the picture matches itself at a wrong position. A black or nearly empty screen changes nothing.

With [open-ms213x](https://github.com/columna1/open-ms213x) firmware the program also asks the card what the console is sending, and switches the capture resolution and the display to match.

### Lines next to the blank band

The program cuts the 45 (1080p) or 30 (720p) blank lines exactly. Some cards scale the picture a little, which mixes the band into the lines next to it. The program looks for such lines in the picture itself, twice a second, and covers them with the next clean one. Black lines that a game draws around both eyes are left as they are. **Advanced > Edge at the band** overrides this.

## Building

Needs CMake 3.25, Git and Visual Studio 2022 or later with C++. Dear ImGui, the LeiaSR SDK 1.39.2, the older LeiaSR import libraries ([SR-lib](https://github.com/bo3b/SR-lib)) and the OpenXR and DisplayXR headers are downloaded while building.

```bat
build.bat
```

The program ends up in `build\Release\3DConsoleBridge.exe`. Run the tests with `ctest --test-dir build -C Release`. To build without LeiaSR, add `-DWITH_LEIASR=OFF` to the CMake command, and to build without DisplayXR, `-DWITH_DISPLAYXR=OFF`.

## Credits

- [3DToElse.fx (BlueSkyDefender)](https://github.com/BlueSkyDefender/Depth3D/blob/master/Other%20%20Shaders/3DToElse.fx)
- [3D-Skills](https://github.com/oneup03/3D-Skills) (output modes, LeiaSR integration)
- [Dear ImGui](https://github.com/ocornut/imgui)
- [SR-lib](https://github.com/bo3b/SR-lib) and the LeiaSR SDK
- [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) and the [DisplayXR extensions](https://github.com/DisplayXR/displayxr-extensions)
- [open-ms213x](https://github.com/columna1/open-ms213x)
