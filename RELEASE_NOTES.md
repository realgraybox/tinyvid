# tinyvid 1.0.0

The first release of tinyvid: small video players for X11 on Linux, for the
AVI and MPEG files of the Xvid/DivX, VCD and DVD years. No FFmpeg, nothing
beyond Xlib; picture and sound stay together because the sound card is the
clock.

## Downloads

| file | for |
|---|---|
| `tinyvid-1.0-linux-i386-uclibc-static.tar.gz` | any 32-bit or 64-bit x86 Linux with X11: static, needs no libraries |
| `tinyvid-1.0-linux-x86_64-glibc-dynamic.tar.gz` | 64-bit Linux with glibc and libX11 (the glibc version it needs is in BUILDINFO) |
| `tinyvid-1.0-src.tar.gz` | the source both were built from |
| `*.sha256` | SHA-256 checksum of each archive: `sha256sum -c FILE.sha256` |

Each binary archive holds `aviplay`, `mpegplay`, `tinyvid` (both in one),
`tinyvid.sh`, INSTALL, README, NOTICE, the licenses, BUILDINFO (how it was
built) and SHA256SUMS for the programs.

## What it plays

- **aviplay**: AVI with Xvid, DivX 4/5 and other MPEG-4 ASP video
  (B-frames and packed bitstreams too), Motion-JPEG; MP3 (CBR and VBR),
  MPEG layer I/II and PCM sound.
- **mpegplay**: MPEG-1 and MPEG-2 program streams: `.mpg`, `.vob`, VCD
  `.dat`; MPEG audio, AC3 (mixed down to stereo) and DVD LPCM sound.
- **tinyvid**: both players in one program, which picks the player for each
  file from its first bytes, so AVI and MPEG files can be mixed in one list.
- **tinyvid.sh**: plays each file with the best player installed (mpv,
  mplayer, ffplay, then tinyvid's).

## Features

- Lip sync on a single thread, with the sound card as the clock; tested on
  PulseAudio/PipeWire, OSS (including 128 ms-fragment ALSA emulation) and
  direct ALSA.
- Smooth picture and sound while the window is moved or resized: the player
  never waits for the X server.
- Exact jumps by key (10 s, 1 min, 10 min) or by clicking in the picture,
  even with key frames far apart; pause, frame step.
- Fullscreen, free resizing with the right aspect ratio (anamorphic 16:9
  too), on-screen time and volume, help screen (`h`).
- Volume in smooth steps, mute.
- Subtitles from a `.srt` file next to the video: UTF-8, UTF-16 or
  Windows-1252; `s` on/off, `z`/`x` to move them by 0.1 s. Western and
  Central European languages.
- Deinterlacing of interlaced MPEG-2 (DVD, TV recordings).
- Several files in a row; files that can't be played are skipped.
- If the sound device doesn't play (another program holds the sound card),
  the film goes on without sound after 2 s; `m` tries again.

## Not supported

DivX 3 / MS-MPEG4 (refused with a message), MPEG transport streams (`.ts`),
H.264/AAC (`.mp4`, `.mkv`), Ogg Theora, OpenDML AVI beyond the first 1 GB,
DTS and 20/24-bit LPCM sound, DVD subtitles, Greek and Cyrillic subtitles.
ffmpeg can convert such files to AVI or MPEG; see README.

## License

tinyvid's own code is under the zlib license. The programs contain the Xvid,
libmpeg2 and liba52 decoders, which are under the GNU GPL version 2 or later,
so the binaries are distributed under the GNU GPL version 2 or later. NOTICE
in each archive lists all the code in them and its licenses.
