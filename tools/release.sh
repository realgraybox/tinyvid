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
# release.sh - pack the built players as a binary release (run by
# "make release", which passes the settings below in the environment):
#
#   tinyvid-VERSION-linux-ARCH-LIBC-LINKAGE.tar.gz
#   tinyvid-VERSION-linux-ARCH-LIBC-LINKAGE.tar.gz.sha256
#
# Plain sh, so it runs on old systems too.
set -e

: "${VERSION:?}" "${CC:?}" "${O:=build}" "${STATIC:=0}" "${UPX:=0}"
: "${SHA256SUM:=sha256sum}"
BINS="aviplay mpegplay tinyvid"
[ -f mp4play ] && BINS="aviplay mpegplay mp4play tinyvid"

machine=`$CC -dumpmachine`
arch=`echo "$machine" | cut -d- -f1`
case $arch in i?86) arch=i386 ;; esac
case $machine in
    *uclibc*) libc=uclibc ;;
    *musl*)   libc=musl ;;
    *)        libc=glibc ;;
esac
if [ "$STATIC" = 1 ]; then link=static; else link=dynamic; fi
name=tinyvid-$VERSION-linux-$arch-$libc-$link
dir=$O/$name

# the checksum tool: sha256sum, else openssl
sum() {
    if command -v "$SHA256SUM" >/dev/null 2>&1; then
        "$SHA256SUM" "$@"
    elif command -v openssl >/dev/null 2>&1; then
        for f in "$@"; do
            h=`openssl dgst -sha256 "$f" | sed 's/.*= *//'`
            echo "$h  $f"
        done
    else
        echo "release.sh: no sha256sum or openssl for the checksums" >&2
        exit 1
    fi
}

rm -rf "$dir"
mkdir -p "$dir/licenses"
cp $BINS tinyvid.sh "$dir/"
chmod 755 "$dir"/*
if [ "$UPX" = 1 ]; then
    upx -q --best `for b in $BINS; do echo "$dir/$b"; done` >/dev/null
fi
cp README.md RELEASE_NOTES.md LICENSE dist/NOTICE dist/INSTALL "$dir/"
cp dist/licenses/GPL-2.txt dist/licenses/LGPL-2.1.txt "$dir/licenses/"  # LGPL: msmpeg4.c, wmadec.c, static libc
if [ "$link" = static ]; then
    cp dist/licenses/X11-libs.txt "$dir/licenses/"
fi

# BUILDINFO: what the binaries were built from and with
{
    echo "tinyvid $VERSION, $arch $libc $link"
    commit=`git rev-parse HEAD 2>/dev/null || echo unknown`
    tag=`git describe --tags --exact-match 2>/dev/null || echo "(none)"`
    dirty=`git status --porcelain --untracked-files=no 2>/dev/null | head -1`
    echo "source:     https://github.com/realgraybox/tinyvid"
    echo "tag:        $tag"
    echo "commit:     $commit${dirty:+ (with local changes)}"
    echo "built:      `date -u '+%Y-%m-%d %H:%M UTC'`"
    echo "compiler:   `$CC --version 2>/dev/null | head -1` ($machine)"
    if [ "$libc" = uclibc ]; then
        v=`echo '#include <features.h>' | $CC -x c -dM -E - 2>/dev/null |
           awk '/__UCLIBC_(MAJOR|MINOR|SUBLEVEL)__/ { v[$2] = $3 }
                END { if (v["__UCLIBC_MAJOR__"] != "")
                      print v["__UCLIBC_MAJOR__"] "." v["__UCLIBC_MINOR__"] "." v["__UCLIBC_SUBLEVEL__"] }'`
        echo "C library:  uClibc ${v:-(version unknown)}"
    elif [ "$libc" = glibc ]; then
        v=`echo '#include <features.h>' | $CC -x c -dM -E - 2>/dev/null |
           awk '/__GLIBC(_MINOR)?__/ { v[$2] = $3 }
                END { if (v["__GLIBC__"] != "") print v["__GLIBC__"] "." v["__GLIBC_MINOR__"] }'`
        echo "C library:  glibc ${v:-(version unknown)}"
        if [ "$link" = dynamic ] && command -v objdump >/dev/null 2>&1; then
            need=`objdump -T $BINS 2>/dev/null | grep -o 'GLIBC_[0-9][0-9.]*' |
                  sed 's/GLIBC_//' | awk -F. '{
                      n = $1 * 10000 + $2 * 100 + $3
                      if (n > max) { max = n; v = $0 } } END { print v }'`
            [ -n "$need" ] && echo "needs:      glibc $need or newer"
        fi
    fi
    echo "options:    $OPTIONS"
    [ -n "$CFLAGS$LDFLAGS" ] && echo "flags:      CFLAGS=$CFLAGS LDFLAGS=$LDFLAGS"
    [ "$UPX" = 1 ] && echo "packed:     UPX (`upx --version 2>/dev/null | head -1`)"
    echo
    echo "sizes:"
    for b in $BINS; do
        printf '  %-9s %8s bytes\n' $b `wc -c < "$dir/$b" | tr -d ' '`
    done
} > "$dir/BUILDINFO"

(cd "$dir" && sum $BINS tinyvid.sh > SHA256SUMS)
(cd "$O" && tar -cf - "$name" | gzip -9 > "$name.tar.gz")
mv "$O/$name.tar.gz" .
sum "$name.tar.gz" > "$name.tar.gz.sha256"

cat "$dir/BUILDINFO"
echo
cat "$name.tar.gz.sha256"
ls -l "$name.tar.gz"
