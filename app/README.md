# 3DConsoleBridge

Play native 3D console games (PS3, PS4, Xbox 360 and others) on a glasses-free display (LeiaSR or DisplayXR), on AR glasses such as XREAL, or on a 3D TV or monitor. One program replaces the earlier 3DConsoleBridge-SR and 3DConsoleBridge-AR.

For the hardware, see the [main page](../README.md), and for the capture card's firmware, [firmware](../firmware/README.md).

## Features

- **Detects 3D by itself.** It switches between 2D and 3D when the console does, and recognises Frame Packing, Half Side-by-Side and Half Top-and-Bottom.
- **Output modes:** LeiaSR, DisplayXR, Side by Side (AR glasses), Top and Bottom, Row Interlaced, Column Interlaced, Checkerboard, Anaglyph Red/Cyan and 2D. They can be changed while playing.
- **Works with today's cards,** which squeeze a frame-packed picture into 1920x1080, and accepts the full 1920x2205 and 1280x1470 (with up to three padding lines below, or 1920x2160 and 1280x1440 without the blank lines) from firmware that offers them. It cuts out the blank lines exactly.
- **Keeps the picture's shape** on every display, with black borders where it doesn't fit.
- **Switches the display** to a resolution and refresh rate of your choice for 1080p 3D and for 720p 3D, and back afterwards.
- **Even playback.** Every picture gets the same time on screen, however unevenly the frames arrive, and also when the display's refresh rate doesn't match.
- **Plays the card's sound** on Windows' default speaker, in time with the picture.
- **Overlay** with measured frame rates, latency, and lost, skipped and uneven frames.

## Requirements

- Windows 10 version 1809 or later
- A DirectX 11 GPU
- For LeiaSR output: a LeiaSR display and its [runtime](https://github.com/LeiaInc/LeiaSR-Runtime/releases). The program uses the interface of SDK 1.39 when the runtime has it, and the older one otherwise.
- For DisplayXR output: the [DisplayXR](https://github.com/DisplayXR/displayxr-runtime/releases) runtime, set as the active OpenXR runtime

These are two separate outputs, and neither stands in for the other. While playing, the window and the overlay show the version of the runtime that is in use. DisplayXR does its work inside this program, so its service doesn't have to run.

Everything else works without these.

## Usage

1. Start `3DConsoleBridge.exe`. It picks the capture card by itself.
2. Pick the output mode and display. A display that is far wider than normal, such as AR glasses in 3D mode, is picked automatically, your own choice is remembered, and LeiaSR and DisplayXR find their own display.
3. Press **Start**.

If a game is ever detected wrongly, press **1**, or choose the input type under **Advanced**.

| Key | Action |
|---|---|
| `1` | Show the opposite of what was detected (2D/3D), until the console next changes |
| `2` | Overlay on/off |
| `Esc` | Stop |

The mouse pointer disappears from the picture after two seconds without moving.

### Sound

The sound of the capture card is heard on the speaker that is the default one in Windows, also when that changes. It waits for the picture, and follows the small difference between the clocks of card and speaker without gaps. A speaker that adds delay of its own, such as a Bluetooth one or a TV, can be corrected with **Advanced > Sound offset**. If Windows blocks the sound, allow desktop apps to use the microphone in its privacy settings: to Windows, a capture card is one.

### Stutter and lost frames

Press **2** for the overlay. In 3D it floats slightly in front of the picture, by as much as you choose with **Advanced > Overlay pop-out**. All rates in it are measured. **Frame size** is what the console sends, if the card runs our firmware, and otherwise what the card delivers. The display's rate comes from timing its refreshes, because Windows only reports what it was asked for. **Latency** is the time from the card handing over a frame until the refresh that shows it.

While the console sends nothing, such as when a game switches the mode, the overlay says "no signal" and none of the counters below move. Everything is measured anew after that, which takes about 3 seconds.

- **Lost frames**: the card's own timestamps have a gap, so the frame never reached the PC. Look at the USB port, cable or firmware.
- **Skipped frames**: the frame arrived, but was never shown. Counted from two seconds after the start or a switch of the display.
- **Missed refreshes**: this PC was too late for a refresh of the display.
- **Uneven frames**: a frame stayed on screen for a longer or shorter time than it should. This is what stutter looks like, also when no frame is lost.

`3DConsoleBridge.log` lists every uneven frame with its time and cause, and every change of these numbers.

Consoles send films at 23.976 and games at 59.94 frames per second. The best refresh rate is an exact multiple: 23.976, 47.952, 71.928, 95.904 or 119.88 Hz for films, and 59.94 or 119.88 Hz for games. The program lists the rates that the display itself reports, because Windows leaves out one of two close ones such as 71.928 and 72 Hz. Where the display turns out to run at another rate, the window says so and the list shows the real one.

At any other rate, some frames would have to stay for one refresh longer than others. Instead, the refresh in which one frame ends and the next begins shows a mix of both, so each gets exactly its time. This starts by itself about ten seconds after the picture appears, for films and games alike, when the measured rates don't match and there are at least two refreshes per frame. It adds up to one refresh of delay. **Advanced > Blend for even motion** turns it off.

To keep the delay short, no finished frame waits for the display, and each one is chosen halfway to the refresh that shows it. A PC that can't keep up with that does it earlier, and if refreshes are still missed, the program works one refresh ahead. That adds one refresh of delay, which is included in **Latency**.

### When the picture stops

If the stream breaks, the program keeps the last picture and opens the card again. If a full-size 3D format gives no picture after two tries, it uses 1920x1080 instead until you press Start again. It stops with an error code only after five failed tries in a row.

`3DConsoleBridge.log`, next to the program (or in the temp folder), lists the card's formats and every error of the last run. Only one program can use the card at a time, so close the Windows Camera app, OBS and ShaderGlass first.

## How detection works

HDMI frame packing puts a blank band between the eyes: 45 lines of 2205, or 30 of 1470. That is 1/49 of the height either way, and stays 1/49 when the card scales the picture. Ten times a second the program looks for that band and checks that the pictures above and below it are the same scene, shifted sideways. Side-by-Side and Top-and-Bottom have no band, so there the halves have to match much better than the picture matches itself at a wrong position. A black or nearly empty screen changes nothing.

With [open-ms213x](https://github.com/columna1/open-ms213x) firmware the program also asks the card what the console is sending, and switches the capture resolution to match.

### Lines next to the blank band

The program cuts the 45 (1080p) or 30 (720p) blank lines exactly. Some cards scale the picture a little, which mixes the band into the lines next to it. The program looks for such lines in the picture itself, twice a second, and covers them with the next clean one. **Advanced > Edge at the band** overrides this.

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
