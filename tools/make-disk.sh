#!/bin/sh
# Makes sure that there is a disk image for Qwerty OS: tools/make-disk.sh IMAGE SIZE
#
# A new image starts with a line that asks the kernel to format it, and the kernel formats
# nothing else (src/fs/fat32/fat32.h). An image that exists is never changed, with one exception:
# if it is zeros from start to end, as images were before there was that line, it gets the line.
#
# An image that could not be made in full does not get the name, and of two runs at once only
# one makes it.
image=$1 size=$2 new=$1.$$.new
mark='QWERTY OS NEW DISK: FORMAT ME AS FAT32'

write_mark() {
    printf '%s\n' "$mark" | dd of="$1" conv=notrunc status=none
}

is_blank() {
    bytes=$(wc -c < "$image") && [ "$bytes" -ge 512 ] &&
        cmp -s -n 512 "$image" /dev/zero && cmp -s -n "$bytes" "$image" /dev/zero
}

if [ $# -ne 2 ]; then
    echo "usage: $0 IMAGE SIZE" >&2
    exit 2
fi
if [ ! -e "$image" ]; then
    trap 'rm -f "$new"' EXIT
    trap 'exit 1' HUP INT TERM
    truncate -s "$size" "$new" && write_mark "$new" || exit 1
    mv -n "$new" "$image" 2>/dev/null
    if [ ! -e "$new" ]; then
        echo "Made $image"
    elif [ ! -e "$image" ]; then
        echo "Cannot make $image" >&2
        exit 1
    fi
elif [ -f "$image" ] && is_blank; then
    write_mark "$image" || exit 1
    echo "Qwerty OS will format $image, which is blank"
fi
