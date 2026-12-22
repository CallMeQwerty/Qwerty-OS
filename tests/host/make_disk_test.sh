#!/bin/sh
# Checks the two scripts that make the disk image, tools/make-disk.sh and run-windows.ps1: a new
# image gets the line that asks the kernel to format it, and one that exists is left alone,
# whatever is in it. Prints "ok" and "FAIL" lines like the other host tests.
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

# Both scripts get 30 seconds, for the image that must not be read.
make_disk() {
    timeout 30 sh "$ROOT/tools/make-disk.sh" "$@" > "$WORK/out" 2>&1
}

# The disk part of run-windows.ps1, with DIR as the repository: a copy without QEMU.
run_windows() { # DIR
    mkdir -p "$1/build" && : > "$1/build/kernel.elf" && : > "$1/build/initrd.tar" &&
        sed 's/^\$qemu = .*/$qemu = { "QEMU would start now" }/' "$ROOT/run-windows.ps1" \
            > "$1/run-windows.ps1" &&
        timeout 30 pwsh -NoProfile -NonInteractive -File "$1/run-windows.ps1" > "$WORK/out" 2>&1 &&
        grep -q "^QEMU would start now" "$WORK/out"
}

# is_marked IMAGE BYTES: the image is the mark and zeros, and has so many bytes.
is_marked() {
    rm -f "$WORK/marked"
    printf 'QWERTY OS NEW DISK: FORMAT ME AS FAT32\n' > "$WORK/marked"
    truncate -s "$2" "$WORK/marked"
    cmp "$1" "$WORK/marked"
}

# stays IMAGE COMMAND...: the image must not change when COMMAND runs.
stays() {
    image=$1
    shift
    cp --sparse=always "$image" "$WORK/before.img"
    "$@" && cmp "$image" "$WORK/before.img"
}

# stays_unread IMAGE COMMAND...: the same with an image of 1 TiB of zeros. It takes no space, and
# far more time to read than the scripts have.
stays_unread() {
    image=$1
    shift
    rm -f "$image"
    truncate -s 1T "$image" || return 1
    before=$(stat -c '%s %b %y %i' "$image")
    "$@" && [ "$(stat -c '%s %b %y %i' "$image")" = "$before" ]
}

nothing_left() { # DIR
    [ -z "$(ls -A "$1")" ]
}

make_disk "$WORK/disk.img" 1M && is_marked "$WORK/disk.img" 1048576
result $? "a new image gets the mark"
stays "$WORK/disk.img" make_disk "$WORK/disk.img" 2M
result $? "a new image stays as it is the next time"
rm "$WORK/disk.img" && truncate -s 9M "$WORK/disk.img"
stays "$WORK/disk.img" make_disk "$WORK/disk.img" 1M
result $? "an image of zeros stays as it is"
stays_unread "$WORK/disk.img" make_disk "$WORK/disk.img" 1M
result $? "an image is not read"
rm "$WORK/disk.img" && head -c 1M /dev/urandom > "$WORK/disk.img"
stays "$WORK/disk.img" make_disk "$WORK/disk.img" 2M
result $? "an image with data stays as it is"
: > "$WORK/disk.img"
stays "$WORK/disk.img" make_disk "$WORK/disk.img" 1M
result $? "an empty file stays as it is"

# The lock of run-windows.ps1. Windows lets nobody open it, which is a missing permission in WSL.
rm "$WORK/disk.img" && : > "$WORK/disk.img.lock"
make_disk "$WORK/disk.img" 1M && is_marked "$WORK/disk.img" 1048576
result $? "a lock that is left over does not matter"
if [ "$(id -u)" -ne 0 ]; then
    chmod 000 "$WORK/disk.img.lock"
    ! make_disk "$WORK/disk.img" 1M && grep -q "running in Windows" "$WORK/out"
    result $? "an image that is in use in Windows is an error"
fi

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

if command -v pwsh > /dev/null; then
    windows="$WORK/a repository"
    run_windows "$windows" && is_marked "$windows/disk.img" 536870912
    result $? "run-windows.ps1: a new image gets the mark"
    stays "$windows/disk.img" run_windows "$windows"
    result $? "run-windows.ps1: a new image stays as it is the next time"
    rm "$windows/disk.img" && truncate -s 9M "$windows/disk.img"
    stays "$windows/disk.img" run_windows "$windows"
    result $? "run-windows.ps1: an image of zeros stays as it is"
    stays_unread "$windows/disk.img" run_windows "$windows"
    result $? "run-windows.ps1: an image is not read"
    [ ! -e "$windows/disk.img.lock" ]
    result $? "run-windows.ps1: no lock is left behind"
else
    echo "skip make-disk: run-windows.ps1: PowerShell (pwsh) is not installed"
fi

# The kernel and both scripts must have the same mark.
mark='QWERTY OS NEW DISK: FORMAT ME AS FAT32'
grep -qF "#define FAT32_NEW_DISK \"$mark\\n\"" "$ROOT/src/fs/fat32/fat32.h" &&
    grep -qF "mark='$mark'" "$ROOT/tools/make-disk.sh" &&
    grep -qF "GetBytes(\"$mark\`n\")" "$ROOT/run-windows.ps1"
result $? "the kernel and both scripts have the same mark"

[ "$failed" -eq 0 ] || exit 1
echo "make-disk: all tests passed"
