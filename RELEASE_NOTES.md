# tinyvid 1.2.0

MP4 and Windows Media files play, DivX 3 too, and nothing in tinyvid is under
the GPL any more. Small video players for X11 on Linux: the decoders are
built in, nothing beyond Xlib is needed.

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

## Downloads

| file | for |
|---|---|
| `tinyvid-1.2.0-linux-i386-uclibc-static.tar.gz` | any 32-bit or 64-bit x86 Linux with X11: static, needs no libraries |
| `tinyvid-1.2.0-linux-x86_64-glibc-dynamic.tar.gz` | 64-bit Linux with glibc and libX11 (the glibc version it needs is in BUILDINFO) |
| `tinyvid-1.2.0-src.tar.gz` | the source both were built from |
| `*.sha256` | SHA-256 checksum of each archive: `sha256sum -c FILE.sha256` |

Each binary archive holds `aviplay`, `mp4play`, `wmvplay`, `mpegplay`,
`tinyvid` (all of them in one), `tinyvid.sh`, INSTALL, README, NOTICE, the
licenses, BUILDINFO (how it was built) and SHA256SUMS for the programs.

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
under the GNU LGPL version 2.1 or later. mpegplay has no such code; the static
build of it contains the C library, which is LGPL. NOTICE in each archive lists
all the code and its licenses.
