# tinyvid 1.1.0

More of the files of the Xvid/DivX, VCD and DVD years play: AVI films with
AC3 sound, AVI files over 1 GB, QuickTime .mov files, camera clips with
ADPCM or u-law sound, and bare MPEG video streams. Small video players for X11 on Linux; no FFmpeg,
nothing beyond Xlib.

## New in 1.1

- **AC3 sound in AVI** (the "XviD AC3 5.1" rips), mixed down to stereo.
  `make AC3=0` leaves it out (~25 KB).
- **AVI files of any size**: OpenDML (AVI 2.0) files, made of RIFF parts of
  up to 1 GB, play to the end, with exact jumps into any part. 1.0 stopped
  after the first 1 GB. Files over 2 GB on 32-bit systems too.
- **More AVI sound**: IMA ADPCM and Microsoft ADPCM (cameras, screen
  recorders), u-law and A-law, and WAVE_FORMAT_EXTENSIBLE headers.
- **QuickTime `.mov` files** (and MP4 files with these codecs): MPEG-4
  ASP (DivX, Xvid) and Motion-JPEG video, as from cameras and
  QuickTime-era encoders; PCM, u-law, A-law, Apple IMA4, MP3 and AC3
  sound. The movie header may be at the start or the end; edit-list
  delays are applied. H.264 and AAC are refused with a message. `make
  MOV=0` leaves it out (~8 KB).
- **Motion-JPEG AVI files without Huffman tables in their frames** (the
  "AVI1" kind: Canon and other cameras, capture tools) play; 1.0 showed
  them black. The JPEG standard's tables are used, as these files expect.
- **DivX 5.0 files with GMC** (global motion compensation, an option of
  DivX 5.0 build 413) play; their pictures broke up into blocks. That
  encoder wrote GMC slightly differently from the standard; the bundled
  Xvid now reads it as ffmpeg does (a small change, marked in its source).
- `DIV5`/`DIV6` files are DivX 3, and refused as such; they were tried
  as DivX 5 and stayed black.
- **Interlaced MPEG-4 with quarter-pel**: the P-frames of such streams
  (Samsung's `SEDG` cameras, other interlaced encoders) decode correctly;
  Xvid left this case out and showed blocks. Their interlaced B-frames are
  still not decoded right (see Not supported).
- **Interlaced Motion-JPEG** (one JPEG a field, as capture cards and
  QuickTime `mjpa` write it) plays at full height, the fields woven
  together; 1.0 showed the first field only, at half height.
- AVI video codecs known not to be MPEG-4 (Cinepak, DV, Indeo, WMV, ...)
  are refused with a message instead of tried as MPEG-4; Samsung's `SEDG`
  and other MPEG-4 names, and `IJPG` (JPEG), play.
- **Bare MPEG-1/2 video streams** (`.m1v`, `.m2v`, `.mpv`; `file` says
  "MPEG sequence"), SD and HD, timed by their GOP time codes so jumps
  are exact; by the position in the file if the time codes are no good.
  They have no sound.
- **tinyvid.sh** knows these names, and when tinyvid's player can't play
  a file it prints the ffmpeg command that makes a copy it can.
- Tests: each new sound decoder is compared with ffmpeg's decoding; the
  key and click tests wait for the player's window instead of a fixed time.

Nothing changes for files 1.0 played: they are read the same way.

## Downloads

| file | for |
|---|---|
| `tinyvid-1.1.0-linux-i386-uclibc-static.tar.gz` | any 32-bit or 64-bit x86 Linux with X11: static, needs no libraries |
| `tinyvid-1.1.0-linux-x86_64-glibc-dynamic.tar.gz` | 64-bit Linux with glibc and libX11 (the glibc version it needs is in BUILDINFO) |
| `tinyvid-1.1.0-src.tar.gz` | the source both were built from |
| `*.sha256` | SHA-256 checksum of each archive: `sha256sum -c FILE.sha256` |

Each binary archive holds `aviplay`, `mpegplay`, `tinyvid` (both in one),
`tinyvid.sh`, INSTALL, README, NOTICE, the licenses, BUILDINFO (how it was
built) and SHA256SUMS for the programs.

## What it plays

- **aviplay**: AVI of any size (OpenDML too) and QuickTime `.mov` with
  Xvid, DivX 4/5 and other MPEG-4 ASP video (B-frames and packed bitstreams
  too), Motion-JPEG; MP3 (CBR and VBR), MPEG layer I/II, AC3, PCM,
  u-law/A-law, IMA/MS ADPCM and Apple IMA4 sound.
- **mpegplay**: MPEG-1 and MPEG-2 program streams: `.mpg`, `.vob`, VCD
  `.dat`; MPEG audio, AC3 (mixed down to stereo) and DVD LPCM sound. Bare
  MPEG-1/2 video streams: `.m1v`, `.m2v`.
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
H.264/AAC (`.mp4`, `.mkv`, most `.mov` since about 2008), WMV, Flash
video, Ogg Theora, Sorenson and Cinepak QuickTime video,
DTS and 20/24-bit LPCM sound, DVD subtitles, Greek and Cyrillic subtitles,
files with sound only. Interlaced (field-predicted) B-frames in MPEG-4
are not decoded right; damaged MPEG-4 files are shown as they are, without
the error concealment of bigger players. ffmpeg can convert such files to
AVI or MPEG; tinyvid.sh prints the command, and README has more.

## License

tinyvid's own code is under the zlib license. The programs contain the Xvid,
libmpeg2 and liba52 decoders, which are under the GNU GPL version 2 or later,
so the binaries are distributed under the GNU GPL version 2 or later. NOTICE
in each archive lists all the code in them and its licenses.
