#!/bin/sh
# Copyright (C) 2026 M. Glargaard, aka graybox
#
# This software is provided "as-is", without any express or implied
# warranty. In no event will the authors be held liable for any damages
# arising from the use of this software.
#
# Permission is granted to anyone to use this software for any purpose,
# including commercial applications, and to alter it and redistribute it
# freely, subject to the following restrictions:
#
# 1. The origin of this software must not be misrepresented; you must not
#    claim that you wrote the original software. If you use this software
#    in a product, an acknowledgment in the product documentation would
#    be appreciated but is not required.
#
# 2. Altered source versions must be plainly marked as such, and must not
#    be misrepresented as being the original software.
#
# 3. This notice may not be removed or altered from any source distribution.
#
# A/V sync and control tests without a sound card or a screen.
# Needs: Xvfb, ffmpeg (with libxvid and libmp3lame), python3.
# aviplay first, then mpegplay.
# Run from the top directory: sh tests/run.sh
# BIG=1 sh tests/run.sh also makes and plays a 2.7 GB OpenDML AVI.
set -e
make -s aviplay-sim mpegplay-sim
cc -o tests/xkey tests/xkey.c -lX11
cc -o tests/fakewm tests/fakewm.c -lX11
C=tests/clips
mkdir -p $C
[ -f $C/xvid_mp3.avi ] || ffmpeg -v error -y -f lavfi -i "testsrc2=size=720x304:rate=30000/1001" \
    -f lavfi -i "sine=frequency=1000:sample_rate=48000:beep_factor=4" -t 60 \
    -c:v libxvid -bf 2 -g 300 -vtag XVID -c:a libmp3lame -b:a 128k -ac 2 $C/xvid_mp3.avi
[ -f $C/dx50_pcm.avi ] || ffmpeg -v error -y -f lavfi -i "testsrc2=size=720x304:rate=25" \
    -f lavfi -i "sine=frequency=500:sample_rate=44100" -t 20 \
    -c:v mpeg4 -bf 0 -g 50 -vtag DX50 -c:a pcm_s16le -ac 1 $C/dx50_pcm.avi
[ -f $C/divx_vbr.avi ] || ffmpeg -v error -y -f lavfi -i "testsrc2=size=640x272:rate=24" \
    -f lavfi -i "sine=frequency=700:sample_rate=48000" -t 20 \
    -c:v mpeg4 -bf 1 -vtag DIVX -c:a libmp3lame -q:a 4 $C/divx_vbr.avi
[ -f $C/noidx.avi ] || python3 -c "
d=bytearray(open('$C/xvid_mp3.avi','rb').read()); i=d.rfind(b'idx1'); d[i:i+4]=b'JUNK'
open('$C/noidx.avi','wb').write(d)"

Xvfb :77 -screen 0 1280x720x24 >/dev/null 2>&1 &
XVFB=$!
trap 'kill $XVFB' EXIT
export DISPLAY=:77
sleep 1

export SIM_BUF=800   # like the Pulse buffer of the real build

play() {  # play <seconds> <file> [env...] -- [player options]
    t=$1; f=$2; shift 2
    echo "== $f $*"
    timeout $t env "$@" ./aviplay-sim $OPTS $C/$f 2>tests/trace.txt || true
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0 frames 0'
}
OPTS=      play 25 dx50_pcm.avi
OPTS=      play 25 divx_vbr.avi
OPTS="-s 30" play 8 noidx.avi
OPTS="-s 5" play 12 xvid_mp3.avi SIM_MODE=oss SIM_FRAG=6144
OPTS="-s 5" play 12 xvid_mp3.avi SIM_MODE=unknown
# 128 ms fragments, played only whole, two of them (old ALSA OSS emulation)
OPTS="-s 5" play 12 xvid_mp3.avi SIM_MODE=oss SIM_FRAG=6144 SIM_WHOLE=1 SIM_BUF=256
OPTS="-s 5" play 12 xvid_mp3.avi SIM_DRIFT=0.01

echo "== controls: pause, jumps, mute, click, resize, quit"
./aviplay-sim -s 20 $C/xvid_mp3.avi 2>tests/trace.txt &
PLAYER=$!
sleep 2; tests/xkey key space; sleep 1; tests/xkey key space; sleep 1.5
tests/xkey key Right; sleep 1.5; tests/xkey key m; sleep 1; tests/xkey click 180; sleep 1.5
tests/xkey key Left; sleep 1; for i in 1 2 3 4 5 6 7 8 9 10; do tests/xkey resize 300 200; tests/xkey resize 1000 600; done
sleep 1; tests/xkey key q; wait $PLAYER
python3 tests/analyse.py tests/trace.txt; grep SIM tests/trace.txt | sort | uniq -c

# A sound server that can't open the card (another program has it): the
# sound is given up after 2 s and the picture goes on; m tries again.
# SIM_BUF=1000: writes never wait (the player notices the clock stopping);
# SIM_BUF=500: a write waits and fails, like the Pulse backend.
for buf in 1000 500; do
    echo "== sound device takes sound but never plays it (buffer $buf ms)"
    SIM_STALL=1 SIM_BUF=$buf ./aviplay-sim -s 5 $C/xvid_mp3.avi 2>tests/trace.txt &
    PLAYER=$!
    sleep 4; tests/xkey key Right; sleep 1; tests/xkey key m; sleep 3.5; tests/xkey key q
    wait $PLAYER
    grep -c "continuing without sound" tests/trace.txt | sed 's/^/given up: /'
    awk '/^TRACE pts/{split($2,a,"=");p=a[2]} END{printf "last picture %.1f s (from 5 s, +10 s jump)\n",p}' tests/trace.txt
done

echo "== X server frozen 10 x 1 s (window manager grabs during moves)"
SIM_BUF=800 ./aviplay-sim -s 5 $C/xvid_mp3.avi 2>tests/trace.txt &
PLAYER=$!
sleep 2; tests/xkey grab 1000 10; sleep 1; tests/xkey key q; wait $PLAYER
python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'; grep SIM tests/trace.txt

echo "== OSD, help, aspect, frame step, volume, several files (no window manager)"
./aviplay-sim -v 50 -s 20 $C/xvid_mp3.avi $C/dx50_pcm.avi 2>tests/trace.txt &
PLAYER=$!
sleep 1; tests/xkey key space; tests/xkey key period; tests/xkey key period
tests/xkey key h; sleep 0.3; tests/xkey key h; tests/xkey key a; tests/xkey key o
tests/xkey key minus; tests/xkey key space; sleep 1; tests/xkey key n; sleep 1
tests/xkey key q; wait $PLAYER
grep -v TRACE tests/trace.txt

echo "== EWMH fullscreen with tests/fakewm"
tests/fakewm > tests/wm.txt &
WM=$!
sleep 0.5
./aviplay-sim -s 5 $C/xvid_mp3.avi 2>/dev/null &
PLAYER=$!
sleep 1; echo "window $(tests/xkey geom)"; tests/xkey key f; sleep 0.5
echo "fullscreen $(tests/xkey geom)"; tests/xkey key Escape; sleep 0.5
echo "back $(tests/xkey geom)"; tests/xkey key q; wait $PLAYER
kill $WM; cat tests/wm.txt

echo "== resizing with help / messages on screen, under AddressSanitizer"
if [ -f $C/r404.avi ] || ffmpeg -v error -y -f lavfi -i "testsrc2=size=404x304:rate=25" \
    -f lavfi -i "sine=frequency=440:sample_rate=48000" -t 20 -c:v libxvid -vtag XVID \
    -c:a libmp3lame -ac 2 $C/r404.avi; then
    for shm in 0 1; do
        rm -f aviplay-sim
        make -s O=build-asan aviplay-sim XSHM=$shm CFLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
            LDFLAGS="-fsanitize=address"
        ./aviplay-sim -s 5 $C/r404.avi 2>tests/trace.txt &
        PLAYER=$!
        sleep 1.5
        for k in h minus o space; do
            tests/xkey key $k
            for i in 1 2 3; do
                tests/xkey resize 1000 700; sleep 0.15; tests/xkey resize 200 120; sleep 0.15
            done
        done
        # a resize arriving in one batch with a "picture done" marker
        for i in 1 2 3 4 5 6; do
            tests/xkey racesize $((500 + i * 60)) $((350 + i * 40)); tests/xkey racesize 300 200
        done
        tests/xkey key q; wait $PLAYER
        echo "XSHM=$shm: AddressSanitizer errors: $(grep -c 'ERROR: AddressSanitizer' tests/trace.txt)," \
             "X errors: $(grep -c 'X error' tests/trace.txt)," \
             "MIT-SHM dropped: $(grep -c 'MIT-SHM not usable' tests/trace.txt)"
    done
    rm -rf aviplay-sim build-asan   # next run: normal build again
fi

