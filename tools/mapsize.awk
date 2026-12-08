# Sum what each input file adds to the program, from a GNU ld map file:
#   awk -f tools/mapsize.awk xvidplay.map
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
