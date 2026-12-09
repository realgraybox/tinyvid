# xbmfont (bundled)

Embedded bitmap fonts, from <https://github.com/realgraybox/xbmfont>
(as bundled in minidvdplayer, commit 7e9b277): `xbmfont.h` and the 6x13 and
10x20 fonts, unchanged. aviplay uses the font tables and the UTF-8 decoding
to draw its on-screen text straight into the picture (so it is sent with the
picture, never flickers, and needs no server fonts). `SMALL_FONTS=1` leaves
out 10x20 (large screens then get 6x13 scaled up).

The library is zlib licensed (see `LICENSE`). The fonts are the X11 misc-fixed
fonts, which are public domain.
