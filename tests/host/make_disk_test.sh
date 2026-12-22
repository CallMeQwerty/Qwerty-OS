#!/bin/sh
# Checks tools/make-disk.sh: a new image gets the line that asks the kernel to format it, and an
# image with anything in it never does. Prints "ok" and "FAIL" lines like the other host tests.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd) || exit 1
WORK=$(mktemp -d) || exit 1
trap 'rm -rf "$WORK"' EXIT
trap 'exit 1' HUP INT TERM
failed=0

result() { # STATUS WHAT
    if [ "$1" -eq 0 ]; then
        echo "ok   make-disk: $2"
    else
        echo "FAIL make-disk: $2"
        failed=1
    fi
}

make_disk() {
    sh "$ROOT/tools/make-disk.sh" "$@" > "$WORK/out" 2>&1
}

# is_marked IMAGE BYTES: the image is the mark and zeros, and has so many bytes.
is_marked() {
    printf 'QWERTY OS NEW DISK: FORMAT ME AS FAT32\n' > "$WORK/marked"
    truncate -s "$2" "$WORK/marked"
    cmp "$1" "$WORK/marked"
}

# stays WHAT: $WORK/disk.img must not change.
stays() {
    cp --sparse=always "$WORK/disk.img" "$WORK/before.img"
    make_disk "$WORK/disk.img" 1M
    cmp "$WORK/disk.img" "$WORK/before.img"
    result $? "$1 stays as it is"
}

# nothing_left DIR
nothing_left() {
    [ -z "$(ls -A "$1")" ]
}

make_disk "$WORK/disk.img" 1M && is_marked "$WORK/disk.img" 1048576
result $? "a new image gets the mark"
stays "a new image"

truncate -s 0 "$WORK/disk.img" && truncate -s 9M "$WORK/disk.img"
make_disk "$WORK/disk.img" 1M && is_marked "$WORK/disk.img" 9437184
result $? "an image of zeros gets the mark and keeps its size"

# One byte anywhere is data: in the first sector, right after it, in the middle and at the end.
for at in 0 100 511 512 1024 5000000 9437183; do
    truncate -s 0 "$WORK/disk.img" && truncate -s 9M "$WORK/disk.img"
    printf 'x' | dd of="$WORK/disk.img" bs=1 seek="$at" conv=notrunc 2>/dev/null
    stays "an image with a byte at $at"
done
truncate -s 0 "$WORK/disk.img"
stays "an empty file"
truncate -s 511 "$WORK/disk.img"
stays "a file that is shorter than a sector"

mkdir "$WORK/none" "$WORK/a folder"
! make_disk "$WORK/none/disk.img" 1X && nothing_left "$WORK/none"
result $? "a size that is none leaves nothing behind"
! make_disk "$WORK/none/missing/disk.img" 1M && nothing_left "$WORK/none"
result $? "a folder that does not exist is an error"
make_disk "$WORK/a folder/it's a disk.img" 1M && is_marked "$WORK/a folder/it's a disk.img" 1048576
result $? "a path with spaces and a quote"
make_disk "$WORK/a folder" 1M
[ "$(ls -A "$WORK/a folder")" = "it's a disk.img" ]
result $? "a folder in the image's place stays as it is"

# The kernel and both scripts must have the same mark.
mark='QWERTY OS NEW DISK: FORMAT ME AS FAT32'
grep -qF "#define FAT32_NEW_DISK \"$mark\\n\"" "$ROOT/src/fs/fat32/fat32.h" &&
    grep -qF "mark='$mark'" "$ROOT/tools/make-disk.sh" &&
    grep -qF "GetBytes(\"$mark\`n\")" "$ROOT/run-windows.ps1"
result $? "the kernel and both scripts have the same mark"

[ "$failed" -eq 0 ] || exit 1
echo "make-disk: all tests passed"
