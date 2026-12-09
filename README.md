# tinyvid

Small video players for X11 on Linux: the video counterpart to
[tinyplay](https://github.com/realgraybox/tinyplay). Each player is one C
file and plays one family of formats well, with no FFmpeg and no libraries
beyond Xlib. Sound goes through [audio](https://github.com/realgraybox/audio)
(PulseAudio/PipeWire, OSS or TinyALSA), and the sound card is the clock, so
picture and sound stay together. They build with gcc 3.4 and uClibc as small
static binaries as well as with a current glibc.

    aviplay     AVI: Xvid, DivX 4/5 (MPEG-4 ASP), Motion-JPEG;
                MP3, MP2, PCM sound
    mpegplay    (next) MPEG program streams: .mpg, .vob, VCD .dat with
                MPEG-1 or MPEG-2 video; MP2, AC3 and LPCM sound

All players share the same window and keys: fullscreen, pause, frame step,
jumps by key or click, volume, mute, on-screen time and help (`h`), several
files in a row.

## Roadmap

| Player | Plays | Decoders | State |
|---|---|---|---|
| aviplay | AVI with MPEG-4 ASP or MJPEG video | xvidcore, minimp3, stb_image | done |
| mpegplay | MPEG-1/2 program streams (.mpg, .vob, .dat) | libmpeg2, minimp3, liba52 | next |
| ogvplay | Ogg Theora + Vorbis (.ogv) | libtheora, stb_vorbis | maybe later |

The window, on-screen text, keys, sound output and clock are shared by all
players (`video/player.c`); a player only reads its files and decodes them.
Next steps after mpegplay: `tinyvid.sh` (plays a file with the right
player) and, as in tinyplay, an optional single binary with all players.

Not planned: MPEG-TS (.ts), H.264/AAC (.mp4, .mkv), DivX 3 (MS-MPEG4).
ffmpeg converts such files to AVI or MPEG that these players play, e.g.

    ffmpeg -i in.ogv -c:v libxvid -q:v 3 -vtag XVID -c:a libmp3lame -b:a 192k out.avi

## aviplay

A small AVI player built on xvidcore. Plays the kind of AVI files that used
to be everywhere:

| | |
|---|---|
| video | MPEG-4 ASP: Xvid, DivX 4/5, FMP4 (B-frames and packed bitstreams too) |
| | Motion-JPEG with `make MJPEG=1` |
| audio | MP3 (CBR and VBR), uncompressed PCM 8/16 bit mono/stereo |
| | MPEG-1/2 Layer I/II with `make MP2=1` |
| display | 24/32-bit TrueColor, 16-bit (RGB565/555) |

Not supported: DivX 3 / MS-MPEG4 (`DIV3`, `MP43`, ...), which is a different
codec from MPEG-4 ASP and refused with a message, and OpenDML files beyond
their first 1 GB part.

### Building

    make                    # native build
    make STATIC=1           # static build
    make CC=i386-linux-uclibc-gcc     # i386 / uclibc toolchains link static by default
    make MJPEG=1 MP2=1      # optional decoders
    make XSHM=1             # MIT-SHM pictures (needs libXext), see below
    make SMALL_FONTS=1      # on-screen text from the small font only (~16 KB less)
    make AUDIO="oss"        # choose sound backends: pulse oss tinyalsa
    make DEBUG=1
    make sizes              # what each library/object adds to the program

`CFLAGS` and `LDFLAGS` given to make are added to the build; they don't
replace `-Os`, the `-ffunction-sections`/`--gc-sections` that drop unused
code, or `-static`.

Needs only a C compiler (gcc 3.4 or newer) and Xlib. The Xvid decoder is
compiled from `third_party/xvidcore/` (unmodified upstream 1.3.7) by this Makefile with the
same compiler and flags; its `configure` script is not used. Plain C, no
assembly, so the same tree builds for 32- and 64-bit. Unused code (the Xvid
encoder, unused audio paths) is dropped by `--gc-sections`.

Sizes (x86-64, gcc 13, `-Os`, stripped): 306 KB dynamic, 290 KB with
`SMALL_FONTS=1`, 318 KB with MJPEG, MP2 and XSHM. `make sizes` (or
`make MAP=file.map` and `awk -f tools/mapsize.awk file.map`) shows where the
bytes of your own build come from.

### Using

    aviplay [-f] [-m] [-n] [-s seconds] [-v volume] file.avi ...

    -f     fullscreen
    -m     start muted
    -n     no sound
    -s t   start the first file at t seconds
    -v n   volume 0..100 (default 100)

Several files play one after another; files that can't be played are
skipped with a message.

| key | |
|---|---|
| space, p | pause / play (the time stays on screen while paused) |
| . | next frame (pauses first) |
| left / right | -/+ 10 s |
| down / up | -/+ 1 min |
| page down / up | -/+ 10 min |
| home | start of the file |
| + -  (or 9 0) | volume, in 5 % steps |
| m | mute / unmute |
| f | fullscreen |
| a | aspect: auto, 4:3, 16:9 |
| o | show the time all the time |
| n, b | next / previous file |
| h, F1 | help screen |
| esc | close help, leave fullscreen, or quit |
| q | quit |
| click | jump to that point (left edge = start, right edge = end) |
| double click | fullscreen |
| wheel | -/+ 10 s |

Jumps, pause, volume and mute show a short message with the time or volume
and a bar; each file shows its name for a few seconds. The window can be
resized freely; the picture keeps its aspect ratio, taken from the stream
(the pixel aspect in an MPEG-4 header) or the AVI `vprp` header, so
anamorphic 16:9 files are shown wide. The mouse pointer hides after two
seconds without movement, and the screen saver is held off while a film
plays (not while it is paused). The window has its own icon; for window
rules its WM_CLASS is `aviplay` / `Tinyvid` (the class is the same for all
tinyvid players). The title is the file name.

### How it works

- **Index.** Audio and video are read through the AVI index (`idx1`), each at
  its own pace. Without an index, the `movi` list is scanned when the file is
  opened.
- **Clock.** The sound card is the master clock: the time heard now is what was
  written minus what is still queued (`audio_queued_frames()`). A picture is
  shown when its time comes; pictures that are more than two frames late are
  decoded but not shown. Without sound, the system clock is used.
  About 500 ms of sound is kept queued (`-DAUDIO_TARGET_MS`); devices with
  less room (TinyALSA's 85 ms) are detected and the target lowered, but
  never below one whole fragment plus a margin: some OSS drivers play only
  whole fragments (128 ms on some ALSA OSS emulations). Pause,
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
  remote display). Requests that can wait (hiding the pointer, holding off
  the screen saver) wait while the connection is full, because Xlib blocks
  on any write until the server reads again. A window resize takes effect
  in one place, together with the new picture, so a picture is never sent
  at a size it doesn't have. X errors are reported and playing goes on;
  Xlib's default would end the program.
- **Redraw.** The window has no background, so the server never blanks it; an
  exposed or resized window is repainted from the last picture without
  decoding anything. A burst of resize/expose events costs one repaint.
- **On-screen text** is drawn into the picture before it is sent, with the
  built-in fonts of [xbmfont](https://github.com/realgraybox/xbmfont) (in
  `third_party/xbmfont/`): no server fonts, no flicker, same look everywhere, and the
  size follows the window. Decoding writes into a second buffer, so redrawing
  the text while paused never shows a frame decoded ahead of its time.
- **Fullscreen** uses the window manager's EWMH fullscreen state where it has
  one, and otherwise covers the screen itself.
- **Volume** is applied to the samples (squared, so 50 % is about -12 dB),
  ramped over ~10 ms so the steps don't click. It changes the sound written
  from then on, so there is no break, and it is heard once the queued sound
  ahead of it has played (about half a second). Mute is instant.

### Tests

`sh tests/run.sh` makes test clips with ffmpeg, runs the player on Xvfb with a
simulated sound card (`tests/audio_sim.c`, which can mimic coarse OSS
reporting, an unknown queue depth and a fast or slow card clock), sends key
presses and clicks, freezes the X server the way some window managers do
during moves, and prints how far apart picture and sound were and how often
the sound ran dry. `tests/fakewm.c` is just enough of a window manager to test
EWMH fullscreen.

## Layout

    aviplay.c     AVI reading and decoding (Xvid, MJPEG, MP3, PCM)
    video/        player.c, player.h: what all players share (window,
                  picture, on-screen text, keys, sound output, clock)
    Makefile
    audio/        copy of realgraybox/audio (see audio/SOURCE), zlib
    third_party/  xvidcore/: Xvid 1.3.7, unpacked and unmodified, GPL-2.0+
                  minimp3.h from lieff/minimp3, CC0 (public domain)
                  stb_image.h v2.08 from nothings/stb, public domain
                  xbmfont/: realgraybox/xbmfont with the 6x13 and 10x20
                  fonts (see third_party/xbmfont/README.md), zlib; the
                  fonts are the X11 misc-fixed fonts, public domain
    tests/        test scripts (sh tests/run.sh)
    tools/        mapsize.awk: size per library from a link map

## License

The code written for tinyvid (aviplay.c, video/, tests/, tools/) is under the zlib
license, stated at the top of each file and in LICENSE. audio/ and xbmfont
are zlib too, minimp3 and stb_image public domain. Xvid is under the GNU GPL
version 2 or later, so a player binary built with it, such as aviplay, is
distributed under the GPL: a binary release comes with the GPL text and the
source it was built from (this repository at the release's tag).
