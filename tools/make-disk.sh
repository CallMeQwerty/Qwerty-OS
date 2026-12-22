#!/bin/sh
# Makes sure that there is a disk image for Qwerty OS: tools/make-disk.sh IMAGE SIZE
#
# A new image starts with a line that asks the kernel to format it, and the kernel formats
# nothing else (src/fs/fat32/fat32.h). The line is written before the image gets its name. An
# image that exists is never read or changed, whatever is in it: Qwerty OS may be running on it.
#
# An image that could not be made in full does not get the name, and of two runs at once only
# one makes it.
image=$1 size=$2 new=$1.$$.new
mark='QWERTY OS NEW DISK: FORMAT ME AS FAT32'

if [ $# -ne 2 ]; then
    echo "usage: $0 IMAGE SIZE" >&2
    exit 2
fi
if [ ! -e "$image" ]; then
    trap 'rm -f "$new"' EXIT
    trap 'exit 1' HUP INT TERM
    printf '%s\n' "$mark" > "$new" && truncate -s "$size" "$new" || exit 1
    mv -n "$new" "$image" 2>/dev/null
    if [ ! -e "$new" ]; then
        echo "Made $image"
    elif [ ! -e "$image" ]; then
        echo "Cannot make $image" >&2
        exit 1
    fi
fi
