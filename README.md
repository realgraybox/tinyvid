<img width="726" height="329" alt="tinyvid" src="https://github.com/user-attachments/assets/95a6197c-853a-40db-a12b-3ab893bf9a1d" />

# tinyvid

Small video players for X11 on Linux: the video counterpart to
[tinyplay](https://github.com/realgraybox/tinyplay). Each player plays one
family of files well (one container and the codecs found in it), with no
libraries beyond Xlib and libXext: the decoders are built in. Sound goes through [audio](https://github.com/realgraybox/audio)
(PulseAudio/PipeWire, OSS or TinyALSA), and the sound card is the clock, so
picture and sound stay together. They build with gcc 3.4 and musl or uClibc as
small static binaries as well as with a current gcc and glibc.

    aviplay     AVI of any size (OpenDML too): Xvid, DivX 4/5 (MPEG-4 ASP),
                DivX 3, Motion-JPEG, MPEG-1/2; MP3, MP2, AC3, WMA, PCM, u-law/A-law,
                IMA/MS ADPCM sound
    mp4play     MP4 and QuickTime (.mp4, .m4v, .mov): H.264, MPEG-4 ASP,
                Motion-JPEG; AAC, MP3, AC3, PCM, u-law/A-law, Apple IMA4
                sound
    wmvplay     ASF / Windows Media (.wmv, .asf): WMV 7, 8 and 9 (WMV1,
                WMV2, WMV3), VC-1, MS-MPEG4 v1-3, MPEG-4 ASP; WMA v1/v2,
                WMA Pro, MP3, PCM sound
    mpegplay    MPEG program streams: .mpg, .vob, VCD .dat with MPEG-1 or
                MPEG-2 video; MPEG audio, AC3 and LPCM sound; MPEG-1/2
                video streams (.m1v, .m2v)
    tinyvid     optional: all of them in one program, which picks the
                player for each file
    tinyvid.sh  plays any video file with the best player found

All players share the same window and keys: fullscreen, pause, frame step,
exact jumps by key or click, volume, mute, on-screen time and help (`h`),
subtitles from a `.srt` file next to the video, deinterlacing, several
files in a row.

## Roadmap

| Player | Plays | Decoders | State |
|---|---|---|---|
| aviplay | AVI (OpenDML too) with MPEG-4 ASP, DivX 3, MJPEG or MPEG-1/2 video | FFmpeg 0.6.7's MPEG-4 and MS-MPEG4 decoders, mpeg12dec.c, minimp3, ac3stereo.c, wmadec.c, stb_image | done |
| mp4play | MP4 and QuickTime with H.264, MPEG-4 ASP or MJPEG video | FFmpeg 0.6.7's H.264 and MPEG-4 decoders, aacdec.c, minimp3, ac3stereo.c, stb_image | done |
| wmvplay | ASF (.wmv, .asf) with WMV 7/8/9, VC-1, MS-MPEG4 or MPEG-4 ASP video | FFmpeg 0.6.7's WMV 7/8, MS-MPEG4 and MPEG-4 decoders, FFmpeg 0.7.17's VC-1 decoder, wmadec.c, wmapro.c, minimp3, ac3stereo.c | done |
| mpegplay | MPEG-1/2 program streams (.mpg, .vob, .dat), video streams (.m1v, .m2v) | mpeg12dec.c, ac3stereo.c, minimp3 | done |

Together they cover most video files short of the newest: AVI films of
the Xvid/DivX years (AC3 5.1 rips and 1.4 GB+ files included), MP4 films
(H.264 and AAC), camera clips in AVI and QuickTime (Motion-JPEG or MPEG-4
with PCM, u-law or ADPCM sound), VCDs, DVD material and MPEG recordings. Done as well: `.srt` subtitles,
deinterlacing, `tinyvid.sh`, the single `tinyvid` program.

Being considered: MPEG-TS (`.ts`, `.m2t`) with MPEG-2 video.

Not planned: Matroska (.mkv), HEVC/H.265, HE-AAC's SBR part,
Flash video (.flv), Ogg Theora (.ogv), the old
QuickTime codecs (Sorenson, Cinepak). ffmpeg converts such files to files
these players play (tinyvid.sh prints the command when they can't play a
file), e.g.

    ffmpeg -i in.mp4 -c:v mpeg4 -vtag XVID -q:v 3 -c:a ac3 -b:a 192k out.avi

ffmpeg's own MPEG-4 and AC3 encoders are in every ffmpeg build; with
libxvid and libmp3lame, `-c:v libxvid -c:a libmp3lame` works as well.

## Building

There are no binary releases: download the source and build it. It needs a C
compiler, make, and Xlib and libXext with their headers (Debian: libx11-dev,
libxext-dev), nothing else; `make XSHM=0` does without libXext.

    make && make multi      # for your own system: the four players, and tinyvid

For small static programs that run on almost any x86 Linux, build
[i386-musl-kit](https://github.com/realgraybox/i386-musl-kit) once, then:

    export PATH=/path/i386-musl/bin:$PATH
    make clean
    make CC=i386-musl-gcc && make CC=i386-musl-gcc multi

If you pass on programs you have built, `dist/` has the notices and licenses
that go with them.

All the choices:

    make                    # the four players, native build
    make aviplay            # or one of them (aviplay, mp4play, mpegplay)
    make STATIC=1           # static build
    make CC=i386-musl-gcc   # i386 (and uClibc) toolchains link static by default
    make MJPEG=0            # aviplay, mp4play without Motion-JPEG video, ~15 KB less
    make MP2=0              # aviplay, mp4play without MPEG layer I/II sound, ~4 KB less
    make AC3=0              # aviplay, mp4play without AC3 sound, ~15 KB less
    make DIVX3=0            # aviplay without DivX 3 video, ~40 KB less
    make WMA=0              # aviplay without WMA sound, ~20 KB less
    make WMAPRO=0           # wmvplay without WMA Pro sound, ~20 KB less
    make AVI_H264=1         # aviplay with H.264 AVI files too, ~150 KB more
    make VC1=0              # wmvplay without WMV 7/8/9 and VC-1, ~100 KB less
    make AVI_MPEG12=0       # aviplay without MPEG-1/2 video in AVI files, ~20 KB less
    make AVI_VC1=1          # aviplay with WMV and MS-MPEG4 v1/v2 AVI files too
    make AVI_AAC=1          # aviplay with AAC sound in AVI files (as mp4play's)
    make AVI_MOV=1          # aviplay with MP4 and QuickTime files too (as mp4play,
                            # with the codecs aviplay has; AVI_AAC=1 AVI_H264=1 for the rest)
    make MULTI_WMV=0        # tinyvid without wmvplay (ASF files) and the codecs only it has
    make AAC=0              # mp4play without AAC sound, ~24 KB less
    make H264=0             # mp4play without H.264 (MPEG-4 ASP and MJPEG only), ~150 KB less
    make XSHM=0             # without libXext: no MIT-SHM pictures, slower; see below
    make SMALL_FONTS=1      # on-screen text from the small font only (~16 KB less)
    make AUDIO="oss"        # choose sound backends: pulse oss tinyalsa
    make DEBUG=1
    make sizes              # what each library/object adds to each player
    make install PREFIX=/usr/local      # aviplay, mp4play, wmvplay, mpegplay, tinyvid.sh

    make multi              # tinyvid: all players in one program
    make install-multi PREFIX=/usr/local
                            # tinyvid, tinyvid.sh, and links aviplay, mpegplay,
                            # mp4play and wmvplay to tinyvid (LINK="ln -f": hard links)

The players as they were before mp4play and wmvplay: aviplay for AVI and
QuickTime, mpegplay, and tinyvid with both (smaller than they were then):

    make H264=0 VC1=0 AAC=0 WMAPRO=0 AVI_MOV=1 MULTI_WMV=0 aviplay mpegplay multi

The two players in their own static binaries each carry their own copy of
the C library code, Xlib and the shared player; tinyvid holds both with one
copy of those (static glibc: 2.6 MB instead of 4.8 MB).

`CFLAGS` and `LDFLAGS` given to make are added to the build; they don't
replace `-Os`, the `-ffunction-sections`/`--gc-sections` that drop unused
code, or `-static`. All players, and tinyvid, read files over 2 GB on
32-bit systems too; a C library without large file support needs
`make CFLAGS=-DNO_LFS` (files up to 2 GB then).

Needs only a C compiler (gcc 3.4 or newer), Xlib and libXext. The decoders are
compiled by this Makefile with the same compiler and flags, FFmpeg's (in
`third_party/`, with small changes) too: its `configure` script is not used
(a small `config.h` in `third_party/config/` takes its place). Plain C, no assembly, so the same
tree builds for 32- and 64-bit. Unused code (FFmpeg's other codecs, unused
audio paths) is dropped by `--gc-sections`.

Sizes (x86-64, gcc 13, `-Os`, stripped, dynamic): aviplay 403 KB, mp4play
497 KB, wmvplay 508 KB, mpegplay 155 KB, tinyvid 716 KB (about 16 KB less each with
`SMALL_FONTS=1`). Of mp4play, the H.264 decoder is about 150 KB; of wmvplay,
the WMV decoders about 100 KB (all share FFmpeg's common parts). The options
say what each player has; tinyvid has all that any of them has, with each
decoder once. `make sizes`
(or `make MAP=file.map` and `awk -f tools/mapsize.awk file.map`) shows where
the bytes of your own build come from.

### Slow computers

`-O3` makes the programs larger (mpegplay by 60 %, the others twice as large) and
the decoders faster; a DVD took about a fifth less processor time with it:

    make clean
    make CFLAGS=-O3

On a computer too slow for a film, pictures are left out and the sound goes on.
To see how many are shown, build with the trace and count them:

    make CFLAGS="-O3 -DTINYVID_TRACE" mpegplay
    time timeout 60 ./mpegplay -f film.vob 2>log.txt
    grep -c 'TRACE pts' log.txt

A film of 25 pictures a second should give close to 1500 in 60 seconds. `user`
and `sys` are the player's own processor time, without the X server's.

## Using

    aviplay  [options] file.avi ...
    mpegplay [options] file.mpg ...
    mp4play  [options] file.mp4 ...
    wmvplay  [options] file.wmv ...
    tinyvid  [options] file ...
    tinyvid.sh [-t] file ...

    -f     fullscreen
    -m     start muted
    -n     no sound
    -b x   sound only through x: pulse (PulseAudio or PipeWire), oss or
           tinyalsa. By default the first that works, in that order: the
           sound server shares the card with other programs, OSS and
           TinyALSA take it to themselves
    -s t   start the first file at t seconds
    -v n   volume 0..100 (default 100)
    -r n   play the files n times; n < 1: until stopped
    -t     report the time played, every half second (for front ends)
    -c     take commands on stdin (for front ends)
    -w id  play inside that X window (-wid id too; for front ends)

Several files play one after another; files that can't be played are
skipped with a message. tinyvid plays each file with the player for it,
known by the file's first bytes (by its name's extension only if they
don't tell), so AVI and MPEG files can be mixed; run as `aviplay` or
`mpegplay` (a link of that name), or as `tinyvid aviplay ...`, it is that
player. tinyvid.sh plays each file with the first player it finds: mpv,
mplayer, ffplay, then tinyvid's; with `-t` tinyvid's first. When
tinyvid's player can't play a file, tinyvid.sh prints the ffmpeg command
that makes a copy it plays.

| key | |
|---|---|
| space, p | pause / play (the time stays on screen while paused) |
| . | next frame (pauses first) |
| left / right | -/+ 10 s |
| down / up | -/+ 1 min |
| page down / up | -/+ 10 min |
| home | start of the file |
| + -  (or 9 0) | volume, in 5 % steps |
| m | mute / unmute; after "No sound", try the sound device again |
| f | fullscreen |
| a | aspect: auto, 4:3, 16:9 |
| o | show the time all the time |
| s | subtitles on / off |
| z / x | subtitles 0.1 s earlier / later |
| d | deinterlacing: auto (pictures marked interlaced) / off |
| n, b | next / previous file |
| h, F1 | help screen |
| esc | close help, leave fullscreen, or quit |
| q | quit |
| click | jump to that point (left edge = start, right edge = end) |
| double click | fullscreen |
| wheel | -/+ 10 s |

Jumps, pause, volume and mute show a short message with the time or volume
and a bar; each file shows its name for a few seconds. The window can be
resized freely; the picture keeps its aspect ratio, taken from the file, so
anamorphic 16:9 files are shown wide. The mouse pointer hides after two
seconds without movement, and the screen saver is held off while a film
plays (not while it is paused). The window has its own icon; for window
rules its WM_CLASS is the player's name / `Tinyvid` (the class is the same
for all tinyvid players). The title is the file name.

### For front ends

A program can play videos with tinyvid's players, in their own window or
in one of its own, and control them. The players take the controls of
[tinyplay](https://github.com/realgraybox/tinyplay)'s sound players, so a
front end made for those plays videos as well:
[tinyplayx](https://github.com/realgraybox/tinyplayx) does with
`engine = tinyvid` (in a window of tinyvid's), and `tinyctl.sh` works on
them with `-p PID`.

Signals, as tinyctl.sh sends them: USR1 louder, USR2 softer (5 % steps;
either ends mute), URG mute on / off, STOP and CONT pause from outside
(after CONT it goes on from the picture on screen, the sound in step),
TERM stops.

`-t` reports on stderr, in lines that keep their form:

    aviplay: length 5400.00      each file, when it starts
    aviplay: time 12.50          every half second while playing, and after a jump
    aviplay: volume 50%          on each change ("50% (muted)")
    aviplay: paused              and "playing"

The name is the player's (`tinyvid`, `aviplay` ...). The time is what has
been heard, from the start of the file (so with `-s 60` it starts at 60).
Other lines on stderr are for people and may change.

`-c` takes commands on stdin, one a line, and answers with the same lines
(`-c` without `-t` gives all but the half-second time lines). When stdin
closes, the player ends: the front end is gone.

| command | |
|---|---|
| pause, resume, toggle | pause / play |
| seek T, seek +T, seek -T | jump to T seconds, or by T (`seek -10`) |
| step | the next picture (pauses first) |
| volume N, up, down, mute | volume 0..100, 5 % steps, mute on / off |
| fullscreen | fullscreen on / off |
| key K | as key K in the window: a character (`key s`, `key a`) or `space`, `Escape`, `Right`, `Left`, `Up`, `Down`, `Page_Up`, `Page_Down`, `Home`, `F1` |
| osd TEXT | show TEXT on the picture for 2 s |
| next, prev, quit | next / previous file, end |
| status | `file`, `length`, `time`, `paused`/`playing` and `volume` lines |

Commands in a row run in order: `seek 30`, `pause`, `step` shows the
picture after the one at 30 s.

`-w id` plays in the X window with that id (`0x3a00007` or decimal), as
big as it is: the picture follows its size, and the player ends when the
window is destroyed. Fullscreen is the front end's to do then; keys reach
the player when its window has the focus, so a front end usually sends
commands instead.

    mkfifo cmd
    aviplay -t -c -w 0x3a00007 film.avi < cmd 2> report &
    exec 3> cmd
    echo "seek 600" >&3; echo pause >&3

### Subtitles

A `.srt` file with the same name as the video, next to it (`Film CD1.avi`
and `Film CD1.srt`, `.SRT` too), is shown at the bottom of the picture in
white with a black outline, wrapped to the picture's width; the size
follows the picture. UTF-8 (with or without a byte order mark), UTF-16 and
old 8-bit files (taken as Windows-1252, as most were) are read; formatting
tags like `<i>` or `{\an8}` are left out. `s` turns them off, `z` and `x`
move them by 0.1 s for a file that is a little off. The built-in fonts
have Latin-1 and Latin Extended-A: Western and Central European languages,
not Greek or Cyrillic.

### Deinterlacing

Pictures the file marks as interlaced (two fields from different moments,
as on DVDs and TV recordings) are blended line by line (a linear blend),
so moving things show no combs. Progressive pictures are left as they are;
`d` turns it off. MPEG-2, H.264 and MPEG-4 files say which
pictures are interlaced; Xvid and DivX films are progressive almost always.

## aviplay

| | |
|---|---|
| files | AVI, and OpenDML (AVI 2.0) of any size: films over 1 GB, captures |
| video | MPEG-4 ASP: Xvid, DivX 4/5, FMP4 (B-frames, packed bitstreams, quarter-pel and GMC too) |
| | DivX 3 / MS-MPEG4 v3 (`DIV3`, `MP43`, `DIV4`, `DIV5`, `DIV6`, `AP41`, ...); not with `make DIVX3=0` |
| | Motion-JPEG (not with `make MJPEG=0`), interlaced too (a JPEG a field: capture cards, `mjpa`), and without Huffman tables in the frames ("AVI1") |
| | MPEG-1 and MPEG-2 (`mpg1`, `mpg2`: old screen recorders such as xvidcap, some capture cards), with mpegplay's decoder; not with `make AVI_MPEG12=0`. xvidcap often named such AVI files `.mpg`: they play all the same |
| sound | MP3 (CBR and VBR), AC3 (mixed down to stereo; not with `make AC3=0`) |
| | WMA v1 and v2 (Windows Media Audio, `0x160`, `0x161`: DivX 3 films); not with `make WMA=0` |
| | uncompressed PCM 8/16 bit, u-law, A-law, IMA ADPCM, Microsoft ADPCM |
| | MPEG-1/2 Layer I/II (not with `make MP2=0`) |
| | H.264 AVI files (`H264`, `X264`, `AVC1`, ...) with `make AVI_H264=1` (as mp4play's) |
| | WMV 7/8/9, VC-1 and MS-MPEG4 v1/v2 AVI files with `make AVI_VC1=1` (as wmvplay's; DivX 3 then through FFmpeg too) |
| | AAC sound in AVI files (`0xFF`) with `make AVI_AAC=1` (as mp4play's) |

Not supported: DTS sound. Other video codecs known by
name (Cinepak, DV, Indeo, ...) are refused with a message; unknown ones are tried as
MPEG-4, as many MPEG-4 encoders used names of their own. MP4 and QuickTime
files get a message that mp4play plays them.

The MPEG-4 and DivX 3 decoders are FFmpeg 0.6.7's (`third_party/ffmpeg`),
as mp4play's H.264 one. Their pictures are today's FFmpeg's, byte for byte
(with the same inverse DCT: the tests compare them). In damaged files broken
blocks are hidden (error concealment). With B-frames, each picture is shown
at the time it was made for, so picture and sound match.

Known limits: in interlaced MPEG-4 with B-frames, a few blocks of the B-frames
differ from today's FFmpeg (0.3 % of the pixels in a test). Files
with sound only are not played.

Audio and video are read through the AVI index (`idx1`), each at its own
pace; without an index, the `movi` list is scanned when the file is opened.
An OpenDML file is made of several RIFF parts of up to 1 GB; its own index
(`indx` and the `ix##` chunks it lists) covers all of them. Without it,
`idx1` covers the first part and the others are scanned. The picture's
aspect comes from the MPEG-4 stream (its pixel aspect) or the AVI `vprp`
header. The first sound stream plays; 5.1 AC3, as on many DVD rips, is
mixed down to stereo.

## mp4play

| | |
|---|---|
| files | MP4 and QuickTime (`.mp4`, `.m4v`, `.mov`, `.qt`); the movie header at the start or the end |
| video | H.264 (`avc1`) Baseline, Main and High profile, 8-bit 4:2:0: CAVLC and CABAC, B-frames (pyramids too), weighted prediction, 8x8 transform, up to 16 reference frames, interlaced (field pictures and MBAFF), any picture size (cropped); not with `make H264=0` |
| | MPEG-4 ASP (`mp4v`, DivX, Xvid: cameras, phones, QuickTime-era encoders), as aviplay's |
| | Motion-JPEG (`jpeg`, `mjpa`: cameras; not with `make MJPEG=0`), interlaced too |
| sound | AAC-LC, mono to 7.1 (mixed down to stereo; HE-AAC plays its core without SBR); not with `make AAC=0` |
| | MP3, AC3 (not with `make AC3=0`), PCM (`twos`, `sowt`, `raw `, `lpcm`), u-law, A-law, Apple IMA4 (`ima4`); MPEG-1/2 Layer I/II (not with `make MP2=0`) |

Not supported: the old QuickTime codecs (Sorenson, Cinepak: refused with a
message), Vorbis sound (the picture plays without it), compressed movie
headers, AAC coupling channels (very rare: they play as silence). AVI files
get a message that aviplay plays them.

A QuickTime file describes its media in its movie header (`moov`, at the
start or the end of the file): per track, the codec and tables of where
each sample is, which are key frames and how long they last. The first
video track and the first sound track become the same chunk lists an AVI
index gives (`quicktime.c`), so decoding, jumps and timing are as for
AVI. The start of a track's edit list is applied: the encoder delay of
MP3 and AC3 and the reordering delay of B-frames, which ffmpeg and others
write there. A reference movie, which only points to its media in another
file (old Macs showed a Video CD's tracks as such .mov files) or at a URL
(Apple's trailers), gets a message naming it: a VCD's `AVSEQ02.DAT` plays
with mpegplay.

The H.264 decoder is FFmpeg 0.6.7's (`third_party/ffmpeg`, the files
it needs), built as plain C without threads, and with `TINYVID_H264`: a few
small changes, marked "tinyvid", so that only what H.264 uses is linked in
(not FFmpeg's other codecs' motion compensation, IDCTs and options: about a
third of it). Its pictures are
FFmpeg's, byte for byte (the tests compare them), turned into RGB with the
BT.709 colours of HD video (BT.601 for SD that says nothing). H.264 needs
more CPU than MPEG-4 ASP: a 1280x536 film takes about 10 % of a 2 GHz
core to decode, 1080p about 2.5 times that. Each picture is shown at its
own time: the decoder hands them out in display order, each tagged with
its sample, whose time comes from the file's tables (decoding time,
composition offset, edit list), so a damaged sample that gives no picture
moves none of the others. Every picture is decoded,
also when the player is behind (the pictures a B-frame needs come before
it), so a machine too slow for a film falls behind more than with MPEG-4 ASP:
`ffmpeg -i in.mp4 -vf scale=1280:-2 -c:a copy out.mp4` makes a smaller
copy.

Not supported: 10-bit and 4:2:2/4:4:4 H.264 (`Hi10P`, `Hi422`), HEVC/H.265
(`hvc1`, `hev1`), Matroska files. ffmpeg makes copies mp4play plays:

    ffmpeg -i in.mkv -c:v libx264 -crf 20 -pix_fmt yuv420p -c:a aac out.mp4

## wmvplay

ASF files (.wmv, .asf) as Windows Media Player and its encoders wrote them.

| | |
|---|---|
| Video | WMV 9 (`WMV3`, simple and main profile, B-frames too), VC-1 advanced profile (`WVC1`, `WMVA`, progressive) |
| | WMV 7 and 8 (`WMV1`, `WMV2`), MS-MPEG4 v1, v2, v3 (`MP41`, `MP42`, `MP43`, `DIV3`) |
| | MPEG-4 ASP (`MP4S`, `M4S2`, `XVID`, `DX50`) |
| Sound | WMA v1/v2 (`0x160`, `0x161`), WMA Pro (`0x162`, up to 8 channels, mixed down to stereo; 24-bit), MP3, PCM, u-law/A-law, IMA/MS ADPCM |
| Not supported | WMA Lossless and WMA Voice (played without sound); interlaced VC-1; DRM-protected files |

The WMV decoders are FFmpeg's (`third_party/ffmpeg`, the files they
need), built as the H.264 one is: WMV 7/8 and MS-MPEG4 from FFmpeg 0.6.7,
and WMV 9 / VC-1 from FFmpeg 0.7.17, which decodes it more accurately
(adapted to 0.6.7's library in a few places, marked "tinyvid"). Their
pictures are those FFmpeg 0.6.7 and 0.7.17 give, byte for byte (the tests
compare them); today's FFmpeg decodes WMV 7/8, MS-MPEG4 and most WMV 9
files the same, and some WMV 9 files within a few levels (52 dB). WMV 9
needs about as much CPU as H.264.

WMA Pro sound is `wmapro.c`, a port of FFmpeg 2.8's decoder (with the
start and end trimming of today's FFmpeg), on tinyvid's own bit reader
and MDCT, shared with WMA v1/v2: about 20 KB, and without FFmpeg's
library (so with `VC1=0` too). Its sound is today's FFmpeg's to float
rounding (about 104 dB); more than two channels are mixed down to stereo. With `make VC1=0` wmvplay has
the DivX 3 and MPEG-4 decoders only (MS-MPEG4 v3 and MPEG-4 ASP
files), about 100 KB less.

Each frame is shown at its own time in the file, so files with dropped
frames (as WMV encoders write them when the picture stands still) keep
picture and sound together; with B-frames, a picture is shown as much
after its frame's time as the stream reorders, as Windows Media Player
does. wmvplay reads the whole file once when it opens
it (ASF files have no index it can trust): about 4 s for a 7 GB file from a
warm disk cache, 7 s cold. A file wmvplay can't play is named on the
console with what it holds.

## mpegplay

| | |
|---|---|
| files | MPEG-1 and MPEG-2 program streams: .mpg, .mpeg, .vob; VCD .dat (RIFF CDXA) |
| | MPEG-1 and MPEG-2 video streams (no sound): .m1v, .m2v, .mpv |
| video | MPEG-1, MPEG-2 (mpeg12dec.c), 4:2:0 and 4:2:2 |
| sound | MPEG audio layer I/II/III (minimp3), AC3 (ac3stereo.c, mixed down to stereo), DVD LPCM 16 bit |

The first video stream plays, with the first sound stream in this order:
MPEG audio, AC3, LPCM. Not supported: MPEG transport streams (.ts), DTS and
20/24-bit LPCM sound (the film then plays without sound), DVD subtitles
(subpicture streams; a `.srt` file works).

The file is read by two cursors, one for the picture stream and one for the
sound stream, each at its own pace; times come from the packets' time
stamps. Program streams have no index, so a jump finds its place by
bisection over the time stamps, starts at a key frame (I picture) before
the target (further back if key frames are far apart) and decodes up to it:
jumps are as exact as in aviplay. The length is read from the time stamps
at the end of the file. A VCD .dat file's 2352-byte CD sectors are taken
apart as the file is read.

A bare video stream (as DVD authoring tools, webcams and encoders write
them: `file` says "MPEG sequence") has no time stamps; the time code of
each GOP header stands in for them, so jumps are as exact as in a program
stream. If a stream's time codes don't go up (all zero, say), times come
from the position in the file instead, and jumps land within a few frames
of where asked. Pictures are timed by counting fields, so 3:2 pulldown
plays smoothly. HD streams (MP@HL, 1920x1080) play too, given the CPU
for them: decoding is plain C.

## How it works

The window, picture, on-screen text, keys, sound output and clock are shared
by all players (`video/player.c`); a player only reads its files and
decodes them (`video/player.h` says how).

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
  exact frame, so a jump lands where asked even with key frames 10 seconds
  apart (that costs up to ~0.2 s of decoding at 720x304).
- **Pause and mute** throw away the queued sound and restart it at the exact
  sample that was being heard, so they act at once and stay in sync.
- **A machine too slow for the file.** When decoding falls behind, frames
  that would be shown too late are skipped as cheaply as each decoder allows:
  no picture is made for them, B-frames (which nothing refers to) are not
  decoded, and aviplay goes on from a key frame if one lies before the
  clock (late Motion-JPEG frames are not decoded at all). A picture is
  still shown at least every 0.25 s. Picture and sound so stay together:
  the picture comes in fewer frames, instead of falling ever further
  behind. Jumps gain from it too.
- **A sound device that doesn't play.** If the sound clock stands still for
  2 s, the player says "No sound" and goes on without it, timed by the
  system clock. That happens when another program has the sound card to
  itself (old SDL 1 players such as ffplay 0.7 open ALSA or OSS directly),
  so the sound server takes the sound but can't play it. Press `m` to try
  again once the other program has stopped.
- **Never waiting for X.** At most one picture is on its way to the server;
  a marker after it (a property change, or the MIT-SHM completion event)
  says when the server has it, and only then the newest picture is sent.
  So a busy server costs pictures, never sound, and old pictures never pile
  up. Without MIT-SHM the picture is sent in ~32 KB strips, each only when
  the connection has room, because a window manager may freeze the server
  while a window is dragged and a big write would then block. With
  MIT-SHM (not with `make XSHM=0`) a picture costs the connection a few
  bytes; it falls back to strips on a remote display. Requests that can wait (hiding the pointer, holding off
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

## Tests

`sh tests/run.sh` makes test clips with ffmpeg, runs the players on Xvfb
with a simulated sound card (`tests/audio_sim.c`, which can mimic coarse
OSS reporting, drivers that play only whole fragments, an unknown queue
depth and a fast or slow card clock), sends key presses and clicks, freezes
the X server the way some window managers do during moves, stages resize
races, runs some of it under AddressSanitizer, and prints how far apart
picture and sound were and how often the sound ran dry. The sound each
decoder gives is compared with ffmpeg's decoding of the same file
(`SIM_DUMP`, `tests/snr.py`), and the bare video streams' times and jumps
are checked, as are QuickTime files of each codec. The AAC decoder's
sound and the H.264 decoder's pictures are compared with ffmpeg's
(`tests/aacdump.c`, `tests/h264dump.c`), and mp4play's trace says which
picture it showed when, so each one is checked to be the frame of its
time, through jumps, frame steps and a machine too slow for the film.
For ASF files, each frame wmvplay reads is checked against ffmpeg's packet
(`tests/chunkcheck.py`) and each picture's time against the file's
(`tests/ptscheck.py`), dropped frames and jumps included; the WMV and
MS-MPEG4 decoders' pictures against ffmpeg's, with their times
(`tests/ffvcheck.py`). ffmpeg cannot make WMA Pro files: WMA Pro files
put in `tests/clips/wmapro/` are checked against ffmpeg's decoding, from
the start and after a jump.
`BIG=1 sh tests/run.sh`
also makes a 2.7 GB OpenDML file and
plays it from its later parts. `tests/fakewm.c` is just enough of a window
manager to test EWMH fullscreen.

## Layout

    aviplay.c     aviplay, mp4play and wmvplay: AVI reading (OpenDML
                  indexes) and the decoding, timing and jumps they share
    wmadec.c      WMA v1/v2 sound decoder, a port of FFmpeg's, LGPL-2.1+;
                  wmatab.h: its tables, made by tools/gen_wmatab.py
    wmapro.c      WMA Pro sound decoder, a port of FFmpeg 2.8's, LGPL-2.1+;
                  wmaprotab.h: its tables, FFmpeg's
    mdct.c        the inverse MDCT of both WMA decoders, LGPL-2.1+
    aacdec.c      AAC-LC sound decoder, after FFmpeg's, LGPL-2.1+;
                  aactab.h: its tables, made by tools/gen_aactab.py
    ac3stereo.c   AC3 (Dolby Digital) decoder, to 16-bit stereo: tinyvid's
                  own, zlib, written independently from the standard (ATSC
                  A/52:2018); PROVENANCE-ac3.md tells where each part is
                  from. A copy, unchanged, of ac3stereo.c and .h of
                  https://github.com/realgraybox/ac3stereo, commit
                  1fcfd2db22cea0ce802ac015cfff6f503072413c
    mpeg12dec.c   MPEG-1/2 video decoder: tinyvid's own too, zlib, written
                  independently from the standard (ITU-T H.262);
                  PROVENANCE-mpeg12.md. A copy, unchanged, of
                  mpeg12dec.c and .h of
                  https://github.com/realgraybox/mpeg12dec, commit
                  6610288b76a1eb2357c23a491e3336b5b11089ac
    vlc.h         bit reader and code tables for these decoders
    ffvdec.c      the decoders taken from FFmpeg (MPEG-4 ASP and DivX 3; H.264
                  for mp4play, WMV and MS-MPEG4 for wmvplay), pictures to RGB
    libm_compat.c lrintf and llrint for an older uClibc (FFmpeg uses them)
    quicktime.c   QuickTime / MP4 movie headers into the chunk lists
                  aviplay.c plays (mp4play; included by aviplay.c)
    asf.c         ASF headers and data packets into the chunk lists
                  (wmvplay; included by aviplay.c)
    mpegplay.c    MPEG program stream and video stream reading and
                  decoding (mpeg12dec.c, ac3stereo.c, MPEG audio, LPCM)
    tinyvid.c     main() of tinyvid: all players in one program
    tinyvid.sh    plays a file with the best player found
    video/        player.c, player.h: what all players share (window,
                  picture, on-screen text, keys, sound output, clock)
    Makefile
    audio/        copy of realgraybox/audio (see audio/SOURCE), zlib; its
                  TinyALSA part (pcm.c, pcm.h, asoundlib.h) BSD-3-Clause
    third_party/  ffmpeg/: the files of FFmpeg 0.6.7 its MPEG-4, H.264,
                  WMV 7/8 and MS-MPEG4 decoders need, and FFmpeg 0.7.17's VC-1
                  decoder (libavcodec, libavutil), LGPL-2.1+; changes
                  marked "tinyvid" (see NOTICE): only the parts used
                  linked in, 0.7's VC-1 on 0.6's library, casts for
                  newer compilers
                  config/: the config.h they are built with
                  minimp3.h from lieff/minimp3, CC0 (public domain)
                  stb_image.h v2.08 from nothings/stb, public domain
                  xbmfont/: realgraybox/xbmfont with the 6x13 and 10x20
                  fonts (see third_party/xbmfont/README.md), zlib; the
                  fonts are the X11 misc-fixed fonts, public domain
    tests/        test scripts (sh tests/run.sh)
    tools/        mapsize.awk: size per library from a link map;
                  gen_wmatab.py, gen_aactab.py: make wmatab.h and
                  aactab.h (gen_msmpeg4tab.py: what they share);
                  h262_tables.py: checks mpeg12dec.c's tables against
                  the text of the standard
    dist/         what goes with programs you pass on: NOTICE, license
                  texts
    VERSION, RELEASE_NOTES.md

## License

The code written for tinyvid (aviplay.c, mpegplay.c, ac3stereo.c,
mpeg12dec.c, tinyvid.c, tinyvid.sh, video/, tests/, tools/) is under the zlib license, stated at the
top of each file and in LICENSE. audio/ and xbmfont are zlib too (audio's TinyALSA part
BSD-3-Clause), minimp3 and stb_image public domain. wmadec.c,
wmapro.c, mdct.c, aacdec.c, their headers and tables, ported from FFmpeg, ffvdec.c and
FFmpeg's own files in third_party/ffmpeg are under the GNU LGPL
version 2.1 or later (vlc.h is zlib). So the programs with FFmpeg code in
them (aviplay, mp4play, wmvplay, tinyvid) are under the LGPL as a whole: pass
them on with its text and the source they were built from. mpegplay has no LGPL
code of its own; a static build of any program contains the C library, which is
MIT if it is musl and LGPL if it is uClibc or glibc. `dist/NOTICE` lists every
part of the programs and its license.

Nothing here is under the GPL. Versions up to 1.1.0 contained GPL libraries;
since 1.2.0 there are none.
