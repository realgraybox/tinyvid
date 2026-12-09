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
# Sum what each input file adds to the program, from a GNU ld map file:
#   awk -f tools/mapsize.awk aviplay.map
# Counts code, read-only data and data (not .bss, which takes no file space).
/^Linker script and memory map/ { on = 1; next }
!on { next }
function hex(s,   i, n, c) {                     # no strtonum in mawk/busybox
    n = 0; s = tolower(substr(s, 3))
    for (i = 1; i <= length(s); i++) {
        c = index("0123456789abcdef", substr(s, i, 1)) - 1
        n = n * 16 + c
    }
    return n
}
function add(sec, size, file,   key) {
    if (sec !~ /^\.(text|rodata|data)/ || size == 0) return
    key = file
    if (key ~ /\(/) { sub(/\(.*/, "", key) }        # lib.a(member.o) -> lib.a
    if (key ~ /build\/xvid\//) key = "xvidcore"
    sub(/.*\//, "", key)
    tot[key] += size; all += size
}
# section name and numbers on one line
/^ \.[a-zA-Z0-9_.$-]+[ \t]+0x[0-9a-f]+[ \t]+0x[0-9a-f]+[ \t]/ {
    add($1, hex($3), $4); pend = ""; next
}
# long section name alone on its line, numbers on the next
/^ \.[a-zA-Z0-9_.$-]+$/ { pend = $1; next }
pend != "" && /^[ \t]+0x[0-9a-f]+[ \t]+0x[0-9a-f]+[ \t]/ {
    add(pend, hex($2), $3); pend = ""; next
}
{ pend = "" }
END {
    for (k in tot) printf "%9d  %s\n", tot[k], k | "sort -rn"
    close("sort -rn")
    printf "%9d  total\n", all
}
