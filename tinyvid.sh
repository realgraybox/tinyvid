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
# tinyvid.sh - play video files with what this machine has
#
# Usage: tinyvid.sh [-t] FILE...
#   -t  tinyvid's own players first (by default they come after the others)
#
# Use it as the video player of a program that runs a command per file.
# The files play one after another; quitting one goes on to the next.
#
# The player for each file is the first one found:
#   .avi .divx                 mpv, mplayer, ffplay, aviplay, tinyvid
#   .mpg .mpeg .vob .dat ...   mpv, mplayer, ffplay, mpegplay, tinyvid
#   others (.mp4 .mkv ...)     mpv, mplayer, ffplay, tinyvid
# aviplay, mpegplay and tinyvid (both in one program) are the small
# players from tinyvid (https://github.com/realgraybox/tinyvid), for
# machines that have none of the others; tinyvid looks at the file's
# first bytes, so it also plays AVI or MPEG files with other names.
#
# Change the lists below to suit; it is a plain script.

tiny_first=0
while [ $# -gt 0 ]; do
  case $1 in
    -t) tiny_first=1; shift ;;
    --) shift; break ;;
    -*) echo "tinyvid.sh: unknown option $1" >&2; exit 2 ;;
    *) break ;;
  esac
done
if [ $# -lt 1 ]; then
  echo "usage: tinyvid.sh [-t] FILE..." >&2
  exit 2
fi

have() { command -v "$1" > /dev/null 2>&1; }

# the first of these that is installed plays f
big() {
  if have mpv; then mpv -- "$f"; return 0; fi
  if have mplayer; then mplayer -- "$f"; return 0; fi
  if have ffplay; then ffplay -autoexit -loglevel error -- "$f"; return 0; fi
  return 1
}
tiny() {      # tiny PLAYER: that tinyvid player, or tinyvid itself
  if [ -n "$1" ] && have "$1"; then "$1" -- "$f"; return 0; fi
  if have tinyvid; then tinyvid -- "$f"; return 0; fi
  return 1
}

status=0
for f in "$@"; do
  if [ ! -r "$f" ]; then
    echo "tinyvid.sh: can't read $f" >&2
    status=1
    continue
  fi
  case $(printf '%s' "$f" | tr 'A-Z' 'a-z') in
    *.avi|*.divx) p=aviplay ;;
    *.mpg|*.mpeg|*.mpe|*.vob|*.dat|*.m2p|*.vro) p=mpegplay ;;
    *) p= ;;
  esac
  if [ $tiny_first = 1 ]; then
    tiny "$p" || big
  else
    big || tiny "$p"
  fi || {
    echo "tinyvid.sh: no player for $f found (see the lists in tinyvid.sh)" >&2
    status=1
  }
done
exit $status