echo "== aviplay: sound formats, compared with ffmpeg's decoding (SNR) and timed"
make -s aviplay-sim
SND="-f lavfi -i testsrc2=size=320x240:rate=25 -f lavfi -i sine=frequency=440:sample_rate=44100,volume=0.5 -t 8 -c:v libxvid -vtag XVID"
[ -f $C/ac3.avi ] || ffmpeg -v error -y $SND -c:a ac3 -b:a 192k -ac 2 -ar 48000 $C/ac3.avi
[ -f $C/ac3_51.avi ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 \
    -f lavfi -i "aevalsrc=0.4*sin(440*2*PI*t)|0.3*sin(660*2*PI*t)|0.2*sin(300*2*PI*t)|0.1*sin(100*2*PI*t)|0.2*sin(800*2*PI*t)|0.2*sin(500*2*PI*t):s=48000:c=5.1" \
    -t 8 -c:v libxvid -vtag XVID -c:a ac3 -b:a 448k $C/ac3_51.avi
[ -f $C/ima.avi ] || ffmpeg -v error -y $SND -c:a adpcm_ima_wav -ac 2 $C/ima.avi
[ -f $C/ima_mono.avi ] || ffmpeg -v error -y $SND -c:a adpcm_ima_wav -ac 1 -ar 22050 $C/ima_mono.avi
[ -f $C/msadpcm.avi ] || ffmpeg -v error -y $SND -c:a adpcm_ms -ac 2 $C/msadpcm.avi
[ -f $C/msadpcm_mono.avi ] || ffmpeg -v error -y $SND -c:a adpcm_ms -ac 1 -ar 11025 $C/msadpcm_mono.avi
[ -f $C/ulaw.avi ] || ffmpeg -v error -y $SND -c:a pcm_mulaw -ac 1 -ar 8000 $C/ulaw.avi
[ -f $C/alaw.avi ] || ffmpeg -v error -y $SND -c:a pcm_alaw -ac 2 $C/alaw.avi
[ -f $C/wma2.avi ] || ffmpeg -v error -y $SND -c:a wmav2 -b:a 128k -ac 2 $C/wma2.avi
[ -f $C/wma1_mono.avi ] || ffmpeg -v error -y $SND -c:a wmav1 -b:a 32k -ac 1 -ar 22050 $C/wma1_mono.avi
for f in ac3 ac3_51 ima ima_mono msadpcm msadpcm_mono ulaw alaw wma2 wma1_mono; do
    echo "== $f.avi"
    rm -f tests/dump.raw
    SIM_DUMP=tests/dump.raw timeout 10 ./aviplay-sim $C/$f.avi 2>tests/trace.txt || true
    grep -v TRACE tests/trace.txt | grep -v SIM
    ch=$(ffprobe -v error -select_streams a -show_entries stream=channels -of csv=p=0 $C/$f.avi)
    [ "$ch" -gt 2 ] && ch="2 -ac 2"     # 5.1: ffmpeg's own stereo mixdown
    ffmpeg -v error -y -i $C/$f.avi -vn -f s16le $(echo "$ch" | cut -s -d' ' -f2-) tests/ref.raw
    python3 tests/snr.py tests/dump.raw tests/ref.raw ${ch%% *}
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
done
echo "== AC3 decoder: against ffmpeg, and aviplay's jumps"
# noise off in ours, not in ffmpeg's: hi hardly needs any (75 dB or more), hi51 does (about 29)
gcc -O2 -std=c99 -pedantic -Wall -Wextra -I. -DAC3S_NO_DITHER -o tests/ac3sdump tests/ac3sdump.c ac3stereo.c -lm
AN="anoisesrc=d=6:c=brown:a=0.4:r=48000:seed"
[ -f $C/hi.ac3 ] || ffmpeg -v error -y -f lavfi -i "$AN=1" -f lavfi -i "$AN=2" \
    -filter_complex "[0][1]amerge=2" -c:a ac3 -b:a 640k $C/hi.ac3
[ -f $C/hi51.ac3 ] || ffmpeg -v error -y -f lavfi -i "$AN=1" -f lavfi -i "$AN=2" -filter_complex \
    "[0][1]amerge=2,pan=5.1(side)|c0=c0|c1=c1|c2=0.5*c0+0.5*c1|c3=c0|c4=0.7*c1|c5=-0.6*c0" -c:a ac3 -b:a 640k $C/hi51.ac3
for f in hi hi51; do
    tests/ac3sdump $C/$f.ac3 tests/dump.raw
    ffmpeg -v error -y -downmix stereo -i $C/$f.ac3 -f s16le tests/ref.raw
    python3 tests/snr.py tests/dump.raw tests/ref.raw 2
done
# the test kit's real films, if there (tests/ac3skit.py): at most 3 steps off
[ -z "$AC3KIT" ] || python3 tests/ac3skit.py tests/ac3sdump "$AC3KIT"
gcc -g -O1 -std=c99 -I. -fsanitize=address,undefined -DAC3S_NO_CRC -o tests/ac3sfuzz tests/ac3sfuzz.c ac3stereo.c -lm
tests/ac3sfuzz 1 5000 $C/hi.ac3 $C/hi51.ac3 2>&1 | tail -1
# sound chunks that begin anywhere in a frame: jumps still land right
[ -f $C/ac3_cut.avi ] || { ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 -f lavfi -i \
    "anoisesrc=d=30:c=brown:a=0.4:r=48000:seed=5" -t 30 -c:v mpeg4 -vtag XVID -g 25 -c:a ac3 -b:a 192k -ac 2 \
    tests/cut.avi && python3 tests/rechunk.py tests/cut.avi $C/ac3_cut.avi 1000; rm -f tests/cut.avi; }
ffmpeg -v error -y -i $C/ac3_cut.avi -vn -c:a copy -f ac3 tests/cut.ac3
tests/ac3sdump tests/cut.ac3 tests/ref.raw
for t in 3 7.4 12.2 18.96 25; do
    rm -f tests/dump.raw
    SIM_DUMP=tests/dump.raw timeout 2 ./aviplay-sim -s $t $C/ac3_cut.avi 2>/dev/null || true
    python3 tests/soundpos.py tests/dump.raw tests/ref.raw $t
done
rm -f tests/cut.ac3 tests/dump.raw tests/ref.raw
echo "== ac3.avi: jumps"
OPTS="-s 3" play 6 ac3.avi
echo "== wma2.avi: jumps"
OPTS="-s 3" play 6 wma2.avi
rm -f tests/dump.raw tests/ref.raw

if [ "$BIG" = 1 ]; then
    echo "== OpenDML AVI of 2.7 GB in 3 RIFF parts: from the 2nd and 3rd part, over a"
    echo "   part boundary, and with its OpenDML index and then idx1 too renamed away"
    [ -f $C/big_odml.avi ] || ffmpeg -v error -y -f lavfi \
        -i "testsrc2=size=720x576:rate=25,noise=alls=40:allf=t" \
        -f lavfi -i "sine=frequency=1000:sample_rate=48000:beep_factor=4" -t 210 \
        -c:v mpeg4 -q:v 1 -g 250 -bf 1 -vtag XVID -c:a libmp3lame -b:a 128k $C/big_odml.avi
    for s in 100 190 82; do OPTS="-s $s" play 8 big_odml.avi; done
    python3 - $C/big_odml.avi <<'EOF2'
import sys
f = open(sys.argv[1], 'r+b'); d = f.read(65536); i = d.find(b'indx')
while i >= 0:
    f.seek(i); f.write(b'IND_'); i = d.find(b'indx', i + 4)
EOF2
    OPTS="-s 190" play 8 big_odml.avi
    python3 - $C/big_odml.avi <<'EOF2'
import sys, struct
f = open(sys.argv[1], 'r+b'); end = 8 + struct.unpack('<I', f.read(8)[4:])[0]
f.seek(end - (16 << 20)); d = f.read(16 << 20); i = d.rfind(b'idx1')
f.seek(end - (16 << 20) + i); f.write(b'IDX_')
EOF2
    OPTS="-s 190" play 8 big_odml.avi
    rm -f $C/big_odml.avi       # 2.7 GB; made again next time
fi

echo "== mp4play: QuickTime (.mov) and MP4: sound against ffmpeg's decoding, timing, jumps"
# with players of their own build, whatever MJPEG was given for the rest
make -s O=build-mjpeg MJPEG=1 aviplay-sim mp4play-sim && mkdir -p tests/bin &&
    mv aviplay-sim tests/bin/aviplay-mjpeg-sim && mv mp4play-sim tests/bin/mp4play-mjpeg-sim
QV="-f lavfi -i testsrc2=size=320x240:rate=25 -f lavfi -i sine=frequency=1000:sample_rate=44100:beep_factor=4 -t 10"
qt() { n=$1; shift; [ -f $C/$n ] || ffmpeg -v error -y $QV "$@" $C/$n; }
qt qt_twos.mov -c:v mpeg4 -q:v 3 -c:a pcm_s16be                    # movie header at the end
qt qt_divx_sowt.mov -c:v mpeg4 -vtag DIVX -q:v 3 -c:a pcm_s16le -movflags faststart  # glbl
qt qt_ulaw.mov -c:v mpeg4 -q:v 3 -c:a pcm_mulaw -ar 8000 -ac 1
qt qt_ima4.mov -c:v mpeg4 -q:v 3 -c:a adpcm_ima_qt -ac 2
qt qt_mp3.mov -c:v mpeg4 -q:v 3 -c:a libmp3lame -b:a 128k           # edit list: MP3 delay
qt qt_ac3.mov -c:v mpeg4 -q:v 3 -c:a ac3 -ar 48000 -ac 2
qt qt_bframes.mov -c:v mpeg4 -q:v 3 -bf 2 -c:a pcm_s16be            # edit list: B-frames
qt qt_mjpeg_u8.mov -c:v mjpeg -q:v 3 -c:a pcm_u8 -ac 1 -ar 11025
qt iso_mp4v_mp3.mp4 -c:v mpeg4 -q:v 3 -c:a libmp3lame
qt qt_vorbis.mov -c:v mpeg4 -vtag DIVX -q:v 3 -c:a libvorbis       # sound not played
qt h264_aac.mp4 -c:v libx264 -c:a aac
qt mp4v_aac_mono.mp4 -c:v mpeg4 -q:v 3 -c:a aac -ac 1 -ar 48000
[ -f $C/h264_aac51.mp4 ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 \
    -f lavfi -i "aevalsrc=0.4*sin(440*2*PI*t)|0.3*sin(660*2*PI*t)|0.2*sin(300*2*PI*t)|0.1*sin(60*2*PI*t)|0.2*sin(800*2*PI*t)|0.2*sin(500*2*PI*t):s=48000:c=5.1" \
    -t 10 -c:v libx264 -c:a aac -b:a 384k -movflags faststart $C/h264_aac51.mp4
for f in qt_twos.mov qt_divx_sowt.mov qt_ulaw.mov qt_ima4.mov qt_mp3.mov qt_ac3.mov \
         qt_bframes.mov qt_mjpeg_u8.mov iso_mp4v_mp3.mp4 qt_vorbis.mov h264_aac.mp4 \
         mp4v_aac_mono.mp4 h264_aac51.mp4; do
    echo "== $f"
    rm -f tests/dump.raw
    SIM_DUMP=tests/dump.raw timeout 12 tests/bin/mp4play-mjpeg-sim $C/$f 2>tests/trace.txt || true
    grep -v TRACE tests/trace.txt | grep -v SIM
    if [ -s tests/dump.raw ]; then
        ch=$(ffprobe -v error -select_streams a:0 -show_entries stream=channels -of csv=p=0 $C/$f | tr -d ,)
        ac=; [ "$ch" -gt 2 ] && { ac="-ac 2"; ch=2; }   # 5.1: ffmpeg's own stereo mixdown
        ffmpeg -v error -y -i $C/$f -vn $ac -f s16le tests/ref.raw
        python3 tests/snr.py tests/dump.raw tests/ref.raw $ch
    fi
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0' || true
done
for f in qt_ima4.mov qt_bframes.mov qt_mjpeg_u8.mov h264_aac51.mp4; do
    echo "== $f: from 4.5 s"
    timeout 4 tests/bin/mp4play-mjpeg-sim -s 4.5 $C/$f 2>tests/trace.txt || true
    python3 tests/analyse.py tests/trace.txt
done
echo "== AAC decoder (aacdec.c) alone: ADTS streams against ffmpeg's decoding"
# all of AAC-LC's tools: short windows, M/S, intensity, PNS, TNS; sampling
# rates with their own band tables; 5.1 mixed down. fdkaac and faac, if
# there, make KBD windows and other choices than ffmpeg's encoder.
cc -O2 -o tests/aacdump tests/aacdump.c aacdec.c -lm
A=tests/clips/aac; mkdir -p $A
ST="aevalsrc=0.3*sin(440*2*PI*t)+0.1*sin(3000*2*PI*t)*sin(t)+0.3*(random(0)-0.5)*lt(mod(t\\,0.37)\\,0.01)+0.05*(random(1)-0.5)|0.25*sin(554*2*PI*t)+0.1*sin(3000*2*PI*t)*cos(t)+0.3*(random(2)-0.5)*lt(mod(t\\,0.29)\\,0.008)+0.05*(random(3)-0.5):s=48000:c=stereo"
S51="aevalsrc=0.4*sin(440*2*PI*t)+0.2*(random(0)-0.5)*lt(mod(t\\,0.3)\\,0.01)|0.3*sin(660*2*PI*t)|0.2*sin(300*2*PI*t)|0.1*sin(60*2*PI*t)|0.2*sin(800*2*PI*t)+0.05*(random(1)-0.5)|0.2*sin(500*2*PI*t):s=48000:c=5.1"
aac() { n=$1; shift; [ -f $A/$n.aac ] || ffmpeg -v error -y -f lavfi -i "$ST" -t 10 -c:a aac "$@" $A/$n.aac; }
aac st160 -b:a 160k
aac st48_tools -b:a 48k -aac_is 1 -aac_pns 1 -aac_tns 1
aac st44 -b:a 128k -ar 44100
aac st32k -b:a 64k -ar 32000
aac st24k -b:a 32k -ar 24000
aac st16k_ms -b:a 24k -ar 16000 -aac_ms 1
aac st96k -b:a 256k -ar 96000
aac mono -b:a 64k -ac 1
[ -f $A/s51.aac ] || ffmpeg -v error -y -f lavfi -i "$S51" -t 8 -c:a aac -b:a 384k $A/s51.aac
if command -v fdkaac >/dev/null; then
    [ -f $A/st.wav ] || ffmpeg -v error -y -f lavfi -i "$ST" -t 10 $A/st.wav
    [ -f $A/s51.wav ] || ffmpeg -v error -y -f lavfi -i "$S51" -t 8 $A/s51.wav
    [ -f $A/fdk128.aac ] || fdkaac -S -f 2 -b 128 $A/st.wav -o $A/fdk128.aac
    [ -f $A/fdk_vbr.aac ] || fdkaac -S -f 2 -m 2 $A/st.wav -o $A/fdk_vbr.aac
    [ -f $A/fdk51.aac ] || fdkaac -S -f 2 -b 384 $A/s51.wav -o $A/fdk51.aac
fi
for f in $A/*.aac; do
    printf "%s: " "$(basename $f)"
    tests/aacdump $f tests/dump.raw 2>&1 | tail -1 | tr '\n' ' '
    ffmpeg -v error -y -i $f -ac 2 -f s16le tests/ref.raw
    case $f in */mono.aac) ffmpeg -v error -y -i $f -f s16le tests/ref.raw; ch=1;; *) ch=2;; esac
    python3 tests/snr.py tests/dump.raw tests/ref.raw $ch
