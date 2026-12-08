# xvidplay

A small AVI player for X11, built on xvidcore. One C file, single threaded,
no FFmpeg. Plays the kind of AVI files that used to be everywhere:

| | |
|---|---|
| video | MPEG-4 ASP: Xvid, DivX 4/5, FMP4 (B-frames and packed bitstreams too) |
| | Motion-JPEG with `make MJPEG=1` |
| audio | MP3 (CBR and VBR), uncompressed PCM 8/16 bit mono/stereo |
| | MPEG-1/2 Layer I/II with `make MP2=1` |
| sound | PulseAudio/PipeWire, OSS, TinyALSA (through [audio](https://github.com/realgraybox/audio)) |
| display | 24/32-bit TrueColor, 16-bit (RGB565/555) |

Not supported: DivX 3 / MS-MPEG4 (`DIV3`, `MP43`, ...), which is a different
codec from MPEG-4 ASP and refused with a message, and OpenDML files beyond
their first 1 GB part.

## Building

    make                    # native build
    make STATIC=1           # static build
    make CC=i386-linux-uclibc-gcc     # i386 / uclibc toolchains link static by default
    make MJPEG=1 MP2=1      # optional decoders
    make XSHM=1             # MIT-SHM pictures (needs libXext), see below
    make AUDIO="oss"        # choose sound backends: pulse oss tinyalsa
    make DEBUG=1
    make sizes              # what each library/object adds to the program

`CFLAGS` and `LDFLAGS` given to make are added to the build; they don't
replace `-Os`, the `-ffunction-sections`/`--gc-sections` that drop unused
code, or `-static`.

Needs only a C compiler (gcc 3.4 or newer) and Xlib. The Xvid decoder is
compiled from `xvidcore/` (unmodified upstream 1.3.7) by this Makefile with the
same compiler and flags; its `configure` script is not used. Plain C, no
assembly, so the same tree builds for 32- and 64-bit. Unused code (the Xvid
encoder, unused audio paths) is dropped by `--gc-sections`.

Sizes (x86-64, gcc 13, `-Os`, stripped): 269 KB dynamic; 277 KB with MJPEG.
`make sizes` (or `make MAP=file.map` and `awk -f tools/mapsize.awk file.map`)
shows where the bytes of your own build come from. On the same toolchain,
the program is about 15 KB larger than the original single-file version.

## Using

    xvidplay [-s seconds] [-m] [-n] file.avi

    -s t   start at t seconds
    -m     start muted
    -n     no sound

| key | |
|---|---|
| space, p | pause / resume |
| m | mute / unmute |
| left / right | -/+ 10 s |
| down / up | -/+ 1 min |
| page down / up | -/+ 10 min |
| home | start |
| q, esc | quit |
| click | jump to that point (left edge = start, right edge = end) |
| wheel | -/+ 10 s |

The window can be resized freely; the picture keeps its aspect ratio.

## How it works

- **Index.** Audio and video are read through the AVI index (`idx1`), each at
  its own pace. Without an index, the `movi` list is scanned when the file is
  opened.
- **Clock.** The sound card is the master clock: the time heard now is what was
  written minus what is still queued (`audio_queued_frames()`). A picture is
  shown when its time comes; pictures that are more than two frames late are
  decoded but not shown. Without sound, the system clock is used.
  About 500 ms of sound is kept queued (`-DAUDIO_TARGET_MS`); devices with
  less room (TinyALSA's 85 ms) are detected and the target lowered. Pause,
  mute and jumps throw the queue away, so its length doesn't slow them.
- **Jumps** go to the key frame before the target and decode silently up to the
  exact frame, so a jump lands where asked even with 10-second key frame
  distances (that costs up to ~0.2 s of decoding at 720x304).
- **Pause and mute** throw away the queued sound and restart it at the exact
  sample that was being heard, so they act at once and stay in sync.
- **Never waiting for X.** At most one picture is on its way to the server;
  a marker after it (a property change, or the MIT-SHM completion event)
  says when the server has it, and only then the newest picture is sent.
  So a busy server costs pictures, never sound, and old pictures never pile
  up. Without MIT-SHM the picture is sent in ~32 KB strips, each only when
  the connection has room, because a window manager may freeze the server
  while a window is dragged and a big write would then block. With
  `XSHM=1` a picture costs the connection a few bytes; this is the most
  robust choice where libXext is available (it falls back to strips on a
  remote display).
- **Redraw.** The window has no background, so the server never blanks it; an
  exposed or resized window is repainted from the last picture without
  decoding anything. A burst of resize/expose events costs one repaint.

## Tests

`sh test/run.sh` makes test clips with ffmpeg, runs the player on Xvfb with a
simulated sound card (`test/audio_sim.c`, which can mimic coarse OSS
reporting, an unknown queue depth and a fast or slow card clock), sends key
presses and clicks, freezes the X server the way some window managers do
during moves, and prints how far apart picture and sound were and how often
the sound ran dry.
