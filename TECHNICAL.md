# Technical notes

How the firmware and the program of 3DConsoleBridge work, what was found out along the way, what did not work, and why the current solutions were chosen. For setup and use, see the [README](README.md).

Statements are marked where it matters:

- **Measured**: seen on a real card or in the logs of a real PC, with the numbers given.
- **Calculated**: follows from known timing. Not seen directly.
- **Simulated**: seen in a test with an artificial card, display or clock. Not seen on real hardware.
- **Assumed**: the likeliest explanation, not proven.

## Contents

- [Firmware](#firmware)
  - [Goal](#goal)
  - [The two chips](#the-two-chips)
  - [Base](#base)
  - [Built-in EDID](#built-in-edid)
  - [Why 2206 lines and not 2205](#why-2206-lines-and-not-2205)
  - [The 2048-line limit](#the-2048-line-limit)
  - [MS2130: keeping the output in step](#ms2130-keeping-the-output-in-step)
  - [MS2130S: overtaking the input](#ms2130s-overtaking-the-input)
  - [The test builds](#the-test-builds)
  - [What did not work, and why](#what-did-not-work-and-why)
  - [Tests of the released versions](#tests-of-the-released-versions)
  - [Open questions](#open-questions)
  - [Status pages for programs](#status-pages-for-programs)
  - [Version 1.1](#version-11)
  - [Version 1.1.1](#version-111)
  - [Flashing and rescue](#flashing-and-rescue)
  - [Building and testing](#building-and-testing)
- [Software](#software)
  - [Goal](#goal-1)
  - [The path of a frame](#the-path-of-a-frame)
  - [Capture](#capture)
  - [Finding out what the console sends](#finding-out-what-the-console-sends)
  - [Cutting at the band](#cutting-at-the-band)
  - [Refresh rates](#refresh-rates)
  - [Even playback](#even-playback)
  - [LeiaSR](#leiasr)
  - [DisplayXR](#displayxr)
  - [Other outputs](#other-outputs)
  - [Sound](#sound)
  - [Recording](#recording)
  - [Overlay and log](#overlay-and-log)
  - [When the card disappears](#when-the-card-disappears)
  - [When the display restarts](#when-the-display-restarts)
  - [Only one copy](#only-one-copy)
  - [Which graphics card draws](#which-graphics-card-draws)
  - [Portable](#portable)
  - [What did not work, and why](#what-did-not-work-and-why-1)
  - [Open questions](#open-questions-1)
  - [Not tested](#not-tested)

---

## Firmware

This part describes the firmware for the MS2130 and MS2130S capture cards: what the chips do, what stood in the way of full
3D capture, what was tried, and why the released version works the way it does.

All measurements come from one MS2130 card and one MS2130S card.

### Goal

HDMI 1.4 sends 3D as *frame packing*. Both eyes travel in one tall frame at full resolution, with a band of blank lines
between them:

| 3D mode | Left eye | Band | Right eye | Lines in total | Whole HDMI frame, with blanking |
|---|---|---|---|---|---|
| 1080p, 23.976 Hz | 1080 | 45 | 1080 | 2205 | 2750 x 2250 |
| 720p, 59.94 or 60 Hz | 720 | 30 | 720 | 1470 | 1650 x 1500 |

A capture card with its original firmware offers no such sizes to the PC. A changed EDID makes the console send 3D, but the
card then scales the tall frame down to a normal size such as 1920x1080 and most of the detail is gone. The goals were:

- deliver every eye at its full size, in uncompressed YUY2,
- keep the source's own rate, such as 23.976, 59.94 or 60 Hz,
- lose no frames,
- keep all normal sizes, so that OBS and other programs work as before.

### The two chips

| | MS2130 | MS2130S |
|---|---|---|
| USB ID | `345f:2130` | `345f:2132` |
| Processor | 8051 | 8051 |
| Firmware image | about 63 KB | 98,356 bytes, with a 48-byte header and two checksums |
| USB ID in the ROM loader | `534d:2130` | `345f:0001` |

Both have an HDMI receiver, a scaler before and one after a frame buffer in SDRAM, and a USB 3.0 controller. The 8051 only
sets these blocks up and keeps their timing in step. It never touches the video data. The register maps and the timing of
the two chips differ, so each card needs its own image. The images must never be swapped.

The path of a frame:

```
HDMI in -> scaler -> SDRAM frame buffer -> scaler -> output timing -> USB packets -> PC
```

Two things in this path decided almost everything below: how many lines the frame buffer can hold, and whether the
output stays in step with the input.

### Base

The firmware is a set of changes to [open-ms213x](https://github.com/columna1/open-ms213x) (MIT licence, C for the SDCC
compiler), which replaces the original firmware of both chips completely. It already handled HDMI, USB video, sound and the
normal sizes. The alternative was [libre213x](https://github.com/libre213x/libre213x) (GPL-2.0). Its documentation was used
for facts about the chips and the flashing protocol, but none of its code was used.

The changes in short:

- two new sizes for frame packing, `1920x2206` at 24 fps and `1280x1470` at 60 fps, in YUY2 over USB 3.0 only,
- inputs of up to 2205 lines (the limit was 2160),
- the 3D EDID built in,
- a way around the 2048-line limit on both chips,
- steadier output timing for frame packing on both chips,
- since version 1.1: some later fixes from open-ms213x, see [Version 1.1](#version-11),
- status pages that tell the PC what the card is really doing.

"24" and "60" are only the names of the modes. The output follows the source, so the PC gets 23.976 fps, for example, and 59.94 from a PS3 or 60 from an Xbox 360.

| Size | Data rate (calculated) |
|---|---|
| 1920x2206 at 23.976 fps | 203 MB/s |
| 1280x1470 at 59.94 fps | 226 MB/s |

This fits USB 3.0 but is far too much for USB 2.0, which is why the 3D sizes are missing there. 3DConsoleBridge warns about that, see [USB speed](#usb-speed).

### Built-in EDID

A console only offers 3D if the display's EDID announces it. The 3D EDID used to be a separate file that had to be written
to the card. It is now part of the firmware, byte for byte the same data (monitor name `NTM-3D`). It announces frame packing,
top-and-bottom and side-by-side 3D. The unused zeros at its end and the last checksum are left out of the image and added
when the card starts, to save space.

### Why 2206 lines and not 2205

The HDMI frame has 2205 lines, and the first test build offered exactly that. Windows is the reason for the extra line:

- **Measured:** Media Foundation, the Windows video interface, listed 1920x2205 but ended the stream at once with error
  `0x80070491`. This was the same in all four variants tried on the MS2130S.
- **Measured:** the same data under an even height (960x4410) opened and played.

So the 1080p 3D size is 1920x2206: 2205 lines from the source and one black line at the bottom. The source lines are not
stretched to fill 2206. 720p 3D has 1470 lines, which is even already.

### The 2048-line limit

Both chips count the lines of a stored frame with 11 bits, so they can only tell 2048 lines apart. A 1080p 3D frame has 2205.

- **Measured, both chips:** with all 2205 lines stored, output line 2048 + n shows line n again. The last 157 lines of the
  right eye showed the top of the left eye. On the MS2130S the difference between those lines and the first ones was exactly 0.
- **Calculated, MS2130:** there is a second limit. At full width, 2205 lines need 2,116,800 memory words, and the buffer has
  2,097,152.

The released firmware therefore stores 1080p 3D in **2046 lines** and enlarges it to 2205 again on the way out, on both cards.
The cost is a slight vertical softening, and one or two blurred lines at the edges of the band. The full width of 1920 pixels
is kept. 720p 3D and all normal sizes stay below 2048 lines and aren't affected.

3DConsoleBridge finds the blurred lines at the band in the frame itself and hides them, see [Cutting at the band](#cutting-at-the-band).

The card also reports whether the frame is 1:1, on status page 18, for programs that want to know.

Several ways to keep every line exact were tried first. They are described below. All of them lost frames or damaged the
frame, and a steady picture was more important than the last bit of vertical sharpness.

### MS2130: keeping the output in step

The MS2130 has a *genlock*: the firmware measures when input and output frames start and adjusts the length of each output
frame, so that the output runs at exactly the input's rate and a fixed time behind it. For 1080p 3D there is only room for one
frame in the buffer, so the output has to stay behind the input all the time without falling a whole frame behind.

Up to build 5, one input time that looked wrong made the output jump to a new position, and coming back cost a whole
frame. The released firmware ignores a doubtful time and keeps the output as it is. Only when the output looks too early eight times in a
row does it jump. An output that is late catches up in small steps.

**Measured** after that change, with a 1080p 3D film: 4704 frames in a row (196 seconds) at 23.976 fps, none missing. The card's own
counters agreed: 4704 outputs, no jumps, no doubtful times. As no doubtful time came up in that run, it shows that the output is steady, but not
how much of that is due to this change. Build 5 had lost one frame in five seconds at the same size.

### MS2130S: overtaking the input

The MS2130S works differently. Its output starts by itself when the first visible input line arrives, and then runs slightly
faster than the input, so that it is always finished in time for the next frame. The base firmware used a margin of 1.6 %. That is
fine for 2D, where each frame is followed by a pause of blank lines. Frame packing has almost no pause: 2205 of 2250 lines are visible.

- **Measured** in build 9: the output overtook the input near the bottom of the frame. From about line 2098 on, the last
  lines came from the previous frame, and the exact place moved from frame to frame. That looked like flicker at the bottom of the right eye.
- **Calculated** from the same timing: overtaking at line 2150 for build 9, which fits the measurement. For builds 6 and 7
  the same calculation gives line 1281, so most of the right eye would have been one frame old. This was not seen directly.

The released firmware runs only 1.2 % faster and starts the frame 38 lines after the output's sync signal instead of 20:

| Mode | Output timing | Distance to the input at the last line (calculated) |
|---|---|---|
| 1080p 3D, build 7 | 1.6 % faster, 20 lines | overtakes at line 1281 |
| 1080p 3D, released | 1.2 % faster, 38 lines | 223 microseconds behind (149 with the scaler's delay) |
| 720p 3D, before | 1.6 % faster, 15 lines | overtakes at line 961 |
| 720p 3D, released | 1.2 % faster, 24 lines | 75 microseconds behind |

A test in the source checks this for every line of both 3D modes. The fault does not apply to the MS2130, whose output runs at
exactly the input's rate. That is a conclusion from its code, not a separate measurement.

### The test builds

Each run was made with a small test program that opens the card, watches the timestamps of the frames and saves a frame.
"Missing" counts frames that never arrived.

| Build | Card | What was new | Result |
|---|---|---|---|
| 1 | MS2130 | 1920x2205 and 1280x1470 | The card locked to 1920x2205 at 23.975 Hz. The capture program stopped when 3D started. |
| 2 | MS2130 | 1920x2206, built-in EDID | 240 frames in 10 s, none missing. The bottom 157 lines repeated the top. |
| 3 | MS2130 | Stored in 2046 lines | Both eyes complete, but about 1.5 lines too low, with a thin green line from the band. |
| 4 | MS2130 | Position corrected | Correct position. An attempt to join two half frames gave no frames at all. |
| 5 | MS2130 | One eye per frame, 1920x1088 at 48 fps | 38.76 instead of 47.95 fps, 46 gaps in 10 s. Dropped. |
| 6 | MS2130 | Doubtful input times ignored | **4704 frames, none missing. Released as 1.0.** |
| 6 | MS2130S | First run on this card | Same 2048-line fault. 17 gaps in 4672 frames. |
| 7 | MS2130S | 2046 lines; also a path without the buffer | 2046 lines: 2355 and 2352 frames, none missing. Without the buffer: 783 gaps in 3718 frames. |
| 8 | MS2130S | All lines, read in longer rows | Scrambled in all eight variants. Dropped. |
| 9 | MS2130S | All lines, buffer used as a ring | Lines exact, but 114 gaps in 7710 frames, and old lines at the bottom. Dropped. |
| 10 | MS2130S | 2046 lines with the new timing | **7832 frames, none missing. Released as 1.0.** |

### What did not work, and why

**One eye per frame (build 5, MS2130).** Each eye was sent as its own frame, 1080 exact lines without the band, at twice the
rate, with a marker below it for left and right. This would have avoided the 2048-line limit. But the output lost its place
61 times during the test, whole pairs of frames went missing, and the lines were shifted. **Assumed:** the chip has
to read the one stored frame in two parts at exactly the right moments, and the timing control could not keep that steady.

**Joining two half frames (build 4, MS2130).** The idea was to send the frame in two reads, each below 2048 lines, as one USB
frame. **Measured:** a new start address for the buffer only counts from the next output frame, and none of
the three ways tried to join the halves, with or without a sync signal between them, brought a single frame to the PC.

**Cutting out the band in the card.** This would need the same two reads per frame, so it was not possible either.
3DConsoleBridge cuts the 45 or 30 lines instead, which costs nothing.

**Bypassing the frame buffer (build 7, MS2130S).** All 2205 lines arrived exactly. But about one frame in
five was lost (18.97 fps instead of 23.976). **Assumed:** without a buffer, nothing evens out the timing between HDMI and USB.

**Reading in longer rows (build 8, MS2130S).** The frame was stored line by line and read back as fewer, longer rows, to stay
below 2048. The result was scrambled in all eight variants. **Measured** on the way: register `0xF597` sets the row
length for writing *and* reading, so the two can't differ. `0xF599`, which was expected to set one of them, had no effect.

**Using the buffer as a ring (build 9, MS2130S).** Buffer addresses start again from zero after 2,097,152 words (8 MB). With rows
of the right length, line 2048 follows line 2047 without a seam, and all 2205 lines came through exactly. This was the closest
attempt. It failed on two counts: the overtaking described above, and 114 missing frames in one five-minute run. The first could
be fixed, the second could not be explained.

**The MS2130S also captures 4K, so why is this hard for it?** Its 4K modes avoid the problem. They either send the input straight to the JPEG
encoder, past this buffer, or store 1080 lines and enlarge them. Neither gives 2205 exact lines in uncompressed form.

### Tests of the released versions

These counts are from version 1.0. A test build of version 1.1 was counted in 1080p 3D: 7872 frames on the MS2130 and 7904 on the MS2130S, none missing.

| Input | MS2130 | MS2130S |
|---|---|---|
| 1080p 3D | 4704 frames, none missing | 7832 frames, none missing |
| 720p 3D | works | 19,798 frames, none missing |
| 720p 2D, captured at 1920x1080 | works | 19,771 frames, none missing |
| 1080p 2D | works | 84 seconds, none missing (counted by 3DConsoleBridge) |

In the 720p 3D run, 2000 frames were identical to the one before. **Assumed:** the game drew fewer than 60 new frames per second in 3D. The
2D run of the same game had no identical frames, and no frame was missing in either run.

### Open questions

- **Gaps every two seconds.** In builds 6 and 9 the missing frames of the MS2130S lay on a strict grid of 2.0125 seconds. Build 7 and the
  released version have none. Nothing in the firmware or the test program runs at that interval, and the cause was not found.
- **Lost frames on a second PC.** The same MS2130S with the released firmware lost single frames there: 35 in two minutes of 720p 2D, 8 in
  four minutes of 720p 3D and 2 in 76 seconds of 1080p 2D. On one PC it lost none. With version 1.1, five minutes of 720p 3D on the second PC had
  6 gaps on the MS2130S and 1 on the MS2130. **Assumed:** the USB port or cable of the second PC.
- **USB connection lost once.** On that second PC the MS2130S dropped off USB once, 74 seconds into a 1080p 3D film, and was back after 11 seconds.
  **Measured:** the firmware kept running, so it had neither crashed nor lost power. **Assumed:** the USB connection was the cause. AR glasses were connected to the
  same PC over USB-C. The slow return may be the firmware's: when the PC reset the connection in the middle of a control request, version 1.0 didn't cancel
  that request, and this could block the next ones. This was found by reading the code and was not reproduced. Version 1.1 has a fix for it.
- **Exact lines.** No way was found to deliver all 2205 lines unscaled without losing frames. It has not been shown to be impossible.
- **Right eye slightly low in 1080p 3D.** Storing 2205 lines in 2046 and enlarging them again leaves the picture about 0.07 % too tall, so the right eye, which is
  the lower one, ends up 0.7 to 0.9 lines too low. **Measured** on both cards, in 1.0 and 1.1. A test build that stored all lines had 0.02. 720p 3D is not scaled and has no offset.
  3DConsoleBridge makes up for most of it since version 1.1.2, see [Cutting at the band](#cutting-at-the-band).

### Status pages for programs

Programs read the card's state over USB HID (report ID 1, command `0xA1` and a page number), while video is running.

| Page | Contents |
|---|---|
| 0 | Input state, the real size of the HDMI input and its colour space. This is how 3DConsoleBridge knows that 3D has started. |
| 1 | How long a frame of the HDMI input takes, in steps of 1 / 24 MHz |
| 3 | The size and rate being sent: 21 = 1920x2206, 22 = 1280x1470 |
| 13 | More about the HDMI signal, such as the bits per colour |
| 15 | Whether there is a signal that the card can't show |
| 17 | Transmission errors on the HDMI cable, per colour channel |
| 18 | Size and position of the image within the frame, and whether it is 1:1 |
| 19 | MS2130 only: counters for input and output frames, jumps and doubtful times |

On the MS2130, a read takes time away from the timing control, so a program should not ask more than about once a second for long.

Command `0xA2` reads and changes settings. Key 1 is the latency of the MS2130: 0 = tear-free, 1 = low latency. It is forgotten when the card is unplugged.

### Version 1.1

Both images now come from the same source. The 3D sizes are the same as in 1.0. New are:

- **MS2130S: one check per flash.** Version 1.0 marked itself invalid at every start until USB had worked for 3 seconds, so unplugging the card too soon meant
  flashing it again. Version 1.1 does this only at the first start after a flash and then leaves a mark in the flash. That also ends the erasing and writing of a part
  of the flash at every start. **Measured:** a card that was unplugged again after a short time started normally.
  If a firmware with the mark hangs before USB works, its watchdog is meant to make it invalid again (**Simulated**). That can't help if it hangs before the watchdog runs.
- **MS2130S: restart after a flash.** The jump into the ROM is made from a fixed address with a fresh stack.
- **USB reset.** A reset by the PC in the middle of a control request now cancels that request.
- **Signal changes.** The card tells the PC to drop a frame that was cut off by a signal change. The MS2130 also shows black while the source changes its mode, as
  the MS2130S already did.
- **Wrong size at the start.** Right after a signal change the card can measure a few lines too many, such as 1473 instead of 1470. If the picture was set up at that
  moment, it stayed slightly squeezed, with green lines at the bottom, until the stream was opened again. **Measured** once on an MS2130 with a test build of 1.1; the same code was in 1.0.
  The firmware now compares ten times a second and sets the picture up again, at most three times per signal. Status page 13 counts it in its last byte.
  **Simulated:** the fault and its repair. On real cards the count was still 0 after 19 changes to 720p 3D.

All but the last come from later versions of open-ms213x. The changes there to the timing of tear-free and low-latency output were left out, because they
touch the code that keeps 3D free of lost frames.

### Version 1.1.1

One fault of 1.1 is fixed on both cards: after a signal change the picture could flash and stay black nearly all the time.

Between two of its checks ten times a second, the firmware looks at the input more often and shows black when the size differs, because the console is then changing
its mode. In 1.1 this fast look compared the width in clocks of the HDMI link, and the slower check compared it in pixels. With 12-bit colour, 1920 and 1921 clocks are both
1280 pixels. If the first reading after a signal change was one clock too high, the slower check never corrected it, and the fast look made the picture black again
every time. Both compare pixels now.

**Simulated:** with the code of 1.1, the picture was black 99 % of the time until the next signal change. With 1.1.1 it isn't. **Assumed:** this is what was seen once on an MS2130 with 1.1
in 720p 3D. It went away after switching to 2D and back.

### Flashing and rescue

Flashing can leave a card permanently unusable, and nobody can promise that it won't. Read the warning in the README first; the
exact commands are there too. The points that explain them:

- **One tool for both cards.** The included tool finds the card, saves the firmware in its flash, writes the new one and reads it back to compare. The
  old firmware is read twice, and the saved file is read back too. If any of that doesn't match, nothing is written. This happens at every flash, whatever firmware is on the card.
  A backup never overwrites another file, and the same firmware is saved only once. In recovery mode, or when an earlier flash of the custom firmware broke off, there is no valid firmware to save, and the tool goes on without a backup. The original firmware belongs to the card's maker and can't be offered for download, so the backup is the way back.
- **The right image.** The tool compares the USB ID in the image with the card's and refuses a wrong one.
- **The original MS2130S firmware on Windows.** It has three HID reports of 8, 63 and 4095 bytes, and Windows wants every buffer to be as long as the
  longest. The tool only knew short reports at first and did not find the card. It now sends its 8-byte commands in a 4096-byte buffer with zeros behind them, the
  method of [`ms213x_flash`](https://github.com/steve-m/ms213x_flash) (MIT licence). In a simulation with the original firmware file, both tools sent the same write commands,
  apart from filler bytes that the card doesn't use. **Measured** on a real card: the original firmware was put back, read, saved and replaced again without an error.
  Backup, writing and checking took 114 seconds together.
- **Five seconds.** After a flash, the MS2130S firmware is only marked valid once USB has worked for 3 seconds. If the card is unplugged earlier, it starts in its
  ROM loader next time and has to be flashed again. In return, a firmware that doesn't start can be replaced over USB. When the tool restarts the card itself, it
  waits for the mark (the step "Start"). In version 1.0 this applied to every start.
- **After an interrupted write.** Leave the card plugged in and run the tool again. The old firmware keeps running in the card's memory until it is
  unplugged. On the MS2130, the header is written last, so a half-written image isn't started. The original firmware of the MS2130S is given
  the pages in order, with the checksums at the end. **Assumed:** its ROM checks them and refuses a half-written image. A card that comes back as its ROM
  loader ("recovery mode" in the tool) can be flashed again with the board named: `-b ms2130` or `-b ms2130s`. **Measured** on an MS2130 on Windows. On the MS2130S this was only simulated.
- **The MS2130's ROM loader after a broken write.** **Measured:** it doesn't reset its byte count when a new page starts. After a write that broke off, every later page
  landed 144 bytes too far, so the card could not be flashed. The tool now finds out the leftover count and clears it first, and compares every page it has written. That brought the card back.
- **Last resort.** If the card doesn't appear at all, holding pin 2 (data out) of the flash chip to ground while plugging it in should bring up
  the ROM loader. This is known from others and was not needed or tried here.
- **For developers:** with the original MS2130S firmware, and in the ROM loader `345f:0001`, a HID report with any ID other than 1 can write to
  the flash, according to the libre213x documentation. Tools must only send report ID 1.

### Building and testing

The firmware is built with SDCC 4.6.0 from open-ms213x commit `2d1ccf3f0bed` plus one patch for both cards. The 8051 allows few luxuries:
no floating point, no recursion, and a very small stack.
The worst case is 61 of 140 bytes on the MS2130 and 63 of 159 on the MS2130S.

Before each test on a card, the code ran through simulated tests on a PC: timing and memory use of every size, the genlock with false input times,
the USB descriptors, the flash tool and a simulated start of the MS2130S. These tests catch mistakes in the calculation. They could not find the
2048-line limit, the refused odd height or the overtaking, because those come from the hardware or from Windows. After each finding, the simulated tests were
extended where possible.

---

## Software

This part describes 3DConsoleBridge, the Windows program: how a frame gets from the capture card to the display, what
stood in the way of even playback, what was tried, and why it works the way it does now.

The measurements come from two PCs. One PC has a glasses-free 4K display that works with LeiaSR and DisplayXR. A second PC
is a laptop with AR glasses of 3840x1200.

### Goal

The program replaces 3DConsoleBridge-SR and 3DConsoleBridge-AR. It should

- find out by itself whether the console sends 2D or 3D, and in which layout,
- show both eyes at full size on glasses-free displays, AR glasses and 3D screens,
- show every frame for the same time, with none skipped,
- keep the delay short,
- show only values that were really measured,
- contain nothing that is made for one particular display, card or refresh rate.

### The path of a frame

```
card -> Media Foundation -> copy on the GPU -> queue -> choose and draw one per refresh -> output
                                    |
                                    +-> small grey copy -> 3D detection
```

| Part | Source files |
|---|---|
| Capture, queue, lost frames | `Capture`, `Pacing.h` |
| 3D detection | `StereoDetector`, `BandEdge.h` |
| Questions to the card | `SignalMonitor`, `CardStatus.h` |
| Drawing and output | `Renderer`, `Shaders.h`, `LeiaWeaver`, `DisplayXr` |
| Refresh rates | `VBlankTimer`, `Edid.h`, `ScreenMode.h` |
| Sound | `Sound`, `SoundBuffer.h` |
| Window, overlay, everything together | `App` |

Capture runs in Media Foundation's own threads and delivers frames as they come. One thread draws, and wakes once per
refresh of the output display. Sound and the timing of the display each have a thread of their own. All decisions about timing are plain
C++ in header files without Windows code, so the tests can run them against recorded or invented timings.

### Capture

The card is opened with Media Foundation's asynchronous source reader. Windows converts YUY2 to RGB on the GPU, and the
program copies each frame into a texture of its own, because Media Foundation reuses its textures as soon as a sample is released.
Six textures are enough: one on screen, four waiting, one being written.

These sizes are used:

| Console sends | Opened as |
|---|---|
| 1080p 3D (frame packing) | 1920x2206 at 24 fps |
| 720p 3D (frame packing) | 1280x1470 at 60 fps |
| 2D | 1920x1080 at 60 fps |

With other firmware these 3D sizes don't exist. The card then squeezes the tall frame into 1920x1080, and the program takes it from
there. If a 3D size gives no picture after two tries, it also goes back to 1920x1080.

#### USB speed

A USB 3.0 card in a USB 2.0 port, or on a bad cable, still works, but without the 3D sizes. So the program finds the USB port that the card is
plugged into, checks that the vendor and product there are the card's, and asks the hub whether that connection runs at USB 3 speed. If it doesn't, the window says so.
If any of these steps fails, the speed counts as unknown and there is no warning. The speed is also in the debug log. If the card comes back at another speed, its list of
formats is read again.

#### Windows' own frame rate conversion

This was the most important find. The video processor that Windows puts in to make RGB frames also converts the frame rate
to what the format *promises*. The 3D format promises 24 fps, but the film comes at 23.976.

- **Measured:** one extra copy of a frame every 41.7 seconds, which is exactly the difference between the two rates. It looked
  like a small stutter at regular intervals.
- The same conversion filled gaps with copies, so frames that the card had lost couldn't be counted.

It can be turned off with the attribute `MF_XVP_DISABLE_FRC` on the video processor inside the source reader.
**Measured** on both PCs: Windows accepts it, and the regular stutter is gone.

#### Counting lost frames

The card stamps every frame with a time. A gap of two intervals between two stamps means that one frame never reached the PC. The
interval is taken from the stamps themselves, because the format's rate is only a promise: in 1080p 2D the same format
carries 60, 50 or 24 fps.

**Measured:** the second PC lost single frames (8 in about four minutes of 720p 3D), while the first PC lost none with the same card. **Assumed:** its USB port or cable is the reason, not the card.

#### No signal

**Measured:** without a signal, the MS2130S doesn't stop. It sends about 5 to 8 frames per second. These went into the average of
the frame rate, which then took up to 30 seconds to recover, and every gap was counted as lost and uneven frames.

A gap of a quarter of a second, or two gaps in a row of more than a tenth, now means "no signal". The slowest video leaves
only 42 milliseconds between frames, so a few lost frames are not mistaken for it. After ten frames at normal speed
the signal counts as back, and everything is measured anew.

**Measured:** the first moments after a start are uneven, too, and gave wrong values. In one start, 24.085 fps was measured for a 23.976 film, which
switched blending on for half a minute. After a start, a new mode or a lost signal, nothing is therefore shown, counted or decided for 3 seconds, and
a measured rate that isn't a usual video rate is only believed after 25 seconds. If the card reports the rate itself, that one counts from the start.

The card reports more about it: whether there are +5 V, whether there is a clock, and whether a size is unsupported. That is in the debug log only, because a splitter gives +5 V
even when no console is connected to it.

#### Colours

**Measured:** the band that consoles send as zeros in YCbCr always arrives as 0, 77, 0 in RGB, on both cards and both PCs. So Windows decodes every frame as BT.709. That is right
for YCbCr in HD, which the card passes on as it is. But the card turns RGB into BT.601, and video below 720 lines is BT.601 as well. **Calculated:** colours were up to 28 of 255 off there.

Since version 1.2.0 the program asks the card what the console sends, and for these signals the shader undoes BT.709 and applies BT.601. Recordings get the same colours.

#### Low latency

The MS2130 normally finishes a frame in its memory before it sends it. In low latency it sends the frame while the next one comes in, one frame earlier. The MS2130S has no such setting and always
works that way. The developer of open-ms213x measured 16.6 ms instead of 33.3 in 1080p at 60 fps.

Since version 1.2.0 the program turns it on while playing, and sets the card back when it stops, so OBS and others get the card as it was. 1080p 3D fills the memory with one frame, so nothing is gained there and the
program leaves it tear-free. **Simulated** with the firmware's own code: in every 2D mode from 23.976 to 60 fps and in 720p 3D, sending stays at least 0.2 ms behind the incoming lines, so no frame is torn.

### Finding out what the console sends

There are two sources, and the program uses both.

**The card.** With the [firmware](#firmware) described above, the card reports the size of its HDMI input over a USB HID channel. This is certain
knowledge: 1920x2205 and 1280x1470 can only be frame packing. The program asks once per second, and five times per second for the short time until it knows the frame rate. It used to ask eight times
per second. That was reduced to keep the USB cable free for video, but it was not proven to have caused lost frames.

**Measured:** for up to about two seconds after a change, the card reports sizes that don't exist, such as 2880x1080 or 1920x720. A size is
therefore shown only after it has stayed for 2.5 seconds, and the program switches the capture size only after half a second.

**The picture.** Cards with other firmware don't answer, and side-by-side or top-and-bottom games look like ordinary 2D to any card. So
ten times per second a grey copy of 192x294 pixels is examined:

- *Frame packing* has a band between the eyes of 45 in 2205 or 30 in 1470 lines. Both are exactly 1/49 of the height,
  at any scale. With 294 rows, the band is exactly 6 rows and each eye 144. If the band has one flat colour, and the
  parts above and below it show the same scene, it is frame packing.
- *Side by side* and *top and bottom* have no band. The two halves have to match block by block, with a small shift
  sideways. A picture with much repetition also matches itself, so the match has to be clearly better than the same
  test at a deliberately wrong position.
- A black or nearly empty picture decides nothing. The last answer stays.

A new answer has to come several times in a row before it counts: twice for frame packing, eight times for the
layouts without a band. Key `1` overrides the detection until the console changes something.

### Cutting at the band

The 45 or 30 lines are cut exactly, in the shader, at 24/49 and 25/49 of the height. Older versions had a setting to align the eyes by hand.
It became unnecessary as soon as the complete frame arrived.

The lines right next to the band can be mixed with its colour, because the card stores 1080p 3D in fewer lines and enlarges them
again. **Measured:** 0 to 2 lines above the band and 0 to 3 below it, depending on the firmware build. The number isn't fixed in the program. Twice a second it
reads eight lines on each side of the band and compares each with its neighbour. A mixed line lies between the band's colour
and the next line. Lines that are found mixed three times in a row are covered with the next clean one.

Consoles often send the band as YCbCr 0,0,0, which shows as dark green. The three looks took about 1.5 seconds, and until then a thin green
line could be seen at the edge of an eye. A band with a colour can't be a border of the game, so one look is enough there. It is taken at the
first frame after a switch. The green can be missing in the first frames, so the program keeps looking for up to two seconds, and covers
eight lines on each side meanwhile.

A first version decided this by the model of the card. That was dropped, because it would have been wrong for the next firmware.

Some Xbox 360 games draw a black border of their own around both eyes. Next to the band it looks just like mixed lines, and an earlier version covered it there, in
one eye only. **Measured** in one game: about 3 lines at the top and bottom of each eye. Now each edge at the band is compared with the outer edge of the other
eye, which the band can't have touched. If the black lines are there too, they belong to the game and stay.

Storing 2205 lines in 2046 also makes the frame come back about 0.07 % too tall, which adds up to nearly one line at the second eye.
**Measured** in 1080p 3D: the right eye was 0.87 lines too low on the MS2130S and 0.72 on the MS2130. The card's status page 18 says whether
it stores the frame line by line. If it doesn't, the program cuts the right eye one line later, which leaves 0.11 and 0.28 lines. 720p 3D is
stored line by line and had no offset.

### Refresh rates

#### Why the exact rate matters

Films run at 23.976 fps. On a display with 71.928 Hz, every frame gets exactly three refreshes. On one with 72.000 Hz, one
frame every 14 seconds gets a fourth. At 60 Hz, frames get two or three in turn, which is visible all the time.

#### Windows doesn't list all of them

**Measured:** no single source is complete. On the 4K display:

| Source | Rates at 3840x2160, in Hz |
|---|---|
| DXGI | 120, 59.94, 59.997, 119.88, 164.975 |
| The monitor's EDID | 59.997, 164.975 |
| Windows' list of display modes | 60, 59.94, 120, 119.88, 165 |

The AR glasses have both 71.928 and 72 Hz, and both 95.904 and 96 Hz in their EDID, but Windows offers only one of each pair. The program
therefore joins all three lists.

To set a rate that Windows leaves out, the program asks `SetDisplayConfig` for exactly that rate. **Measured** on the glasses: passing the
monitor's own timing along was refused with error 1610. The same request without the timing was accepted, and the display
then ran at 71.928 Hz. The program tries both, because other graphics drivers may differ.

#### The reported rate can be wrong

**Measured:** after the request above, Windows kept reporting 72.000 Hz while the display really ran at 71.928 Hz. In other cases it
reports the rate that was asked for, whatever the display does. So a thread waits for each refresh of the display and notes the time. The rate is the frequency that fits all of
these times best. It tolerates late and missing wake-ups, while simple counting would go wrong at the first one. The first
result is there after about 5 seconds. **Measured:** 119.879 Hz where Windows says 119.880.

#### Auto match

For 2D, 1080p 3D and 720p 3D, Auto match picks the display mode, unless "Same as desktop" or a fixed one is chosen:

1. The size is the monitor's own from its EDID, or the current one if that is larger. For side-by-side output, a size of double width is preferred, as AR glasses have it.
   LeiaSR and DisplayXR only work in the display's current size.
   If the display also has a size of the same width in which each eye is exactly 16:9, that one is taken, such as 3840x1080 instead of 3840x1200, because the other lines would stay black.
   For glasses, everything that Windows offers counts. For a normal display only the sizes in its own EDID do, because Windows also lists sizes that the PC just scales to.
2. Among the rates in that size, those that give every frame the same number of refreshes win. If there are several, the
   highest wins, because it shortens the delay.
3. If none fits, the one with the smallest error as a share of time wins.

What counts is the rate that the console really sends. The PS3 sends 59.94 frames per second in 720p 3D and the Xbox 360 exactly 60,
so one needs 119.88 Hz and the other 120. The card times each frame of its input with its 24 MHz clock and reports the result on status page 1.
**Measured** on an MS2130 with both consoles: the program had the rate about 0.2 seconds after it saw the input, before the first 3D frame. The
PS3 went through 1080p 2D, 720p 3D and 1080p 3D at 119.88 Hz without a switch in between, and after moving the cable to the Xbox 360 the display switched once, to 120 Hz. If the card doesn't report a rate, the program times the frames itself, which takes about 7 to 9 seconds. The display waits for that, and the output shows "Auto matching...".

If the display already runs like that, nothing is switched. The desktop's mode comes back at the end. Both changes are
temporary, so Windows undoes them even if the program crashes.

### Even playback

#### Frames come when they want

Frames reach the program a few milliseconds early or late. Shown as they come, a film frame stays for 4, 5 or 6 refreshes
at random at 119.88 Hz, although nothing is lost. That is visible as stutter.

The program therefore smooths two clocks: the arrival of the frames and the refreshes of the display. Each frame gets a time at which
it is *due*, and at each refresh the program shows the newest frame that is due. Where a frame could go either way, the usual number
of refreshes decides. If frames keep coming late, the program allows for a little more delay, and takes that back afterwards.

Two things had to be learned here:

- One frame that comes very late must not move the clock. It would shift all frames after it. Only ten in a row do.
- Where the card doesn't report the rate, it has to come from a straight line through 30 seconds of arrivals. Shorter averages wander and cause
  the very corrections they should prevent.

#### Where the rates don't fit

If the refresh rate is no multiple of the frame rate, some frames would have to stay longer than others. Instead, the
refresh in which one frame ends and the next begins shows a mix of both, weighted by time. The mix is made with light, not
with the stored values, because that is what the eye adds up. Every frame then gets exactly its time.

- It starts only after the rates are known, and changes only when 15 seconds in a row say so. The first version went back and forth,
  and every change was a small stutter.
- It isn't used when there is about one refresh per frame. There, every refresh would be a mix, which looks worse than a rare correction.
- It costs up to one refresh of delay, and can be turned off.

**Measured:** 51 seconds of a 720p 2D game at 59.94 fps on 164.974 Hz through LeiaSR without one uneven frame.

#### Keeping the delay short

All outputs except DisplayXR use a flip-model swap chain with a *waitable object* and a queue of one frame. The program sleeps
until the output can take a frame, and only then chooses which one. Normally it even waits for half of the refresh first, so that
a frame that arrives in the meantime can still be shown. A PC that misses refreshes because of that draws at once instead.

**Measured:** where that doesn't work, it was tried again at every start and once more after a minute, and each try cost one skipped frame and two missed
refreshes. Now it is tried once per display, within the first 3 seconds, and then left alone until the program is started again.

### LeiaSR

LeiaSR turns the two views into the pattern that a glasses-free display needs (*weaving*), following the viewer's eyes. This has to
happen on every refresh, also when the film has no new frame, because the eyes move.

#### Two interfaces

The LeiaSR SDK 1.39 has a new C interface that needs a new runtime. The runtimes that came with many displays only know the older one of
version 1.34. The program contains both: it tries the new one, and uses the older one if the runtime doesn't have it. The log and the overlay say which
runtime is in use. Only the older one has been tested on a real display. The new one has only run against a stand-in.

#### The uneven frames

On the 4K display at 119.88 Hz, LeiaSR stuttered while DisplayXR didn't, with the same film, card and PC. It took three steps:

| Version | What was seen in the log | Uneven frames |
|---|---|---|
| Old swap chain (blt model) | Frames of the card arrived 13 to 21 ms late | about 2 per second |
| Flip model with a waitable object | Frames on time, but 81 refreshes missed in 45 s | 38 in 45 s |
| Working one refresh ahead | No refresh missed | 1 in 87 s, right after the start |
| *DisplayXR, for comparison* | *No refresh missed* | *0 in 22 s* |

1. **The old swap chain** blocked in `Present()`. **Assumed:** it held the lock of the graphics device while it waited, so a frame that came from the card in
   that moment had to wait too. The late frames disappeared with the flip model, which fits.
2. **What was left** came in bursts. **Measured:** every 2 to 3 seconds, for about a fifth of a second, nearly every new frame from the card
   cost one refresh. Something makes drawing slower than one refresh for a short time. What that is, is not known.
3. **The solution** is to draw two refreshes ahead instead of one. A slow frame then has twice the time, and the next, faster ones catch
   up. It costs one more refresh of delay, 8.3 ms at 120 Hz.

LeiaSR now always works that way. The other outputs start with one refresh and change to two only if refreshes keep being
missed at different moments, so that one busy moment doesn't add delay for good. In LeiaSR's case, finding out anew after each start
would have meant several seconds of stutter every time.

If refreshes are still missed, the log says how long the processor, LeiaSR and the graphics card took.

### DisplayXR

DisplayXR is a runtime for the OpenXR standard. The program hands it both views and it does the weaving and the timing.

LeiaSR and DisplayXR drive the same kind of display, but they are two separate outputs. Neither takes over silently
when the other one is missing. Otherwise nobody could tell which one is really being used, or compare them.

The frames are already encoded as sRGB. The runtime decodes images with an sRGB format when it reads them. So the
image is created as sRGB and written through a view without conversion. Otherwise the picture would be converted twice.

The OpenXR loader normally loads the runtime that is active in Windows, whichever that is. **Measured:** on a PC without DisplayXR it loaded another
one, found that it lacks the extension above, and right after that the program was gone. The program now looks up in the registry whether DisplayXR is installed
and points the loader to its file. So no other runtime is loaded, and DisplayXR works even when another one is active.

### Other outputs

Full and half side by side, full and half over/under, row and column interlaced, checkerboard, red/cyan anaglyph and 2D come from one shader that
can turn any input layout into any output layout. The source always keeps its shape, with black borders where it doesn't fit.
The half modes squeeze each eye to half its size, for displays that stretch it again. In the full modes each eye keeps its shape.

A black window covers the output display while it changes its mode, so that the desktop isn't seen in between.

### Sound

Windows sees the card's sound as a microphone. The program finds the one that belongs to the same USB device as the video, plays it on
the default speaker and follows when that changes. It is delayed until the picture it belongs to is on screen. The card sends a frame only once it is
complete, but the sound at once, so the length of one frame is added.

The clocks of card and speaker differ a little. Without a correction, the sound would run dry or fall behind after some
minutes. So it is played slightly faster or slower, by 0.3 % at most.

- The first version corrected within about a second. **Simulated:** with a constant tone and uneven timing, the pitch was off by nearly 0.5 % for single moments. Now the difference between the clocks is learned over many seconds. In the same test the pitch stays
  within 0.02 %.
- **Measured:** nearly every start had 4 to 7 short breaks within a tenth of a second, because the delay was raised in small
  steps until it was long enough. Now it is worked out before the first sound. **Simulated:** 1 or 2 breaks instead of 4 to 8.

- **Measured:** on one PC the sound often came late, and the delay climbed to 125 to 140 ms, because every break raises it and it only comes down slowly.
  Now, a delay that is more than 20 ms too long at the end of the 3 seconds of measuring is cut at once. Later breaks still raise it.

Sound can also stop without Windows reporting an error. **Measured:** once there was none from the start, until the card was plugged in again. Therefore
everything is opened again when the default speaker changes, when a display changes its mode (the speaker of glasses restarts with them), when the
speaker's position stands still, when nothing comes from the card, and when it has sent only silence since the start. Whether opening it again is enough for a card
that is stuck isn't known. The log now says how much sound came from the card, how loud it was, and at which volume Windows plays it.

If the sound is heard twice, the option "Listen to this device" is turned on for the card in Windows' sound settings.

### Recording

Version 1.1 can record what the card sends while it is played on any output. Two rules shaped it: playing must never wait for the recording, and the file must
hold the console's own frames at their own size and rate, whatever the display does.

**The path of a recorded frame.** The thread that gets a frame from the card first queues it for the display. Then it only orders a copy of it
from the graphics card, into a texture that a second Direct3D device can use. Everything else happens on that second device and on a thread of its own, both with
low priority: arranging the two eyes in the chosen format, encoding and saving. Up to 16 frames can wait. If the PC falls further behind, frames are left out of the recording and counted, and
the game goes on. **Measured:** ordering the copy takes 0.21 ms per frame on average.

**Encoders.** The program asks Windows Media Foundation for the encoder of the graphics card that draws. It takes H.264 if there is no H.265. An encoder gets the frames as textures.
If its driver doesn't take them, they go through the main memory, and without any encoder on the card the processor encodes H.264. The average is set to 0.2 bits per pixel in H.265 and 0.35 in H.264, with a frame
to jump to every two seconds.

| Test on a real PC | Frames | Lost |
|---|---|---|
| NVIDIA, H.265, one file across 2D and 3D switches | 13,812 | 0 |
| NVIDIA, H.264, Full Side by Side, 3840x1080 at 60 fps | 14,534 | 0 |
| AMD, H.265, one file across 2D and 3D switches | 6037 | 0 |

**The encoder was fast, but nobody listened.** **Measured:** the first test version lost 1511 of about 9100 frames at 3840x1080 and 60 fps on the NVIDIA card. It asked
the encoder for finished frames again and again with a pause of 1 ms in between, and Windows can make such a pause up to 16 ms long, nearly the whole time of a frame. **Simulated:** the same loss
appeared with an artificial encoder. Now the encoder wakes the program when it has something to say, and no frame was lost since.

**When the console changes its signal,** it comes and goes for a moment and can look like something else. A signal has to stay the same for 2 seconds before anything more is recorded, so
the flicker makes no files. Files under 5 seconds that were ended by another change are deleted. For *One file for everything*, every signal is brought to 1080p per eye.

**Time stamps.** The file keeps the console's exact rate, such as 24000/1001. 23.976 and 24 can't be told apart at the start, so the rate is worked out over the whole run and the times are
written at the end. The sound follows the clock of the PC, so the length of a second of the video is adjusted to what the PC measured. Otherwise the two would drift apart over an hour. Windows' own MP4 writer
wasn't used: the program writes the file itself. Its tables come last, which is why a file is only complete once the recording has been stopped.

**The overlay is not recorded.** It is drawn for the output, after the frame has been copied for the recording.

### Overlay and log

The overlay shows measured values only, and "measuring" until a value can be relied on.

| Line | Meaning |
|---|---|
| Frame size | What the console sends, if the card reports it. In 2D the card is always opened as 1920x1080, so an earlier version showed that for 720p games too. |
| Frame rate | Frames that really arrived, not what the format promises |
| Refresh rate | From timing the display's refreshes |
| Latency | From the moment the card hands over a frame to the refresh that shows it. The time inside console, card and display is not part of it, because the program can't measure it. |
| Lost frames | Missing in the card's own time stamps |
| Skipped frames | Arrived, but never shown |
| Missed refreshes | The PC was too late for a refresh |
| Uneven frames | On screen for a shorter or longer time than they should be |

The last four have different causes, and telling them apart was what made the stutter possible to solve. The debug log
lists every uneven frame with its time and its cause.

Its width and place never change, because it is always as wide as the longest value can get. The lines about a recording are only there while one is running.

On a 3D output, the overlay floats slightly in front of the picture, so that it doesn't seem to be behind the objects it covers. In version 1.0 it lost that depth in 2D with LeiaSR and
red/cyan, because 2D was drawn as one flat picture there. Now LeiaSR weaves 2D too while the overlay is on.

### When the card disappears

**Measured:** a card dropped off USB in the middle of a film and came back within half a minute. The first version gave up after 3.5 seconds.
It also took the failure for a problem with the 3D format and switched to 1920x1080, and it never asked the card for its input again.

Now three cases are told apart:

- *The card is gone:* the last frame stays, the picture says "Card disconnected, waiting", and the program tries again for as long as it takes, in the same
  format as before, unless it comes back at another USB speed. Once the card is back, sound and the questions about the input start again, too.
- *The card is there, but can't be opened:* most likely another program has it. After 30 seconds the program stops with the error.
- *The card is open, but silent:* that is normal without a console, so it is never an error.

Only a format that fails while the card itself can be opened counts as unusable.

### When the display restarts

Some glasses disconnect for a moment and come back in another size when they are set to 3D. If that happens while playing, the output window is made again in the new size,
and the display gets its chosen mode again. A display that changes back within 5 seconds isn't asked a second time.

### Only one copy

Two copies in the same folder wrote to the same log, which got a gap and mixed-up lines, and only one of them could have the card. Starting
the program a second time now shows the first window instead.

### Which graphics card draws

**Measured:** on a laptop with two graphics cards, the program drew on the one that Windows prefers, while the TV was connected to the other one.
Every refresh then has to be copied from one to the other, 3840x2160 pixels each time. Now the card that the output display is connected to does all the work,
capture included. If it is another one than before, everything is set up again on it when playback starts.

### Portable

The program is one file and needs nothing installed besides Windows itself and, for glasses-free displays, their runtime. It writes only to its
own folder: `3DConsoleBridge.ini` with the settings, and `3DConsoleBridge.log` while the debug log is turned on.

- Settings used to be in the registry, and the log in the temp folder if the program's own couldn't be written to. Both left
  traces that nobody finds again. Now the window says so if the folder can't be written to.
- The log is off by default. The first 1000 lines are kept in memory, so that a log that is turned on later still has the card's
  formats and the display's rates from the start.
- The Visual C++ runtime is linked into the program. Putting its DLLs next to the program was the alternative. But then the LeiaSR and
  DisplayXR runtimes, which are loaded into the same process, would get these copies too, and may need newer ones.
- The first build that way crashed with LeiaSR as soon as it looked for the display. The loader library of the LeiaSR SDK is made
  for the runtime in DLLs. It calls two of its functions through the import table, which lld-link doesn't count as a use, so it
  removed them, and the call went to an invalid address. CMakeLists.txt now names both with `/INCLUDE`.
- An error that ends the program is written to the debug log, with the module and the address.

### What did not work, and why

**Trusting the card's format for the frame rate.** The format says 24 or 60. Neither is what consoles send, and in 1080p it can be off by more than half.

**Listing the display's modes while playing.** Windows takes long enough to answer that the video stumbled. The list is read before the start.

**One eye per frame.** The program could join frames of 1920x1088 at 48 fps into pairs, for a test version of the firmware. The card lost whole pairs, so
both sides were removed.

**Aligning the eyes by hand.** It hid the symptoms of an incomplete frame. The exact cut replaced it.

**Drawing as late as possible, always.** It gives the shortest delay but leaves only half of a refresh for the work. It is still used, but
switched off on a PC that turns out to be too slow for it.

**Making the PC find out everything anew.** Working ahead only when needed is right for most outputs, but not for LeiaSR, where the need is known.

### Open questions

- On one laptop, single refreshes are missed every few seconds although a frame takes only about 1 ms, and once 1.6 seconds at a time.
  Working two refreshes ahead didn't cure it, so it isn't the drawing. Sound and frames from the card sometimes come late on that PC as well. The log now shows for each missed
  refresh whether the time went into drawing, the window, or waiting for Windows, and which graphics card draws and which one owns the display.

### Not tested

- Recording with an Intel graphics card, and the two fallbacks through the main memory and on the processor, on a real PC
- The new LeiaSR interface (SDK 1.39) on a real display
- Column Interlaced and Checkerboard on a real display. Row Interlaced worked well on a passive 3D 4K TV.
- The colours with a console that sends RGB, on a real display
- Auto match on the AR glasses, and with a card that doesn't report the rate, except in a simulation
