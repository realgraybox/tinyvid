# Making a release

1. Set the version in `VERSION` and update `RELEASE_NOTES.md`; merge them.

2. Tag the merged commit and push the tag:

       git tag -a v1.0 -m "tinyvid 1.0"
       git push origin v1.0

3. On each build machine, from a clean checkout of the tag:

       git checkout v1.0 && make clean

   32-bit uClibc, static (gcc 3.4 toolchain):

       make release MJPEG=1 MP2=1 XSHM=1

   64-bit glibc, dynamic. Build on the oldest system it should run on:
   a binary needs the glibc it was linked with or newer (BUILDINFO says
   which).

       make release MJPEG=1 MP2=1 XSHM=1

   Add `UPX=1` for UPX-packed programs (needs `upx`). Leave out `XSHM=1` if
   the toolchain has no libXext. Each run leaves
   `tinyvid-VERSION-linux-ARCH-LIBC-LINKAGE.tar.gz` and its `.sha256` in
   the top directory, and prints BUILDINFO: check that it names the tag
   and has no "with local changes".

4. Source archive, from the same checkout:

       make dist

5. On GitHub, create the release from the tag, paste `RELEASE_NOTES.md`
   as its description, and attach:

   - both binary archives and their `.sha256` files,
   - `tinyvid-VERSION-src.tar.gz` and its `.sha256`,
   - for the static uClibc build: the source archive of the uClibc version
     named in its BUILDINFO (for example `uClibc-0.9.30.3.tar.bz2` from
     https://uclibc.org/downloads/). The LGPL asks that the C library's
     source is offered together with a binary that contains it.

## Licenses in the binary archives

`make release` puts these next to the programs:

| file | why |
|---|---|
| `LICENSE` | tinyvid's own code: zlib |
| `NOTICE` | every part in the programs, its license, where the source is; the TinyALSA BSD notice, which binaries must carry |
| `licenses/GPL-2.txt` | Xvid, libmpeg2 and liba52, and so the programs, are GPL-2.0-or-later |
| `licenses/LGPL-2.1.txt` | static builds: the C library linked in |
| `licenses/X11-libs.txt` | static builds: libX11 and friends, whose MIT notices must come with copies |

The GPL source requirement is met by the tag and the source archive on
the same release page as the binaries.