done
rm -f tests/dump.raw tests/ref.raw

echo "== H.264 decoder (ffvdec.c, FFmpeg 0.6.7's) alone: pictures as ffmpeg's"
# H.264 decoding is exact: every picture must be ffmpeg's, byte for byte
make -s mp4play-sim
cc -I./third_party/config/ffmpeg -I./third_party/ffmpeg -I./video -o tests/h264dump \
    tests/h264dump.c ffvdec.c build/libff-h.a -lm
H=tests/clips/h264; mkdir -p $H
h264() {  # h264 <name> <size> <x264 options...>: encode, decode both ways, compare
    n=$1 s=$2; shift 2
    [ -f $H/$n.mp4 ] || ffmpeg -v error -y -f lavfi -i "testsrc2=s=$s:r=24000/1001:d=3,noise=alls=8:allf=t" \
        -c:v libx264 -pix_fmt yuv420p "$@" $H/$n.mp4
    python3 tests/mp4samples.py $H/$n.mp4 tests/avcc.bin tests/frames.bin
    printf '%s %s: ' $n $s; tests/h264dump tests/avcc.bin tests/frames.bin tests/out.yuv | tr '\n' ' '
    ffmpeg -v error -y -i $H/$n.mp4 -f rawvideo -pix_fmt yuv420p tests/ref.yuv
    cmp -s tests/out.yuv tests/ref.yuv && echo "identical to ffmpeg's" || echo "DIFFERENT from ffmpeg's"
}
h264 baseline 640x480 -profile:v baseline
h264 main_bf3 1152x480 -profile:v main -bf 3 -b_strategy 2
h264 high_film 1280x536 -profile:v high -b:v 1500k
h264 high_wp 856x480 -x264-params b-pyramid=none:ref=5:weightp=2:weightb=1
h264 cavlc 720x400 -profile:v high -coder 0
h264 odd_1924 1924x1040 -preset veryfast
h264 odd_1148 1148x480 -preset veryfast
h264 odd_730 730x408 -preset veryfast
h264 odd_1480 1480x620 -preset veryfast
h264 paff 720x576 -flags +ildct -x264-params tff=1 -preset veryfast
h264 mbaff 720x576 -flags +ildct+ilme -x264-params tff=1 -preset veryfast
h264 level41_ref16 1280x720 -preset veryslow -refs 16 -x264-params level=4.1
echo "== H.264 decoder on damaged streams (error concealment): it goes through each"
for n in high_film cavlc mbaff high_wp; do
    python3 tests/mp4samples.py $H/$n.mp4 tests/avcc.bin tests/frames.bin
    python3 - tests/frames.bin <<'EOF2'
