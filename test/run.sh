#!/bin/sh
# A/V sync and control tests without a sound card or a screen.
# Needs: Xvfb, ffmpeg (with libxvid and libmp3lame), python3.
# Run from the top directory: sh test/run.sh
set -e
make -s aviplay-sim
cc -o test/xkey test/xkey.c -lX11
cc -o test/fakewm test/fakewm.c -lX11
C=test/clips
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
    timeout $t env "$@" ./aviplay-sim $OPTS $C/$f 2>test/trace.txt || true
    python3 test/analyse.py test/trace.txt | grep -v 'seg 0 frames 0'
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
./aviplay-sim -s 20 $C/xvid_mp3.avi 2>test/trace.txt &
PLAYER=$!
sleep 2; test/xkey key space; sleep 1; test/xkey key space; sleep 1.5
test/xkey key Right; sleep 1.5; test/xkey key m; sleep 1; test/xkey click 180; sleep 1.5
test/xkey key Left; sleep 1; for i in 1 2 3 4 5 6 7 8 9 10; do test/xkey resize 300 200; test/xkey resize 1000 600; done
sleep 1; test/xkey key q; wait $PLAYER
python3 test/analyse.py test/trace.txt; grep SIM test/trace.txt | sort | uniq -c

echo "== X server frozen 10 x 1 s (window manager grabs during moves)"
SIM_BUF=800 ./aviplay-sim -s 5 $C/xvid_mp3.avi 2>test/trace.txt &
PLAYER=$!
sleep 2; test/xkey grab 1000 10; sleep 1; test/xkey key q; wait $PLAYER
python3 test/analyse.py test/trace.txt | grep -v 'seg 0'; grep SIM test/trace.txt

echo "== OSD, help, aspect, frame step, volume, several files (no window manager)"
./aviplay-sim -v 50 -s 20 $C/xvid_mp3.avi $C/dx50_pcm.avi 2>test/trace.txt &
PLAYER=$!
sleep 1; test/xkey key space; test/xkey key period; test/xkey key period
test/xkey key h; sleep 0.3; test/xkey key h; test/xkey key a; test/xkey key o
test/xkey key minus; test/xkey key space; sleep 1; test/xkey key n; sleep 1
test/xkey key q; wait $PLAYER
grep -v TRACE test/trace.txt

echo "== EWMH fullscreen with test/fakewm"
test/fakewm > test/wm.txt &
WM=$!
sleep 0.5
./aviplay-sim -s 5 $C/xvid_mp3.avi 2>/dev/null &
PLAYER=$!
sleep 1; echo "window $(test/xkey geom)"; test/xkey key f; sleep 0.5
echo "fullscreen $(test/xkey geom)"; test/xkey key Escape; sleep 0.5
echo "back $(test/xkey geom)"; test/xkey key q; wait $PLAYER
kill $WM; cat test/wm.txt

echo "== resizing with help / messages on screen, under AddressSanitizer"
if [ -f $C/r404.avi ] || ffmpeg -v error -y -f lavfi -i "testsrc2=size=404x304:rate=25" \
    -f lavfi -i "sine=frequency=440:sample_rate=48000" -t 20 -c:v libxvid -vtag XVID \
    -c:a libmp3lame -ac 2 $C/r404.avi; then
    for shm in 0 1; do
        rm -f aviplay-sim
        make -s O=build-asan aviplay-sim XSHM=$shm CFLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
            LDFLAGS="-fsanitize=address"
        ./aviplay-sim -s 5 $C/r404.avi 2>test/trace.txt &
        PLAYER=$!
        sleep 1.5
        for k in h minus o space; do
            test/xkey key $k
            for i in 1 2 3; do
                test/xkey resize 1000 700; sleep 0.15; test/xkey resize 200 120; sleep 0.15
            done
        done
        # a resize arriving in one batch with a "picture done" marker
        for i in 1 2 3 4 5 6; do
            test/xkey racesize $((500 + i * 60)) $((350 + i * 40)); test/xkey racesize 300 200
        done
        test/xkey key q; wait $PLAYER
        echo "XSHM=$shm: AddressSanitizer errors: $(grep -c 'ERROR: AddressSanitizer' test/trace.txt)," \
             "X errors: $(grep -c 'X error' test/trace.txt)," \
             "MIT-SHM dropped: $(grep -c 'MIT-SHM not usable' test/trace.txt)"
    done
    rm -rf aviplay-sim build-asan   # next run: normal build again
fi
