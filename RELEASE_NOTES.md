# tinyvid 1.2.1

MP4 and Windows Media files play, DivX 3 too, and nothing in tinyvid is under
the GPL any more. Small video players for X11 on Linux: the decoders are
built in, nothing beyond Xlib and libXext is needed.

## New in 1.2.1

- PulseAudio: with some servers and sound cards a film stood still at the
  start, without sound, or after the sound had run dry. The player and the
  server waited for each other.
- PulseAudio: a server that never answers no longer holds up closing.
- Pictures go to the screen through shared memory (MIT-SHM) by default. In
  fullscreen that saves more than a quarter of the processor time. It needs
  libXext; `make XSHM=0` builds without it, as before.
- README: building for slow computers.

## New in 1.2

**Two new players**

- **mp4play**: MP4 and QuickTime files (`.mp4`, `.m4v`, `.mov`) with H.264 or
  MPEG-4 video and AAC sound, besides what 1.1 played of them.
- **wmvplay**: Windows Media files (`.wmv`, `.asf`) with WMV 7, 8 and 9, VC-1
  and MS-MPEG4 video; WMA and WMA Pro sound.

QuickTime files were aviplay's in 1.1 and are mp4play's now. `tinyvid` has all
four players and picks the right one for each file.

**More AVI files**

- DivX 3 video, and WMA sound, which such films often have.
- MPEG-1 and MPEG-2 video in AVI (`mpg1`, `mpg2`), as xvidcap and other old
  screen recorders wrote it, also when the file is named `.mpg`.
- tinyvid plays H.264, WMV and AAC in AVI files as well.
- Unfinished recordings, and files with a damaged index or odd headers.

**Picture and sound**

- On a machine too slow for a film, frames are dropped and the sound keeps
  going, in step with the picture. Before, the picture fell ever further
  behind.
- MPEG-4 films with B-frames: the picture was a frame late, and the last
  picture was missing.
- Damaged MPEG-4 films: broken blocks are hidden.
- Interlaced MPEG-4 with B-frames decodes nearly exactly (it showed broken
  pictures), and is deinterlaced.
- AC3 films in AVI: after a jump the sound could be up to 32 ms late.
- MPEG-2: HD films, and films marked as BT.709, have the right colours, and
  4:3 and 16:9 films the right shape (they were 2 % too wide).
- `mpegplay -s` works in films that have their sequence header only once.
- 32-bit builds: the clock could stall, because the processor keeps more digits
  than the program stored.

**For other programs**

- `-c` takes commands on stdin, `-t` reports time and state, `-w` plays in
  another program's window: see "For front ends" in the README.
- `-b pulse|oss|tinyalsa` chooses the sound output. A PulseAudio server that
  never answers no longer stops the player.

## No GPL code

1.1 contained three GPL decoders. MPEG-4 is now decoded by FFmpeg's decoder
(LGPL). AC3 and MPEG-1/2 have new decoders of tinyvid's own under the zlib
license, `ac3stereo.c` and `mpeg12dec.c`. They were written by an AI model
(Claude) from the published standards, without other decoders' source;
`PROVENANCE-ac3.md` and `PROVENANCE-mpeg12.md` say how.

## Good to know when updating

- **MPEG-1/2 needs more CPU**: about 1.7 times as much as in 1.1. That matters
  on old PCs only: a current one decodes DVD video at several hundred frames a
  second. Building with `make CFLAGS=-O2` helps a little.
- AC3 streams of the non-standard "half rate" kind (below 32 kHz) and MPEG-1 D
  pictures, both very rare, are no longer played.

## Building it

There are no binary releases from 1.2 on: `make` builds the players in a
minute or so. For small static programs that run on almost any x86 Linux there
is [i386-musl-kit](https://github.com/realgraybox/i386-musl-kit); the README
has the commands. Motion-JPEG and MPEG layer I/II sound are now in every build
unless left out with `MJPEG=0` and `MP2=0`.

## What it plays

| player | files | video | sound |
|---|---|---|---|
| aviplay | AVI of any size | Xvid, DivX 3/4/5 and other MPEG-4, Motion-JPEG, MPEG-1/2 | MP3, MP2, AC3, WMA, PCM, u-law/A-law, ADPCM |
| mp4play | MP4, QuickTime | H.264, MPEG-4, Motion-JPEG | AAC, MP3, AC3, PCM, u-law/A-law, IMA4 |
| wmvplay | WMV, ASF | WMV 7/8/9, VC-1, MS-MPEG4, MPEG-4 | WMA, WMA Pro, MP3, PCM |
| mpegplay | MPG, VOB, VCD `.dat`, `.m1v`, `.m2v` | MPEG-1, MPEG-2 | MPEG audio, AC3, DVD LPCM |

All have exact jumps, pause and frame step, fullscreen, volume, subtitles from
a `.srt` file, and deinterlacing. Press `h` for the keys.

## Not supported

Matroska (`.mkv`), MPEG transport streams (`.ts`), H.265, 10-bit H.264,
interlaced VC-1, Flash video, Ogg Theora, the old Sorenson and Cinepak codecs,
DTS sound, DVD subtitles, files with sound only. When ffmpeg can make a copy
that plays, `tinyvid.sh` prints the command.

## License

tinyvid's own code is under the zlib license. aviplay, mp4play, wmvplay and
tinyvid contain FFmpeg's decoders, so as whole programs they are distributed
under the GNU LGPL version 2.1 or later. mpegplay has no such code. A static
build also contains the C library: musl is under the MIT license, uClibc and
glibc under the LGPL. `dist/NOTICE` lists all the code and its licenses.