import struct, random, sys
random.seed(7)                  # flipped bits in some samples, one cut short
d = bytearray(open(sys.argv[1], 'rb').read()); o = bytearray(); i = k = 0
while i + 4 <= len(d):
    n = struct.unpack('<I', d[i:i + 4])[0]; s = bytearray(d[i + 4:i + 4 + n])
    if k and n > 40 and random.random() < 0.2:
        for _ in range(random.randint(1, 6)):
            p = random.randint(8, n - 1); s[p] ^= 1 << random.randint(0, 7)
    if k == 20 and n > 100:
        s = s[:n // 2]
    o += struct.pack('<I', len(s)) + s; i += 4 + n; k += 1
open(sys.argv[1], 'wb').write(o)
EOF2
    printf '%s damaged: ' $n; tests/h264dump tests/avcc.bin tests/frames.bin tests/out.yuv || echo "FAILED"
done
rm -f tests/avcc.bin tests/frames.bin tests/out.yuv

echo "== mp4play: each picture shown at its time (its luma against ffmpeg's frame of that time)"
[ -f $C/h264_film.mp4 ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=24000/1001 \
    -f lavfi -i sine=frequency=1000:sample_rate=44100:beep_factor=4 -t 20 -c:v libx264 -g 48 -c:a aac $C/h264_film.mp4
ffmpeg -v error -y -i $C/h264_film.mp4 -f rawvideo -pix_fmt yuv420p tests/ref.yuv
[ -f $C/h264_noedts.mp4 ] || ffmpeg -v error -y -i $C/h264_film.mp4 -c copy -use_editlist 0 $C/h264_noedts.mp4
for o in "" "-s 3.3" "-s 6.9"; do
    echo "== h264_film.mp4 $o"
    timeout 6 ./mp4play-sim $o $C/h264_film.mp4 2>tests/trace.txt || true
    grep -v TRACE tests/trace.txt | grep -v SIM
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
    python3 tests/h264check.py tests/trace.txt tests/ref.yuv 320 240
done
echo "== h264_drop.mp4: B-frames missing (filler): each picture still at its own time"
python3 tests/h264drop.py $C/h264_film.mp4 $C/h264_drop.mp4 10 > /dev/null
for o in "" "-s 7.3"; do
    printf '%s: ' "${o:-from the start}"
    timeout 6 ./mp4play-sim $o $C/h264_drop.mp4 2>tests/trace.txt || true
    python3 tests/h264check.py tests/trace.txt tests/ref.yuv 320 240
done
echo "== h264_noedts.mp4 (no edit list: the first picture at its composition time, frame 2)"
timeout 6 ./mp4play-sim $C/h264_noedts.mp4 2>tests/trace.txt || true
python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
python3 tests/h264check.py tests/trace.txt tests/ref.yuv 320 240 2
echo "== h264_interlaced.mp4: field-coded, cropped 384 -> 360 rows (more than FFmpeg 0.6 crops)"
[ -f $C/h264_interlaced.mp4 ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=640x360:rate=25 -t 4 \
    -c:v libx264 -x264-params interlaced=1 -pix_fmt yuv420p $C/h264_interlaced.mp4
ffmpeg -v error -y -i $C/h264_interlaced.mp4 -f rawvideo -pix_fmt yuv420p tests/ref_il.yuv
timeout 6 ./mp4play-sim $C/h264_interlaced.mp4 2>tests/trace.txt || true
grep -v TRACE tests/trace.txt | grep -v SIM
python3 tests/h264check.py tests/trace.txt tests/ref_il.yuv 640 360
rm -f tests/ref_il.yuv

echo "== mp4play: pause, frame steps, jumps, click"
./mp4play-sim -s 2 $C/h264_film.mp4 2>tests/trace.txt &
PLAYER=$!
sleep 2; tests/xkey key space; sleep 1; tests/xkey key period; tests/xkey key period; sleep 0.5
tests/xkey key space; sleep 1.5; tests/xkey key Right; sleep 1.5; tests/xkey key Left; sleep 1
tests/xkey click 100; sleep 1.5; tests/xkey key Home; sleep 1.5; tests/xkey key q
wait $PLAYER || true
python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
python3 tests/h264check.py tests/trace.txt tests/ref.yuv 320 240
if command -v taskset > /dev/null; then
    echo "== mp4play on a slow machine: 1080p with a quarter of one CPU; behind, pictures"
    echo "   are dropped (every sample is still decoded), but each one shown is right"
    [ -f $C/slow_h264.mp4 ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=1920x1080:rate=24000/1001 \
        -f lavfi -i sine=frequency=500:sample_rate=48000 -t 12 -c:v libx264 -preset fast -g 48 \
        -c:a aac $C/slow_h264.mp4
    ffmpeg -v error -y -i $C/slow_h264.mp4 -f rawvideo -pix_fmt yuv420p tests/ref.yuv
    BUSY=
    for i in 1 2 3; do taskset -c 0 sh -c 'while :; do :; done' & BUSY="$BUSY $!"; done
    timeout 10 taskset -c 0 ./mp4play-sim $C/slow_h264.mp4 2> tests/trace.txt || true
    kill $BUSY 2> /dev/null || true
    wait $BUSY 2> /dev/null || true
    python3 tests/analyse.py tests/trace.txt | grep '^seg 1'
    python3 tests/h264check.py tests/trace.txt tests/ref.yuv 1920 1080
fi
rm -f tests/ref.yuv mp4play-sim

echo "== interlaced Motion-JPEG (a JPEG a field, as capture cards): full height, woven"
if [ ! -f $C/mjpeg_fields.avi ]; then
    mkdir -p tests/fields
    for fl in top bottom; do
        ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 -t 4 -vf field=$fl \
            -q:v 3 tests/fields/$fl%03d.jpg
    done
    python3 - $C/mjpeg_fields.avi <<'EOF2'
import struct, sys, glob
W, H = 320, 240
t = sorted(glob.glob('tests/fields/top*.jpg')); b = sorted(glob.glob('tests/fields/bottom*.jpg'))
frames = [open(x, 'rb').read() + open(y, 'rb').read() for x, y in zip(t, b)]
N = len(frames)
def chunk(i, d): return i + struct.pack('<I', len(d)) + d + (b'\0' if len(d) & 1 else b'')
def lst(i, d): return b'LIST' + struct.pack('<I', len(d) + 4) + i + d
avih = struct.pack('<14I', 40000, 0, 0, 0x10, N, 0, 1, 0, W, H, 0, 0, 0, 0)
strh = b'vidsMJPG' + struct.pack('<IHHIIIIIIIIhhhh', 0, 0, 0, 0, 1, 25, 0, N, 0, 0xFFFFFFFF, 0, 0, 0, W, H)
strf = struct.pack('<IiiHH4sIiiII', 40, W, H, 1, 24, b'MJPG', W * H * 3, 0, 0, 0, 0)
movi = b''; idx = b''
for f in frames:
    idx += b'00dc' + struct.pack('<III', 0x10, len(movi) + 4, len(f)); movi += chunk(b'00dc', f)
body = b'AVI ' + lst(b'hdrl', chunk(b'avih', avih) + lst(b'strl', chunk(b'strh', strh) +
       chunk(b'strf', strf))) + lst(b'movi', movi) + chunk(b'idx1', idx)
open(sys.argv[1], 'wb').write(b'RIFF' + struct.pack('<I', len(body)) + body)
EOF2
    rm -rf tests/fields
fi
timeout 3 tests/bin/aviplay-mjpeg-sim $C/mjpeg_fields.avi 2>tests/trace.txt || true
grep -v TRACE tests/trace.txt | grep -v SIM      # no "picture is 320x120"
echo "== Motion-JPEG AVI without Huffman tables in its frames (AVI1: the standard ones)"
if [ ! -f $C/mjpeg_avi1.avi ]; then
    ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=15 -f lavfi -i sine=sample_rate=11025 \
        -t 6 -c:v mjpeg -huffman default -q:v 4 -c:a pcm_u8 -ac 1 tests/clips/dht.avi
    python3 - tests/clips/dht.avi $C/mjpeg_avi1.avi <<'EOF2'
import struct, sys
d = open(sys.argv[1], 'rb').read()
def strip(j):                       # a frame without its DHT segments
    out = bytearray(j[:2]); i = 2
    while i + 4 <= len(j) and j[i] == 0xFF:
        m = j[i + 1]; l = j[i + 2] << 8 | j[i + 3]
        if m != 0xC4: out += j[i:i + 2 + l]
        i += 2 + l
        if m == 0xDA: break
    return bytes(out + j[i:])
def walk(s, e):                     # the same chunks, frames stripped, no idx1
    o = bytearray(); i = s
    while i + 8 <= e:
        t = d[i:i + 4]; n = struct.unpack('<I', d[i + 4:i + 8])[0]
        if t == b'LIST':
            inner = walk(i + 12, i + 8 + n)
            o += b'LIST' + struct.pack('<I', len(inner) + 4) + d[i + 8:i + 12] + inner
        elif t != b'idx1':
            p = d[i + 8:i + 8 + n]
            if t == b'00dc': p = strip(p)
            o += t + struct.pack('<I', len(p)) + p + (b'\0' if len(p) & 1 else b'')
        i += 8 + n + (n & 1)
    return o
body = b'AVI ' + walk(12, len(d))
open(sys.argv[2], 'wb').write(b'RIFF' + struct.pack('<I', len(body)) + body)
EOF2
    rm -f tests/clips/dht.avi
fi
timeout 4 tests/bin/aviplay-mjpeg-sim $C/mjpeg_avi1.avi 2>tests/trace.txt || true
python3 tests/analyse.py tests/trace.txt         # pictures, not none
rm -rf tests/dump.raw tests/ref.raw build-mjpeg

echo "== MPEG-4 ASP and DivX 3: each picture as ffmpeg's (same IDCT), at its own time, from"
echo "   the start and after a jump. FFV_SHIFT=1: AVI files keep B-frames in decoding order,"
echo "   which ffmpeg shows a frame later than they were made"
M4="-f lavfi -i testsrc2=size=352x288:rate=25 -f lavfi -i sine=frequency=1000:sample_rate=44100:beep_factor=4 -t 6"
m4() { f=$1; shift; [ -f $C/$f ] || ffmpeg -v error -y $M4 "$@" -c:a libmp3lame $C/$f; }
m4 m4_xvid.avi  -c:v libxvid -bf 0 -g 50 -vtag XVID
m4 m4_gmc.avi   -c:v libxvid -bf 0 -g 50 -q:v 4 -flags +qpel -gmc 1 -vtag XVID
m4 m4_b.avi     -c:v mpeg4 -bf 1 -b_strategy 0 -g 50 -q:v 4 -vtag XVID
m4 m4_qpel.avi  -c:v mpeg4 -bf 2 -g 50 -q:v 4 -flags +qpel+mv4 -vtag DX50
m4 m4_ilace.avi -c:v mpeg4 -bf 0 -g 50 -q:v 4 -flags +ildct+ilme -top 1 -vtag XVID
m4 m4_part.avi  -c:v mpeg4 -bf 1 -g 50 -q:v 5 -data_partitioning 1 -ps 400 -vtag XVID
m4 m4_odd.avi   -vf crop=200:150 -c:v mpeg4 -bf 0 -g 50 -q:v 4 -vtag XVID
m4 m4_div3.avi  -c:v msmpeg4 -g 50 -q:v 4 -vtag DIV3
# packed B-frames, as DivX and Xvid for Windows write them (ffmpeg cannot)
[ -f $C/m4_packed.avi ] || python3 tests/packavi.py $C/m4_b.avi $C/m4_packed.avi
make -s aviplay-sim
for x in m4_xvid:0 m4_gmc:0 m4_b:1 m4_packed:1 m4_qpel:1 m4_ilace:0 m4_part:1 m4_odd:0 m4_div3:0; do
    f=${x%:*}
    for o in "" "-s 3.3"; do
        printf '%s %s: ' $f "$o"
        timeout 8 ./aviplay-sim $o $C/$f.avi 2>tests/trace.txt || true
        FFV_IDCT=simple FFV_SHIFT=${x#*:} python3 tests/ffvcheck.py tests/trace.txt $C/$f.avi
    done
done
echo "== MPEG-4: a flash and a beep of the same moment (4 s), with B-frames: shown together"
[ -f $C/m4_sync.avi ] || ffmpeg -v error -y \
    -f lavfi -i "color=black:s=320x240:r=25:d=6,drawbox=c=white:t=fill:enable='gte(n,100)'" \
    -f lavfi -i "aevalsrc='if(gte(t,4),0.8*sin(2*PI*1000*t),0)':s=48000:d=6" \
    -c:v mpeg4 -bf 2 -q:v 2 -vtag XVID -c:a pcm_s16le $C/m4_sync.avi
timeout 8 ./aviplay-sim $C/m4_sync.avi 2>tests/trace.txt || true
awk '/^TRACE h264 frame/ { if (n++ && $6 != last && !t) t = $8; last = $6 } END { printf "flash at %.2f s\n", t }' tests/trace.txt
echo "== MPEG-4: dropped frames (empty chunks) after the first picture: it is shown at once"
timeout 2 ./aviplay-sim $C/xvid_mp3.avi 2>tests/trace.txt || true
awk '/^TRACE pts/ { print "first picture at", substr($2, 5); exit }' tests/trace.txt
A12="ffmpeg -v error -y -f lavfi -i testsrc2=size=398x290:rate=25"
[ -f $C/avi_mpg1.avi ] || $A12 -t 8 -c:v mpeg1video -q:v 4 -bf 0 -g 12 -vtag mpg1 $C/avi_mpg1.avi
[ -f $C/avi_mpg2.avi ] || $A12 -t 8 -c:v mpeg2video -q:v 4 -bf 2 -g 15 -vtag mpg2 $C/avi_mpg2.avi
[ -f $C/avi_mpg1_drop.avi ] || $A12 -t 8 -vf "select=mod(n+1\\,10)" -c:v mpeg1video -q:v 4 -bf 0 \
    -g 12 -vtag 0x10000001 $C/avi_mpg1_drop.avi
echo "== damaged MPEG-4, DivX 3 and MPEG-1/2 AVI files, under AddressSanitizer: no errors, no hang"
make -s O=build-asan aviplay-sim CFLAGS="-fsanitize=address -fno-omit-frame-pointer -g" LDFLAGS="-fsanitize=address"
for f in m4_packed m4_qpel m4_gmc m4_part m4_ilace m4_div3 avi_mpg1 avi_mpg2; do
    for seed in 1 2 3; do
        python3 tests/damage.py $C/$f.avi tests/damaged.avi $seed
        r=0; timeout 20 ./aviplay-sim -n -s 1 tests/damaged.avi 2>tests/trace.txt || r=$?
        echo "$f $seed: exit $r, AddressSanitizer errors: $(grep -c 'ERROR: AddressSanitizer' tests/trace.txt)"
    done
done
rm -rf tests/damaged.avi aviplay-sim build-asan
[ -f $C/div3_mp3.avi ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=640x352:rate=25 \
    -f lavfi -i "sine=frequency=800:sample_rate=44100:beep_factor=4" -t 20 \
    -c:v msmpeg4 -vtag DIV3 -b:v 900k -g 125 -c:a libmp3lame -b:a 128k $C/div3_mp3.avi
make -s aviplay-sim                 # the sections above built others
OPTS=      play 7 div3_mp3.avi
OPTS="-s 13.3" play 5 div3_mp3.avi
grep 'TRACE seek' tests/trace.txt

echo "== a slow machine: 1080p50 with a quarter of one CPU; behind, frames are dropped"
echo "   (B-frames not decoded, no pictures for late frames, a jump to a key frame)"
if command -v taskset > /dev/null; then
    SLOW="-f lavfi -i testsrc2=size=1920x1080:rate=50 -f lavfi -i sine=frequency=500:sample_rate=48000 -t 12"
    [ -f $C/slow_xvid.avi ] || ffmpeg -v error -y $SLOW -c:v libxvid -vtag XVID -bf 2 -q:v 4 -g 250 \
        -c:a libmp3lame -b:a 128k $C/slow_xvid.avi
    [ -f $C/slow_mpeg2.mpg ] || ffmpeg -v error -y $SLOW -c:v mpeg2video -bf 2 -q:v 4 -g 25 \
        -c:a mp2 -b:a 192k -f vob $C/slow_mpeg2.mpg
    make -s aviplay-sim mpegplay-sim
    BUSY=
    for i in 1 2 3; do taskset -c 0 sh -c 'while :; do :; done' & BUSY="$BUSY $!"; done
    for x in aviplay-sim:slow_xvid.avi mpegplay-sim:slow_mpeg2.mpg; do
        timeout 10 taskset -c 0 ./${x%%:*} $C/${x#*:} 2> tests/trace.txt || true
        printf '%s: %s pictures; ' ${x#*:} $(grep -c 'TRACE pts' tests/trace.txt)
        python3 tests/analyse.py tests/trace.txt | grep '^seg 1'
    done
    kill $BUSY 2> /dev/null || true
    wait $BUSY 2> /dev/null || true
else
    echo "   (no taskset: skipped)"
fi

echo "== aviplay: two files of different sizes in a row, with subtitles (UTF-8 with"
echo "   tags and a long line, Windows-1252, UTF-16), resized meanwhile; AddressSanitizer"
[ -f $C/pal169.avi ] || ffmpeg -v error -y -f lavfi -i "testsrc2=size=720x576:rate=25" \
    -f lavfi -i "sine=frequency=440:sample_rate=48000" -t 4 -c:v libxvid -aspect 16:9 \
    -vtag XVID -c:a libmp3lame $C/pal169.avi
python3 - "$C" <<'EOF'
import sys
c = sys.argv[1]
utf8 = ("1\n00:00:16,000 --> 00:00:30,000\n<i>Æbler</i>, øl og {\\an8}både, and a line too "
        "long for a small window, which must wrap onto several lines without trouble.\n\n")
open(c + '/r404.srt', 'w', encoding='utf-8').write('\ufeff' + utf8.replace('\n', '\r\n'))
open(c + '/pal169.SRT', 'wb').write("1\n00:00:00,100 --> 00:00:04,000\nÅrhus ½ «x»\n".encode('cp1252'))
EOF
make -s O=build-asan aviplay-sim CFLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
    LDFLAGS="-fsanitize=address"
# from 15 s: the first file lasts 5 s, so the first n comes while it plays
# (subtitles from 16 s)
./aviplay-sim -s 15 $C/r404.avi $C/pal169.avi $C/r404.avi 2>tests/trace.txt &
PLAYER=$!
sleep 1.5
for k in x z s s; do
    tests/xkey key $k
    for i in 1 2 3; do tests/xkey resize 1000 700; sleep 0.1; tests/xkey resize 160 100; sleep 0.1; done
done
tests/xkey key n; sleep 2; tests/xkey resize 300 200; sleep 0.5; tests/xkey key n; sleep 2; tests/xkey key q
wait $PLAYER || true
grep -v TRACE tests/trace.txt | grep -v SIM
echo "AddressSanitizer errors: $(grep -c 'ERROR: AddressSanitizer' tests/trace.txt)"
rm -rf aviplay-sim build-asan

# ---------------------------------------------------------------- mpegplay
M=tests/clips
SRC="-f lavfi -i testsrc2=size=720x576:rate=25 -f lavfi -i sine=frequency=1000:sample_rate=48000:beep_factor=4"
[ -f $M/vcd.mpg ] || ffmpeg -v error -y $SRC -t 30 -target pal-vcd $M/vcd.mpg
[ -f $M/dvd_ac3.mpg ] || ffmpeg -v error -y $SRC -t 30 -target pal-dvd $M/dvd_ac3.mpg
[ -f $M/dvd_lpcm.vob ] || ffmpeg -v quiet -y $SRC -t 20 -c:v mpeg2video -b:v 4M -g 15 -bf 2 \
    -c:a pcm_s16be -ar 48000 -ac 2 -f vob $M/dvd_lpcm.vob
[ -f $M/ntsc169_mp2.mpg ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=720x480:rate=30000/1001 \
    -f lavfi -i sine=frequency=700:sample_rate=44100 -t 20 -c:v mpeg2video -b:v 3M -g 18 \
    -bf 2 -aspect 16:9 -c:a mp2 -b:a 192k -f mpeg $M/ntsc169_mp2.mpg
[ -f $M/longgop.mpg ] || ffmpeg -v error -y $SRC -t 40 -c:v mpeg2video -b:v 3M -g 250 -bf 2 \
    -c:a mp2 -f mpeg $M/longgop.mpg
# interlaced: 50 pictures a second woven into 25 frames of two fields
[ -f $M/interlaced.mpg ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=720x576:rate=50 \
    -f lavfi -i sine=frequency=440:sample_rate=48000 -t 10 \
    -vf tinterlace=mode=interleave_top,setfield=tff -c:v mpeg2video -b:v 6M \
    -flags +ildct+ilme -top 1 -c:a mp2 -f mpeg $M/interlaced.mpg
[ -f $M/vcd.dat ] || python3 -c "
# VCD .dat: RIFF CDXA around 2352-byte mode 2 form 2 sectors
import struct
d = open('$M/vcd.mpg', 'rb').read()
head = b'\\x00' + b'\\xff' * 10 + b'\\x00' + bytes([0, 2, 0, 2]) + bytes([1, 1, 0x64, 0x80]) * 2
data = b''.join(head + d[i:i + 2324].ljust(2324, b'\\0') + b'\\0' * 4 for i in range(0, len(d), 2324))
riff = b'CDXA' + b'fmt ' + struct.pack('<I', 16) + b'\\0' * 16 + b'data' + struct.pack('<I', len(data)) + data
open('$M/vcd.dat', 'wb').write(b'RIFF' + struct.pack('<I', len(riff)) + riff)"

mplay() {  # mplay <seconds> <file> [env...]
    t=$1; f=$2; shift 2
    echo "== mpegplay $f $*"
    timeout $t env "$@" ./mpegplay-sim $OPTS $M/$f 2>tests/trace.txt || true
    grep -v TRACE tests/trace.txt | grep -v SIM
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0 frames 0'
}
make -s mpegplay-sim
OPTS="-s 2" mplay 8 vcd.mpg
OPTS="-s 2" mplay 8 vcd.dat
OPTS="-s 2" mplay 8 dvd_ac3.mpg
OPTS="-s 2" mplay 8 dvd_lpcm.vob
OPTS="-s 2" mplay 8 ntsc169_mp2.mpg
OPTS="-s 2" mplay 8 dvd_ac3.mpg SIM_MODE=oss SIM_FRAG=6144 SIM_WHOLE=1 SIM_BUF=256

echo "== mpegplay: jumps with key frames 10 s apart"
./mpegplay-sim -s 17 $M/longgop.mpg 2>tests/trace.txt &
PLAYER=$!
sleep 2; tests/xkey key Right; sleep 1.5; tests/xkey key Left; sleep 1.5; tests/xkey key Left
sleep 1.5; tests/xkey key q; wait $PLAYER
grep 'TRACE seek' tests/trace.txt; python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'

echo "== mpegplay: bare video streams (.m1v, .m2v): length, jumps, timing"
[ -f $M/cif.m1v ] || ffmpeg -v error -y -f lavfi -i testsrc=size=352x288:rate=25 -t 30 \
    -c:v mpeg1video -b:v 1.2M -g 12 -bf 2 -f mpeg1video $M/cif.m1v
[ -f $M/hd_df.m2v ] || ffmpeg -v error -y -f lavfi -i testsrc=size=1920x1080:rate=30000/1001 \
    -t 30 -c:v mpeg2video -b:v 15M -maxrate 20M -bufsize 9M -g 15 -bf 2 \
    -timecode "00:00:00;00" -f mpeg2video $M/hd_df.m2v
[ -f $M/longgop_tc10h.m2v ] || ffmpeg -v error -y -f lavfi -i testsrc=size=720x576:rate=25 \
    -t 40 -c:v mpeg2video -b:v 4M -g 250 -bf 2 -timecode 10:00:00:00 -f mpeg2video \
    $M/longgop_tc10h.m2v
# 5 fps: one of the unofficial frame rates (webcam software)
[ -f $M/cam5.m1v ] || ffmpeg -v error -y -f lavfi -i testsrc=size=352x290:rate=5 -t 23 \
    -c:v mpeg1video -strict unofficial -b:v 300k -g 7 -f mpeg1video $M/cam5.m1v
python3 - $M <<'EOF2'
import sys
m = sys.argv[1]
# all GOP time codes zero: timed by the position in the file
d = bytearray(open(m + '/cif.m1v', 'rb').read()); i = d.find(b'\0\0\1\xb8')
while i >= 0:
    d[i + 4] &= 0x80; d[i + 5] = 0x08; d[i + 6] = 0; d[i + 7] &= 0x7f
    i = d.find(b'\0\0\1\xb8', i + 4)
open(m + '/cif_notc.m1v', 'wb').write(d)
# only the first sequence header
d = open(m + '/longgop_tc10h.m2v', 'rb').read(); out = bytearray(); i = 0; first = True
while True:
    j = d.find(b'\0\0\1\xb3', i)
    if j < 0:
        out += d[i:]; break
    k = d.find(b'\0\0\1\xb8', j)
    out += d[i:k] if first else d[i:j]
    i = k; first = False
open(m + '/longgop_1seq.m2v', 'wb').write(out)
EOF2
for f in cif.m1v cif_notc.m1v cam5.m1v hd_df.m2v longgop_tc10h.m2v longgop_1seq.m2v; do
    for s in 0 17.5; do
        timeout 3 ./mpegplay-sim -s $s $M/$f 2>tests/trace.txt || true
        [ $s = 0 ] && grep -v TRACE tests/trace.txt | grep -v SIM
        python3 - $s <<'EOF2'
import re, sys
p = [float(m.group(1)) for m in (re.search(r'TRACE pts=(\S+)', l) for l in open('tests/trace.txt')) if m]
d = sorted(set(round(b - a, 3) for a, b in zip(p, p[1:])))
print("  from %s s: first picture %.3f, %d pictures, steps %s" % (sys.argv[1], p[0] if p else -1, len(p), d[:3]))
EOF2
    done
done

echo "== mpegplay: a program stream with one sequence header, begun in the middle"
python3 - $M/vcd.mpg tests/one_seq.mpg <<'EOF2'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); i = d.find(b'\0\0\1\xb3') + 4
while True:                         # the others become user data
    i = d.find(b'\0\0\1\xb3', i)
    if i < 0: break
    d[i + 3] = 0xb2
open(sys.argv[2], 'wb').write(d)
EOF2
timeout 2 ./mpegplay-sim -s 5 tests/one_seq.mpg 2>tests/trace.txt || true
echo "$(grep -c 'TRACE pts' tests/trace.txt) pictures (0: WRONG)"
rm -f tests/one_seq.mpg

echo "== mpegplay: MPEG-4 video in a program stream is not taken for MPEG-1"
ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 -t 3 -c:v mpeg4 -g 10 -f mpeg tests/m4ps.mpg
timeout 2 ./mpegplay-sim tests/m4ps.mpg 2>&1 | grep -v 'TRACE\|SIM' || true
rm -f tests/m4ps.mpg

echo "== MPEG-1/2 decoder (mpeg12dec.c) alone: against ffmpeg, its transform, damaged streams"
gcc -O2 -std=c99 -pedantic -Wall -Wextra -I. -o tests/m12dump tests/m12dump.c mpeg12dec.c
mkdir -p $C/m12
# M12KIT: the test kit with conformance streams, if there
python3 tests/m12check.py tests/m12dump ${M12KIT:--} $C/m12 || true
[ -z "$M12KIT" ] || python3 tests/m12headers.py tests/m12dump "$M12KIT" $C/m12 || true
gcc -O2 -I. -o tests/idcttest tests/idcttest.c -lm && tests/idcttest | tail -1
gcc -g -O1 -I. -fsanitize=address,undefined -o tests/m12fuzz tests/m12fuzz.c mpeg12dec.c
tests/m12fuzz 0 1000 $C/m12/m1_b.m1v $C/m12/m2_lace.m2v $C/m12/m2_ivlc.m2v $C/m12/m2_422.m2v 2>&1 | tail -1

echo "== MPEG-1/2 video in AVI (as old screen recorders write it): each picture at its time"
make -s aviplay-sim
for f in avi_mpg1 avi_mpg2 avi_mpg1_drop; do
    ffmpeg -v error -y -i $C/$f.avi -c:v copy -f mpeg2video tests/es.m2v 2>/dev/null
    for s in 0 2.4 2.48 3.36; do
        timeout 2 ./aviplay-sim -s $s $C/$f.avi 2>tests/trace.txt || true
        [ $s = 0 ] && grep fps tests/trace.txt
        echo "  -s $s: $(python3 tests/mpeg12avi.py tests/m12dump tests/es.m2v tests/trace.txt \
            $(case $f in *drop) echo 10;; esac))"
    done
done
rm -f tests/es.m2v

echo "== mpegplay: controls, two files, under AddressSanitizer"
rm -f mpegplay-sim
make -s O=build-asan mpegplay-sim CFLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
    LDFLAGS="-fsanitize=address"
./mpegplay-sim -s 5 $M/dvd_ac3.mpg $M/vcd.dat $M/interlaced.mpg 2>tests/trace.txt &
PLAYER=$!
sleep 1.5; tests/xkey key Right; sleep 1.2; tests/xkey key Left; sleep 1.2; tests/xkey click 540
sleep 1.5; tests/xkey key space; tests/xkey key period; tests/xkey key period; tests/xkey key h
for i in 1 2 3; do tests/xkey resize 1000 700; sleep 0.15; tests/xkey resize 200 120; sleep 0.15; done
tests/xkey key h; tests/xkey key space; sleep 0.5; tests/xkey key n; sleep 2
echo "second file: window $(tests/xkey geom)"; tests/xkey key Right; sleep 1.5; tests/xkey key n
sleep 2; tests/xkey key d; sleep 1; tests/xkey key d; sleep 1; tests/xkey key q
wait $PLAYER
grep -v 'TRACE pts' tests/trace.txt | grep -v SIM
python3 tests/analyse.py tests/trace.txt | grep '^seg [1-9]'
echo "AddressSanitizer errors: $(grep -c 'ERROR: AddressSanitizer' tests/trace.txt)"
rm -rf mpegplay-sim build-asan

echo "== wmvplay: ASF files: frames as ffmpeg's packets, sound as its decoding, each picture at its time"
make -s wmvplay-sim
W=tests/clips/asf; mkdir -p $W
WV="-f lavfi -i testsrc2=size=320x240:rate=25"; WS="-f lavfi -i sine=frequency=1000:sample_rate=44100:beep_factor=4"
[ -f $W/mp43_wma2.wmv ] || ffmpeg -v error -y $WV $WS -t 12 -c:v msmpeg4 -q:v 4 -c:a wmav2 -b:a 128k $W/mp43_wma2.wmv
[ -f $W/mp43_wma1_mono.wmv ] || ffmpeg -v error -y $WV -f lavfi -i sine=frequency=500:sample_rate=22050 -t 12 \
    -c:v msmpeg4 -q:v 4 -c:a wmav1 -b:a 32k -ac 1 $W/mp43_wma1_mono.wmv
[ -f $W/mp4s_mp3.asf ] || ffmpeg -v error -y $WV $WS -t 12 -c:v mpeg4 -vtag MP4S -bf 0 -q:v 4 \
    -c:a libmp3lame -b:a 128k -f asf $W/mp4s_mp3.asf
# frames dropped (as WMV encoders do): gaps in the times
[ -f $W/mp43_dropped.wmv ] || ffmpeg -v error -y -f lavfi \
    -i "testsrc2=size=320x240:rate=25,select='not(between(mod(n\\,50)\\,20\\,24))'" $WS -t 12 \
    -fps_mode vfr -c:v msmpeg4 -q:v 4 -c:a wmav2 $W/mp43_dropped.wmv
for f in mp43_wma2.wmv mp43_wma1_mono.wmv mp4s_mp3.asf mp43_dropped.wmv; do
    echo "== $f"
    rm -f tests/dump.raw
    SIM_DUMP=tests/dump.raw timeout 15 ./wmvplay-sim $W/$f 2>tests/trace.txt || true
    grep -v TRACE tests/trace.txt | grep -v SIM
    python3 tests/chunkcheck.py tests/trace.txt $W/$f
    python3 tests/ptscheck.py tests/trace.txt $W/$f
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
    # sound: from the first picture's time (0.04 s) on, against ffmpeg's;
    # MP3: its first two frames differ (the decoders start differently)
    ffmpeg -v error -y -i $W/$f -vn -f s16le tests/ref.raw
    python3 - $W/$f <<'EOF2'
import array, math, subprocess, sys
f = sys.argv[1]
rate = int(subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'a:0', '-show_entries',
       'stream=sample_rate', '-of', 'csv=p=0', f]).decode())
a = array.array('h', open('tests/dump.raw', 'rb').read())[0::2]
b = array.array('h', open('tests/ref.raw', 'rb').read())
off = round(0.04 * rate) + (3 if f.endswith('.asf') else 0)
skip = 2304 if f.endswith('.asf') else 0
n = min(len(a), len(b) - off) - skip
y = b[off + skip:off + skip + n]; x = a[skip:skip + n]
s = sum(v * v for v in y) / n; e = sum((p - q) ** 2 for p, q in zip(x, y)) / n
print('sound: %d samples, SNR %.0f dB' % (n, 10 * math.log10(s / max(e, 1e-6))))
EOF2
done
for o in "-s 3.3" "-s 7.9"; do
    echo "== mp43_dropped.wmv $o"
    timeout 6 ./wmvplay-sim $o $W/mp43_dropped.wmv 2>tests/trace.txt || true
    python3 tests/ptscheck.py tests/trace.txt $W/mp43_dropped.wmv
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
done
rm -f tests/dump.raw tests/ref.raw wmvplay-sim

echo "== WMV 7/8, MS-MPEG4 v2/v3 through FFmpeg (VC1=1): each picture ffmpeg's, at its own time"
make -s wmvplay-sim
W=tests/clips/asf
WV="-f lavfi -i testsrc2=size=352x288:rate=25"; WS="-f lavfi -i sine=frequency=1000:sample_rate=44100:beep_factor=4"
for c in wmv1 wmv2 msmpeg4v2:mp42 msmpeg4:mp43; do
    e=${c%%:*}; f=${c##*:}
    [ -f $W/$f.wmv ] || ffmpeg -v error -y $WV $WS -t 8 -g 50 -c:v $e -q:v 4 -c:a wmav2 $W/$f.wmv
done
for f in wmv1 wmv2 mp42 mp43; do
    for o in "" "-s 4.3"; do
        printf '%s.wmv %s: ' $f "$o"
        timeout 7 ./wmvplay-sim $o $W/$f.wmv 2>tests/trace.txt || true
        python3 tests/ffvcheck.py tests/trace.txt $W/$f.wmv
    done
done
python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
rm -f wmvplay-sim
echo "== WMA Pro (wmapro.c): the files in tests/clips/wmapro, if any (ffmpeg cannot make them)"
make -s wmvplay-sim
for f in tests/clips/wmapro/*.wmv tests/clips/wmapro/*.wma; do
    [ -f "$f" ] || continue
    ffmpeg -v error -y -i "$f" -vn -f s16le -ac 2 tests/ref.raw
    for o in "" "-s 0.5"; do
        rm -f tests/dump.raw
        timeout 12 env SIM_DUMP=tests/dump.raw ./wmvplay-sim $o "$f" 2>tests/trace.txt || true
        [ -z "$o" ] && grep -v TRACE tests/trace.txt | grep -v SIM
        python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
        python3 - "$f" "$o" <<'EOF2'
import array, math, subprocess, sys
f, o = sys.argv[1], sys.argv[2]
rate = int(subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'a:0', '-show_entries',
       'stream=sample_rate', '-of', 'csv=p=0', f]).decode())
a = array.array('h', open('tests/dump.raw', 'rb').read()); b = array.array('h', open('tests/ref.raw', 'rb').read())
best = None
# after a jump: from where it went (the video frame), as the trace says
t = [l.split() for l in open('tests/trace.txt') if l.startswith('TRACE seek')]
start = int(round(float(t[0][4]) * rate)) * 2 if o and t else 0
for off in range(start - 2 * 4096, start + 2 * 4097, 2):
    if off < 0: continue
    n = min(len(a), len(b) - off) - 2 * 2048        # (the first 2048 after a jump: the overlap)
    if n < 20000: continue
    st = max(2, n // 40000 * 2)
    s = e = 0.0
    for k in range(2 * 2048, n, st):
        y = b[off + k]; s += y * y; e += (a[k] - y) ** 2
    snr = 10 * math.log10(s / e) if e else 199
    if best is None or snr > best[0]: best = (snr, (off - start) // 2)
print('%s %s: sound SNR %.0f dB, %+d samples from its time' % (f.split('/')[-1], o or 'from the start', best[0], best[1]))
EOF2
    done
done
rm -f tests/dump.raw tests/ref.raw wmvplay-sim

echo "== aviplay AVI_H264=1 AVI_VC1=1 AVI_AAC=1 (as tinyvid has them): WMV and MS-MPEG4 AVI files, AAC"
make -s AVI_H264=1 AVI_VC1=1 AVI_AAC=1 aviplay-sim
for c in wmv2 msmpeg4v2:mp42 msmpeg4:div3; do
    e=${c%%:*}; f=${c##*:}
    [ -f $W/$f.avi ] || ffmpeg -v error -y $WV $WS -t 4 -g 50 -c:v $e -q:v 4 \
        $([ $f = div3 ] && echo -vtag DIV3) -c:a libmp3lame $W/$f.avi
    printf '%s.avi: ' $f
    timeout 6 ./aviplay-sim $W/$f.avi 2>tests/trace.txt || true
    python3 tests/ffvcheck.py tests/trace.txt $W/$f.avi
done
# AAC in AVI (format 0x00FF, its AudioSpecificConfig after the WAVEFORMATEX)
# (no noise substitution: its random noise cannot be the same after a jump)
[ -f $W/aac.avi ] || ffmpeg -v error -y $WV $WS -t 4 -c:v msmpeg4 -q:v 4 -c:a aac -b:a 128k -ac 2 -aac_pns 0 $W/aac.avi
for o in "" "-s 2.5"; do
    timeout 6 env SIM_DUMP=tests/dump.raw ./aviplay-sim $o $W/aac.avi 2>tests/trace.txt || true
    [ -z "$o" ] && grep -v TRACE tests/trace.txt | grep -v SIM
    ffmpeg -v error -y -i $W/aac.avi -vn -f s16le -ac 2 tests/ref.raw 2>/dev/null
    python3 - tests/dump.raw tests/ref.raw "$o" tests/trace.txt <<'EOF2'
import sys, array, math, re
a = array.array('h', open(sys.argv[1], 'rb').read()); b = array.array('h', open(sys.argv[2], 'rb').read())
m = re.search(r'TRACE seek [\d.]+ -> ([\d.]+)', open(sys.argv[4]).read())
start = 2 * round(float(m.group(1)) * 44100) if m and sys.argv[3] else 0
def snr(off, pts):
    n = min(len(a), len(b) - off) - 4096
    st = max(2, n // pts * 2); s = e = 0.0
    for k in range(4096, n, st):
        y = b[off + k]; s += y * y; e += (a[k] - y) ** 2
    return 10 * math.log10(s / e) if e else 199
d = max(range(-4096, 4097, 2), key=lambda d: snr(start + d, 1500) if start + d >= 0 else -999)
best = (snr(start + d, 40000), d // 2)
print('aac.avi %s: sound SNR %.0f dB, %+d samples from its time' % (sys.argv[3] or 'from the start', best[0], best[1]))
EOF2
done
rm -f tests/dump.raw tests/ref.raw
rm -f aviplay-sim; make -s aviplay-sim
./aviplay-sim -n $W/wmv2.avi 2>&1 | grep -v TRACE || true

echo "== odd files, as in samples.ffmpeg.org: each plays as its well-formed twin"
make -s aviplay-sim mp4play-sim wmvplay-sim mpegplay
O=tests/clips/odd; mkdir -p $O
# an AVI whose MP3 header says 0 channels and half the rate (tij-h264.avi)
[ -f $O/mp3.avi ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 \
    -f lavfi -i sine=frequency=1000:sample_rate=44100:beep_factor=4 -t 8 -c:v mpeg4 -vtag XVID \
    -c:a libmp3lame -b:a 128k -ac 2 $O/mp3.avi
# an ASF whose first video stream has no frames (wma2failure.wmv)
[ -f $O/two.wmv ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 \
    -f lavfi -i testsrc=size=320x240:rate=25 -f lavfi -i sine=frequency=1000:sample_rate=44100 -t 4 \
    -map 0 -map 1 -map 2 -c:v msmpeg4 -c:a wmav2 $O/two.wmv
# a QuickTime file that starts with a preview (pnot, PICT), no ftyp (pict0162.mov)
[ -f $O/src.mov ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=160x120:rate=15 \
    -f lavfi -i sine=frequency=700:sample_rate=7875 -t 4 -c:v mpeg4 -c:a pcm_s16be \
    -movflags +faststart -f mov $O/src.mov
# H.264 in an MPEG program stream (Aladin.mpg)
[ -f $O/h264ps.mpg ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=352x240:rate=30000/1001 \
    -f lavfi -i sine=sample_rate=44100 -t 4 -c:v libx264 -c:a mp2 -f vob $O/h264ps.mpg
# an AVI as an unfinished recording (22khz.avi): RIFF size 0, no lengths, no index
[ -f $O/pcm.avi ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 \
    -f lavfi -i sine=frequency=1000:sample_rate=22050:beep_factor=4 -t 6 -c:v mpeg4 -vtag XVID \
    -c:a pcm_s16le -ac 2 $O/pcm.avi
python3 - $O tests/clips/asf/mp43.wmv <<'EOF2'
import struct, sys
o = sys.argv[1]
d = bytearray(open(o + '/pcm.avi', 'rb').read())
d[4:8] = bytes(4)                                   # RIFF size 0
i = d.find(b'avih'); d[i + 24:i + 28] = bytes(4)    # total frames 0
i = 0
while (i := d.find(b'strh', i + 1)) > 0:
    d[i + 40:i + 44] = bytes(4)                     # stream lengths 0
d = d.replace(b'indx', b'JUNK')                     # no OpenDML index
i = d.find(b'movi'); d[i - 4:i] = struct.pack('<I', 0xFFFFF808)   # a size beyond the file
d = d[:d.find(b'idx1') - 3000]                      # no idx1, the last chunks cut off
open(o + '/unfinished.avi', 'wb').write(d)
# an ASF whose packets are spaced wider than its header says (new_fileformat.asf)
d = open(sys.argv[2], 'rb').read()
hs = struct.unpack('<Q', d[16:24])[0]
ps = struct.unpack('<I', d[d.find(bytes.fromhex('a1dcab8c47a9cf118ee400c00c205365')) + 92:][:4])[0]
n = struct.unpack('<Q', d[hs + 16:hs + 24])[0] - 50
pk = [d[hs + 50 + k:hs + 50 + k + ps] + bytes(848) for k in range(0, n, ps)]
out = d[:hs + 16] + struct.pack('<Q', 50 + len(pk) * (ps + 848)) + d[hs + 24:hs + 50] + b''.join(pk)
open(o + '/wide.wmv', 'wb').write(out)
d = bytearray(open(o + '/mp3.avi', 'rb').read())
w = d.find(b'strf', d.find(b'auds')) + 8
d[w + 2:w + 8] = struct.pack('<HI', 0, 22050)
open(o + '/mp3_badhdr.avi', 'wb').write(d)
d = bytearray(open(o + '/two.wmv', 'rb').read())
i = d.find(bytes([0x91,0x07,0xDC,0xB7,0xB7,0xA9,0xCF,0x11,0x8E,0xE6,0x00,0xC0,0x0C,0x20,0x53,0x65]))
d[i + 72] = (d[i + 72] & 0x80) | 5        # its first video stream: number 5, no frames
open(o + '/empty_first.wmv', 'wb').write(d)
d = open(o + '/src.mov', 'rb').read()
fl = struct.unpack('>I', d[:4])[0]; rest = bytearray(d[fl:])
pre = struct.pack('>I4sIH4sH', 20, b'pnot', 0, 0, b'PICT', 1) + struct.pack('>I4s', 108, b'PICT') + bytes(100)
i = 0
while (i := rest.find(b'stco', i)) >= 0:
    for k in range(struct.unpack('>I', rest[i + 8:i + 12])[0]):
        q = i + 12 + 4 * k
        rest[q:q + 4] = struct.pack('>I', struct.unpack('>I', rest[q:q + 4])[0] + len(pre) - fl)
    i += 4
open(o + '/pnot.mov', 'wb').write(pre + rest)
EOF2
for f in mp3.avi mp3_badhdr.avi; do
    for o in "" "-s 4.5"; do
        timeout 5 env SIM_DUMP=tests/$f${o:+-jump}.raw ./aviplay-sim $o $O/$f 2>tests/trace.txt || true
        [ -z "$o" ] && grep -v TRACE tests/trace.txt | grep -v SIM
    done
done
python3 - <<'EOF2'
r = []
for o in ('', '-jump'):
    a = open('tests/mp3.avi%s.raw' % o, 'rb').read(); b = open('tests/mp3_badhdr.avi%s.raw' % o, 'rb').read()
    n = min(len(a), len(b))
    r.append('%s: %s (%d samples)' % (o and 'after a jump' or 'from the start', 'the same' if n > 100000 and a[:n] == b[:n] else 'DIFFERENT', n // 4))
print('mp3_badhdr.avi against mp3.avi, sound: ' + ', '.join(r))
EOF2
rm -f tests/mp3*.raw
timeout 6 ./wmvplay-sim $O/empty_first.wmv 2>tests/trace.txt || true
grep -v TRACE tests/trace.txt | grep -v SIM
sed "s/'v:0'/'v:1'/" tests/chunkcheck.py > tests/chunkcheck1.py
python3 tests/chunkcheck1.py tests/trace.txt $O/empty_first.wmv 2>/dev/null
rm -f tests/chunkcheck1.py
timeout 6 ./mp4play-sim $O/pnot.mov 2>tests/trace.txt || true
grep -v TRACE tests/trace.txt | grep -v SIM
python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
./mpegplay -n $O/h264ps.mpg || true
for f in pcm unfinished; do
    timeout 8 env SIM_DUMP=tests/$f.raw ./aviplay-sim $O/$f.avi 2>tests/trace.txt || true
    grep -v TRACE tests/trace.txt | grep -v SIM
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
done
python3 - <<'EOF2'
import os
a, b = (open(f, 'rb').read() if os.path.exists(f) else b'' for f in ('tests/pcm.raw', 'tests/unfinished.raw'))
print('unfinished.avi against pcm.avi, sound: %s (%d of %d samples, the rest cut off)'
      % ('the same' if b == a[:len(b)] and len(b) > len(a) * 3 // 4 else 'DIFFERENT', len(b) // 4, len(a) // 4))
EOF2
rm -f tests/pcm.raw tests/unfinished.raw
for f in tests/clips/asf/mp43.wmv $O/wide.wmv; do
    timeout 9 env SIM_DUMP=tests/$(basename $f).raw ./wmvplay-sim $f 2>tests/trace.txt || true
    grep -v TRACE tests/trace.txt | grep -v SIM
done
python3 tests/chunkcheck.py tests/trace.txt tests/clips/asf/mp43.wmv
cmp -s tests/mp43.wmv.raw tests/wide.wmv.raw && echo "wide.wmv against mp43.wmv, sound: the same" \
    || echo "wide.wmv against mp43.wmv, sound: DIFFERENT"
rm -f tests/mp43.wmv.raw tests/wide.wmv.raw
rm -f wmvplay-sim

echo "== aviplay, mp4play, wmvplay: each says which player plays the others' files"
make -s aviplay mp4play wmvplay
./aviplay -n $C/h264_film.mp4 || true
./mp4play -n $C/dx50_pcm.avi || true
./mp4play -n tests/clips/asf/mp43_wma2.wmv || true
./wmvplay -n $C/dx50_pcm.avi || true
echo "== aviplay AVI_H264=1: H.264 AVI without parameter sets in its header (as VfW x264, mencoder)"
make -s AVI_H264=1 aviplay-sim
[ -f $C/h264_noextra.avi ] || { ffmpeg -v error -y -f lavfi -i testsrc2=size=320x240:rate=25 -t 8 \
    -c:v libx264 -bf 2 -f h264 tests/raw.h264 &&
    ffmpeg -v error -y -r 25 -i tests/raw.h264 -c copy -vtag H264 tests/tmp.avi &&
    python3 - tests/tmp.avi $C/h264_noextra.avi <<'EOF2'
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read()); i = d.find(b'strf')
n = struct.unpack('<I', d[i + 4:i + 8])[0]
d[i + 4:i + 12] = struct.pack('<II', 40, 40)          # BITMAPINFOHEADER only
d[i + 48:i + 56] = b'JUNK' + struct.pack('<I', n - 48) # the parameter sets: gone
open(sys.argv[2], 'wb').write(d)
EOF2
    rm -f tests/raw.h264 tests/tmp.avi; }
ffmpeg -v error -y -i $C/h264_noextra.avi -f rawvideo -pix_fmt yuv420p tests/ref.yuv
for o in "" "-s 4.3"; do
    printf '%s: ' "${o:-from the start}"
    timeout 7 ./aviplay-sim $o $C/h264_noextra.avi 2>tests/trace.txt || true
    python3 tests/h264check.py tests/trace.txt tests/ref.yuv 320 240
done
rm -f tests/ref.yuv aviplay-sim; make -s aviplay-sim

echo "== front ends, as tinyplay's: commands (-c), reports (-t), tinyctl.sh's signals, -r, -w"
make -s aviplay-sim
# the lines a front end reads; of the time lines, those after a jump or
# going on (exact), and whether the others came every half second
fe_lines() {
    python3 - <<'EOF2'
out, want, last, steps = [], True, None, []
for l in open('tests/trace.txt'):
    l = l.rstrip('\n')
    if l.startswith('TRACE seek'):
        want = True
    elif l.startswith('aviplay: time '):
        t = float(l.split()[-1])
        if want:
            out.append(l)
            want = False
        elif last is not None:
            steps.append(t - last)
        last = t
    elif l.startswith('aviplay: '):
        out.append(l)
        want = want or l.endswith(': playing') or ': length ' in l
        last = None
print('\n'.join(out))
if steps:
    print('time lines between: %s' % ('every half second' if all(0.4 < d < 0.6 for d in steps)
          else 'NOT every half second: %s' % ['%.2f' % d for d in steps]))
EOF2
}
(sleep 2; echo "seek 6"; echo pause; echo "seek -2"; echo step; echo step; echo status
 echo "volume 40"; echo mute; echo up; echo "key o"; echo "osd text"; echo bogus command
 sleep 0.5; echo resume; sleep 1.2; echo quit) |
    timeout 20 ./aviplay-sim -t -c $C/xvid_mp3.avi 2>tests/trace.txt || true
fe_lines
python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
# stdin closed: the front end is gone, so the player ends
timeout 10 ./aviplay-sim -c $C/xvid_mp3.avi </dev/null 2>/dev/null && echo "-c, stdin closed: ended" || echo "-c, stdin closed: DID NOT END"
# signals: USR2 softer (twice), URG mute, USR1 louder (and unmuted), STOP 2 s, CONT, TERM
./aviplay-sim -t $C/xvid_mp3.avi 2>tests/trace.txt &
PLAYER=$!
sleep 2; kill -USR2 $PLAYER; sleep 0.3; kill -USR2 $PLAYER; sleep 0.3; kill -URG $PLAYER; sleep 0.3
kill -USR1 $PLAYER; sleep 1; kill -STOP $PLAYER; sleep 2; kill -CONT $PLAYER; sleep 2.5
kill -TERM $PLAYER; wait $PLAYER || true
grep '^aviplay: volume' tests/trace.txt
python3 - <<'EOF2'
p = [float(l.split()[1][4:]) for l in open('tests/trace.txt') if l.startswith('TRACE pts=')]
p = [t for t in p if t >= 1]                # (after the start)
print('STOP 2 s, CONT: on from the picture shown; the largest step between pictures %.0f ms'
      % (1000 * max(b - a for a, b in zip(p, p[1:]))))
EOF2
python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
# -r 3: three passes, the first from -s
[ -f $C/short.avi ] || ffmpeg -v error -y -f lavfi -i testsrc2=size=160x120:rate=25 \
    -f lavfi -i sine=sample_rate=44100 -t 1.5 -c:v mpeg4 -vtag XVID -c:a libmp3lame $C/short.avi
timeout 15 ./aviplay-sim -t -r 3 -s 1 $C/short.avi 2>tests/trace.txt || true
fe_lines
# -w: in a front end's window, as big as it, resized with it, ended with it
rm -f tests/host.fifo; mkfifo tests/host.fifo
tests/xkey host 400 300 < tests/host.fifo > tests/host.txt &
HOST=$!
exec 3>tests/host.fifo
sleep 0.5
timeout 20 ./aviplay-sim -wid $(head -1 tests/host.txt) $C/xvid_mp3.avi 2>tests/trace.txt &
PLAYER=$!
sleep 1.5; echo child >&3; echo "resize 640 360" >&3; sleep 1; echo child >&3; sleep 0.5
echo destroy >&3; exec 3>&-
wait $PLAYER && echo "-w: the player ended with the window" || echo "-w: the player DID NOT END by itself"
wait $HOST || true
tail -n +2 tests/host.txt
grep -v '^TRACE\|^SIM' tests/trace.txt || true
python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0'
./aviplay-sim -w 0x1 $C/xvid_mp3.avi || true
rm -f tests/host.fifo tests/host.txt

echo "== tinyvid (all players in one program): a mixed list, and tinyvid.sh -t"
make -s multi
cp $M/vcd.mpg tests/clips/mpeg_named.avi
printf 'not a film\n' > tests/clips/junk.txt
./tinyvid -n $C/dx50_pcm.avi tests/clips/mpeg_named.avi tests/clips/junk.txt $M/dvd_ac3.mpg \
    $M/cif.m1v $C/h264_film.mp4 tests/clips/asf/mp43_wma2.wmv $C/ac3.avi 2>tests/trace.txt &
PLAYER=$!
for i in 1 2 3 4 5 6; do sleep 1.5; tests/xkey key n; done; sleep 1.5; tests/xkey key q
wait $PLAYER || true
cat tests/trace.txt
mkdir -p tests/bin
ln -sf ../../tinyvid tests/bin/mpegplay
PATH=$PWD/tests/bin:/usr/bin:/bin timeout 3 sh tinyvid.sh -t $M/vcd.dat || true
ln -sf ../../tinyvid tests/bin/mp4play       # tinyvid run as mp4play
PATH=$PWD/tests/bin:/usr/bin:/bin timeout 3 sh tinyvid.sh -t $C/h264_film.mp4 || true
echo "== tinyvid.sh: a file tinyvid can't play gets the ffmpeg command"
ln -sf ../../tinyvid tests/bin/tinyvid
PATH=$PWD/tests/bin:/usr/bin:/bin timeout 3 sh tinyvid.sh -t tests/clips/junk.txt || true
rm -rf tests/bin tinyvid tests/clips/mpeg_named.avi tests/clips/junk.txt

echo "== make AVI_MOV=1: aviplay plays QuickTime and MP4 files too"
make -s AVI_MOV=1 aviplay-sim
for f in qt_ac3.mov qt_bframes.mov iso_mp4v_mp3.mp4; do
    timeout 12 ./aviplay-sim $C/$f 2>tests/trace.txt || true
    grep -v TRACE tests/trace.txt | grep -v SIM
    python3 tests/analyse.py tests/trace.txt | grep -v 'seg 0' || true
done
./aviplay-sim -n $C/h264_aac.mp4 || true          # (H.264 and AAC: AVI_H264=1 AVI_AAC=1)
rm -f aviplay-sim
echo "== make MULTI_WMV=0: tinyvid without wmvplay"
make -s MULTI_WMV=0 multi
./tinyvid -n $C/qt_ac3.mov tests/clips/asf/mp43_wma2.wmv || true
ls -l tinyvid | awk '{ print "(" $5 " bytes)" }' > /dev/null
rm -f tinyvid
