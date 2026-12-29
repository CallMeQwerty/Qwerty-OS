#!/bin/sh
# Boots the kernel in QEMU without a display, types shell commands over the
# serial port, and checks the output. Exits non-zero on any failure and then
# prints the serial log.
#
# Every step waits for the output it depends on instead of sleeping for a fixed
# time, so the test passes both with KVM and under slow TCG emulation (CI runners
# have no KVM).
#
# Usage: sh tests/smoke-test.sh [kernel.elf [initrd.tar]]
#        sh tests/smoke-test.sh --iso qwerty-os.iso   (only checks that the CD image boots)
# Environment: QEMU, QEMUFLAGS, and SMOKE_TIMEOUT (seconds to wait for each step).
set -u

ISO=
[ "${1:-}" != --iso ] || ISO=${2:-build/qwerty-os.iso}
KERNEL=${1:-build/kernel.elf}
INITRD=${2:-build/initrd.tar}
QEMU=${QEMU:-qemu-system-i386}
QEMUFLAGS=${QEMUFLAGS:--m 3G}
TIMEOUT=${SMOKE_TIMEOUT:-60}
ROOT=$(dirname "$0")/..
VERSION=$(cat "$ROOT/version.txt")

WORK=$(mktemp -d)
QEMU_PID=
BAD_DISKS_PID=
LOG=
failed=0      # any check failed
boot_failed=0 # a check of the current boot failed: print its serial log

# A write to the serial FIFO after QEMU died must fail the test with a message,
# not kill the script silently with SIGPIPE.
trap '' PIPE

stop_qemu() {
    exec 3>&-
    if [ -n "$QEMU_PID" ]; then
        kill "$QEMU_PID" 2>/dev/null
        wait "$QEMU_PID" 2>/dev/null
        QEMU_PID=
    fi
}
stop_bad_disks() {
    if [ -n "$BAD_DISKS_PID" ]; then
        kill "$BAD_DISKS_PID" 2>/dev/null       # it stops its QEMU
        wait "$BAD_DISKS_PID" 2>/dev/null
        BAD_DISKS_PID=
    fi
}
trap 'stop_qemu; stop_bad_disks; rm -rf "$WORK"' EXIT
trap 'exit 1' HUP INT TERM

error() {
    echo "FAIL  $*"
    failed=1
    boot_failed=1
}

# boot NAME [QEMU ARGS...]: starts QEMU in the background with the serial port on
# stdin/stdout, adding the QEMU ARGS last, so they can override the options before
# them (-action reboot=reset only overrides -no-reboot when it comes after it).
# Input goes through a FIFO held open on fd 3, output collects in $WORK/NAME.log.
boot() {
    name=$1
    shift
    LOG=$WORK/$name.log
    boot_failed=0
    : > "$LOG"
    mkfifo "$WORK/$name.in" || exit 1
    # timeout is a backstop that ends QEMU even if this script is killed before
    # its EXIT trap runs; the waits below give up long before it fires.
    if [ -n "$ISO" ]; then
        set -- -cdrom "$ISO" "$@"
    else
        set -- -kernel "$KERNEL" "$@"
    fi
    # QEMUFLAGS is split into words on purpose.
    # shellcheck disable=SC2086
    timeout 600 "$QEMU" $QEMUFLAGS -display none -serial stdio \
        -no-reboot "$@" < "$WORK/$name.in" > "$LOG" 2>&1 &
    QEMU_PID=$!
    # Blocks until QEMU's side of the FIFO is open for reading.
    exec 3> "$WORK/$name.in"
}

# Ends QEMU at once, in the middle of whatever it does. QEMU_PID is that of timeout, which would
# leave QEMU running if it was killed itself.
kill_qemu() {
    pkill -KILL -P "$QEMU_PID"
    wait "$QEMU_PID" 2>/dev/null
    QEMU_PID=
    exec 3>&-
}

qemu_running() {
    kill -0 "$QEMU_PID" 2>/dev/null
}

qemu_stopped() {
    ! qemu_running
}

seen() {
    grep -q -- "$1" "$LOG"
}

# The shell prints "> " at the start of a line when it is ready for input.
prompts_at_least() {
    [ "$(grep -c '^> ' "$LOG")" -ge "$1" ]
}

# wait_until WHAT COMMAND...: polls COMMAND until it succeeds. Fails when QEMU
# exits first or when nothing happens within $TIMEOUT seconds.
wait_until() {
    what=$1
    shift
    deadline=$(($(date +%s) + TIMEOUT))
    until "$@"; do
        if ! qemu_running; then
            # The output may have arrived just before QEMU exited.
            "$@" && return 0
            error "QEMU exited while waiting for $what"
            return 1
        fi
        if [ "$(date +%s)" -ge "$deadline" ]; then
            error "timed out after ${TIMEOUT}s waiting for $what"
            return 1
        fi
        sleep 0.2
    done
}

# The kernel clears the UART FIFO when it sets up COM1, so anything typed before
# the first prompt would be lost.
wait_for_shell() {
    prompts=1
    wait_until "the shell prompt" prompts_at_least "$prompts"
}

type_line() {
    printf '%s\r' "$1" >&3 || {
        error "could not type '$1' (QEMU gone?)"
        return 1
    }
}

# run LINE: types LINE and waits for the next prompt, which the shell prints
# once the command has finished.
run() {
    type_line "$1" || return 1
    prompts=$((prompts + 1))
    wait_until "the prompt after '$1'" prompts_at_least "$prompts"
}

# session NAME: types the commands of the transcript on standard input, one after the other
# without waiting, and compares the shell's answers with it line by line. A command is a line
# that starts with "> "; lines that start with "#" are comments.
session() {
    sed '/^#/d' > "$WORK/$1.expected"
    first=$(($(wc -l < "$LOG") + 1))
    sed -n 's/^> //p' "$WORK/$1.expected" > "$WORK/$1.typed"
    while IFS= read -r line; do
        type_line "$line" || return 1
        prompts=$((prompts + 1))
    done < "$WORK/$1.typed"
    wait_until "the end of the $1 session" prompts_at_least "$prompts" || return 1
    # The last line is the prompt after the session.
    tail -n "+$first" "$LOG" | tr -d '\r' | sed '$d' > "$WORK/$1.actual"
    if diff "$WORK/$1.expected" "$WORK/$1.actual" > "$WORK/$1.diff"; then
        echo "ok    the $1 session: $(wc -l < "$WORK/$1.typed") commands"
    else
        error "the $1 session: '<' is what the shell should have printed, '>' what it did"
        cat "$WORK/$1.diff"
    fi
}

# typing_session: types while a command runs. The lines must wait until it is over, more of them
# than the shell's queue of 256 keys holds, and none may be lost. Ctrl+C must throw them away, but
# not stop 'sleep', and not what is typed after it. It must stop programs, though, and only those
# that run then.
typing_session() {
    session typing <<'EOF' || return 1
> sleep 700
> echo 1 This line is typed while a command runs, and it is long, to fill the queue.
1 This line is typed while a command runs, and it is long, to fill the queue.
> echo 2 This line is typed while a command runs, and it is long, to fill the queue.
2 This line is typed while a command runs, and it is long, to fill the queue.
> echo 3 This line is typed while a command runs, and it is long, to fill the queue.
3 This line is typed while a command runs, and it is long, to fill the queue.
> echo 4 This line is typed while a command runs, and it is long, to fill the queue.
4 This line is typed while a command runs, and it is long, to fill the queue.
> echo 5 This line is typed while a command runs, and it is long, to fill the queue.
5 This line is typed while a command runs, and it is long, to fill the queue.
EOF
    type_line 'sleep 3000' &&
        wait_until "the start of 'sleep 3000'" seen '^> sleep 3000' &&
        type_line 'echo dropped' &&
        printf '\003' >&3 &&
        type_line 'echo kept' || return 1
    prompts=$((prompts + 3))
    wait_until "the prompt after Ctrl+C" prompts_at_least "$prompts" || return 1
    typed=$(tr -d '\r' < "$LOG" | sed -n '/^> sleep 3000$/,$p' | tr '\n' '|')
    if [ "$typed" = '> sleep 3000|> ^C|> echo kept|kept|> ' ]; then
        echo "ok    Ctrl+C during a command drops what was typed before it"
    else
        error "Ctrl+C during a command: $typed"
    fi

    type_line 'usertest 3' &&
        wait_until "the start of 'usertest 3'" seen '^usertest: 3 programs compute' &&
        printf '\003' >&3 &&
        type_line 'usertest 65' || return 1
    prompts=$((prompts + 3))
    wait_until "the prompt after the programs" prompts_at_least "$prompts" || return 1
    typed=$(tr -d '\r' < "$LOG" | sed -n '/^usertest: 3 programs/,$p' | sed 1d | tr '\n' '|')
    usage='usage: usertest [busy programs, 1 to 64]'
    if [ "$typed" = "usertest: stopped|> ^C|> usertest 65|$usage|> " ]; then
        echo "ok    Ctrl+C stops programs"
    else
        error "Ctrl+C while programs run: $typed"
    fi
}

dump_log() {
    echo "--- serial output ($1) ---"
    tr -d '\r' < "$LOG"
    echo "--- end of serial output ---"
}

check() {
    if grep -q -- "$1" "$LOG"; then
        echo "ok    $1"
    else
        error "$1"
    fi
}

# Prints the usable RAM below 4 GiB in KiB from the output of 'mem', or nothing.
usable_ram_kib() {
    tr -d '\r' < "$LOG" |
        sed -n 's/^Usable RAM: *\([0-9][0-9]*\) KiB (.*) below 4 GiB$/\1/p' | head -n 1
}

# Prints "<free> <total>" from the boot line 'Page frames:', or nothing.
page_frame_counts() {
    tr -d '\r' < "$LOG" |
        sed -n 's/^Page frames: \([0-9][0-9]*\) of \([0-9][0-9]*\) free.*/\1 \2/p' | head -n 1
}

# The page frame allocator must count the same usable RAM below 4 GiB as 'mem', in
# frames of 4 KiB. It may come out up to 1 MiB lower, because a frame that a memory map
# entry covers only in part is not RAM to the allocator. The frames in use at boot are
# low memory (159 frames with QEMU), the kernel image, the Multiboot data and the heap's
# first 64 KiB: more than 512 KiB, far less than 64 MiB.
check_page_frames() {
    usable_kib=$(usable_ram_kib)
    counts=$(page_frame_counts)
    if [ -z "$usable_kib" ] || [ -z "$counts" ]; then
        error "page frame counts or usable RAM missing from the log"
        return
    fi
    free_frames=${counts% *}
    total_frames=${counts#* }
    used_frames=$((total_frames - free_frames))
    if [ $((total_frames * 4)) -gt "$usable_kib" ] ||
        [ $((usable_kib - total_frames * 4)) -ge 1024 ]; then
        error "$total_frames page frames do not match $usable_kib KiB of usable RAM below 4 GiB"
    elif [ "$used_frames" -lt 128 ] || [ "$used_frames" -gt 16384 ]; then
        error "$used_frames page frames in use at boot, expected 512 KiB to 64 MiB"
    else
        echo "ok    $free_frames of $total_frames page frames free, $usable_kib KiB of usable RAM"
    fi
}

# free_output N: prints the output of the N-th 'free' in the log.
free_output() {
    tr -d '\r' < "$LOG" | awk -v n="$1" '
        /^> / { inside = $0 == "> free" && ++count == n; next }
        inside'
}

# free_row TEXT NAME: prints the KiB in row NAME (total, used, reserved, allocated or
# free) of the 'free' output TEXT, or nothing.
free_row() {
    printf '%s\n' "$1" | sed -n "s/^ *$2 *\([0-9][0-9]*\) KiB *[0-9]*\.[0-9] MiB.*/\1/p"
}

# free_row_tenths TEXT NAME: prints the MiB in row NAME of the 'free' output TEXT, in
# tenths of a MiB (3071.4 MiB is 30714), or nothing.
free_row_tenths() {
    printf '%s\n' "$1" |
        sed -n "s/^ *$2 *[0-9][0-9]* KiB *\([0-9][0-9]*\)\.\([0-9]\) MiB.*/\1 \2/p" |
        { read -r mib tenth && echo $((mib * 10 + tenth)); }
}

# Prints the first five digits of the address of each single page that 'vm' shows as not mapped
# in the first 4 MiB of RAM, apart from the first page.
unmapped_pages() {
    sed -n 's/^  \(c0[0-3][0-9a-f][0-9a-f]\)000-\1fff  not mapped.*/\1/p' "$LOG" | sort -u
}

# The kernel's code and constants must be read-only, up to its first variable. There must be one page
# that is not mapped, the guard page below the boot stack.
check_kernel_pages() {
    # The kernel goes by the same symbol. D: it is really where the variables are, and not in front of
    # the constants, which would leave them writable.
    kernel_data=$(nm "$KERNEL" | sed -n 's/ D kernel_data$//p')
    check "^  c0001000-c00fffff -> 00001000  4 KiB pages, read/write"
    check "^  c0100000-$(printf '%x' $((0x${kernel_data:-0} - 1))) -> 00100000  4 KiB pages, read-only"
    check "^  c0[0-3][0-9a-f]*000-c03fffff -> 00[0-3][0-9a-f]*000  4 KiB pages, read/write"
    if [ "$(unmapped_pages | wc -l)" -eq 1 ]; then
        echo "ok    page 0x$(unmapped_pages)000 is not mapped, the boot stack's guard"
    else
        error "'vm' does not show one page that is not mapped, the boot stack's guard"
    fi
}

# check_free N: the N-th 'free' must agree with the boot line 'Page frames:', and so
# with the usable RAM below 4 GiB of 'mem' (check_page_frames). Its total is the
# allocator's total in KiB; reserved and allocated add up to used, used and free to the
# total, in KiB and in MiB. The reserved frames are those in use at boot apart from the
# kernel's page tables, 768 KiB with 3 GiB of RAM, the 64 KiB the heap mapped for the root
# file system and the idle thread's stack: at most 128 KiB more than the page tables. The
# desktop allocates its 3 MiB back buffer after the boot line, partly in heap pages that
# were mapped already, so free is 2 to 16 MiB lower than then. The heap's mapped bytes are
# whole pages, its bytes in use and free add up to them, and they are part of the allocated
# frames.
check_free() {
    out=$(free_output "$1")
    counts=$(page_frame_counts)
    total=$(free_row "$out" total)
    used=$(free_row "$out" used)
    reserved=$(free_row "$out" reserved)
    allocated=$(free_row "$out" allocated)
    free=$(free_row "$out" free)
    total_tenths=$(free_row_tenths "$out" total)
    used_tenths=$(free_row_tenths "$out" used)
    reserved_tenths=$(free_row_tenths "$out" reserved)
    allocated_tenths=$(free_row_tenths "$out" allocated)
    free_tenths=$(free_row_tenths "$out" free)
    heap=$(printf '%s\n' "$out" |
        sed -n 's/^Kernel heap (counted in allocated): \([0-9][0-9]*\) bytes mapped$/\1/p')
    heap_bytes=$(printf '%s\n' "$out" |
        sed -n 's/^  \([0-9][0-9]*\) bytes in use in .*, \([0-9][0-9]*\) bytes free$/\1 \2/p')
    if [ -z "$counts" ] || [ -z "$total" ] || [ -z "$used" ] || [ -z "$reserved" ] ||
        [ -z "$allocated" ] || [ -z "$free" ] || [ -z "$total_tenths" ] ||
        [ -z "$used_tenths" ] || [ -z "$reserved_tenths" ] || [ -z "$allocated_tenths" ] ||
        [ -z "$free_tenths" ] || [ -z "$heap" ] || [ -z "$heap_bytes" ]; then
        error "'free' output $1 or the 'Page frames:' line is missing or malformed"
        return
    fi
    boot_total=$((${counts#* } * 4))
    boot_free=$((${counts% *} * 4))
    boot_used=$((boot_total - boot_free))
    heap_used=${heap_bytes% *}
    heap_free=${heap_bytes#* }
    if [ "$total" -ne "$boot_total" ]; then
        error "'free' reports $total KiB in total, the boot line $boot_total KiB"
    elif [ $((reserved + allocated)) -ne "$used" ] || [ $((used + free)) -ne "$total" ]; then
        error "'free' does not add up: $reserved + $allocated KiB used of $used," \
            "$free free of $total"
    elif [ $((reserved_tenths + allocated_tenths)) -ne "$used_tenths" ] ||
        [ $((used_tenths + free_tenths)) -ne "$total_tenths" ]; then
        error "the MiB of 'free' do not add up, in tenths: $reserved_tenths +" \
            "$allocated_tenths used of $used_tenths, $free_tenths free of $total_tenths"
    elif [ $((boot_used - reserved)) -lt 768 ] || [ $((boot_used - reserved)) -gt 896 ]; then
        error "'free' reports $reserved KiB reserved, $boot_used KiB were in use at boot"
    elif [ $((boot_free - free)) -lt 2048 ] || [ $((boot_free - free)) -gt 16384 ]; then
        error "'free' reports $free KiB free, $boot_free KiB were free at boot"
    elif [ $((heap % 4096)) -ne 0 ] || [ $((heap_used + heap_free)) -ne "$heap" ] ||
        [ "$heap" -gt $((allocated * 1024)) ]; then
        error "the heap's $heap_used + $heap_free bytes are not its $heap bytes mapped in" \
            "whole pages, or that is more than the $allocated KiB allocated"
    else
        echo "ok    'free' $1: $used of $total KiB used ($reserved reserved," \
            "$allocated allocated), $free free, heap $heap bytes"
    fi
}

# heap_numbers TEXT: prints "<mapped> <in use> <allocations> <free>", in bytes but for the
# allocations, from the heap's lines of the 'free' output TEXT, or nothing.
heap_numbers() {
    number='\([0-9][0-9]*\)'
    printf '%s\n' "$1" | sed -n \
        -e "s/^Kernel heap (counted in allocated): $number bytes mapped\$/\\1/p" \
        -e "s/^  $number bytes in use in $number allocations*, $number bytes free\$/\\1 \\2 \\3/p" |
        tr '\n' ' ' | awk 'NF == 4 { print $1, $2, $3, $4 }'
}

# check_free_after_heaptest: the stress test trims the heap's free end all the way
# (heap_trim) before it starts, frees everything it allocated, and trims again, so the heap
# ends up at the size it had after that first trim: A in 'heaptest: heap grew from A KiB to
# B KiB'. The first trim may unmap a short free end, less than the 64 KiB at which kfree
# unmaps it; with -m 3G there is none. Nothing else may change: the heap's bytes in use and
# allocations must be as before, and its free bytes lower by just the bytes unmapped. Their
# frames go back, so free and allocated together must not change, and neither may the
# reserved frames. Not even a page table may stay: with -m 3G the heap grows from 3076 to
# 4212 KiB, into its second 4 MiB, but the kernel has all its page tables from the start.
check_free_after_heaptest() {
    before=$(free_output 1)
    after=$(free_output 2)
    grew=$(tr -d '\r' < "$LOG" |
        sed -n 's/^heaptest: heap grew from \([0-9]*\) KiB to \([0-9]*\) KiB.*/\1 \2/p' |
        head -n 1)
    heap_before=$(heap_numbers "$before")
    heap_after=$(heap_numbers "$after")
    if [ -z "$(free_row "$before" allocated)" ] || [ -z "$(free_row "$after" allocated)" ] ||
        [ -z "$grew" ] || [ -z "$heap_before" ] || [ -z "$heap_after" ]; then
        error "'free' or the heap's growth is missing around 'heaptest'"
        return
    fi
    # shellcheck disable=SC2086 # split into the four numbers on purpose
    set -- $heap_before $heap_after
    start=$((${grew% *} * 1024))
    trimmed=$(($1 - start))
    kept=$(($(free_row "$after" allocated) - $(free_row "$before" allocated) + trimmed / 1024))
    if [ "$trimmed" -lt 0 ] || [ "$trimmed" -ge 65536 ] || [ $((trimmed % 4096)) -ne 0 ]; then
        error "'heaptest' trimmed $trimmed bytes of free end before it started ($1 bytes" \
            "mapped before, $start after), expected whole pages, less than 64 KiB"
    elif [ "$5" -ne "$start" ] || [ "$6" -ne "$2" ] || [ "$7" -ne "$3" ] ||
        [ "$8" -ne $(($4 - trimmed)) ]; then
        error "the heap's lines in 'free' changed after 'heaptest' by more than the" \
            "$trimmed bytes of free end it trimmed: $heap_before before, $heap_after after"
    elif [ "$(free_row "$after" reserved)" -ne "$(free_row "$before" reserved)" ] ||
        [ $(($(free_row "$after" free) + $(free_row "$after" allocated))) -ne \
            $(($(free_row "$before" free) + $(free_row "$before" allocated))) ] ||
        [ "$kept" -ne 0 ]; then
        error "'heaptest' kept $kept KiB of frames"
    else
        echo "ok    'free' after 'heaptest': $((trimmed / 1024)) KiB of free end trimmed," \
            "no frame kept"
    fi
}

# Prints the free count from the 'Page frames:' line, or nothing if it is missing.
free_page_frames() {
    tr -d '\r' < "$LOG" |
        sed -n 's/^Page frames: \([0-9][0-9]*\) of [0-9][0-9]* free.*/\1/p' | head -n 1
}

# list_files DIR: prints the files in DIR as 'fstest files' prints those in /: a line of cksum for
# each file, and the name of each directory.
list_files() {
    (cd "$1" && find . -type f -exec cksum {} + &&
        find . -mindepth 1 -type d -exec printf '%s/\n' {} +) |
        sed 's,^\([0-9]* [0-9]* \)*\./,\1/,' | LC_ALL=C sort
}

# find_files DIR: puts the files in DIR into $WORK/expected, and those that 'fstest files' printed
# into $WORK/listed.
find_files() {
    list_files "$1" > "$WORK/expected"
    tr -d '\r' < "$LOG" | sed -n '/^> fstest files$/,/^fstest: /{/^[0-9/]/p;}' |
        LC_ALL=C sort > "$WORK/listed"
}

# check_files DIR: the output of 'fstest files' must be the files in DIR, no more and no less.
check_files() {
    find_files "$1"
    if cmp -s "$WORK/expected" "$WORK/listed"; then
        echo "ok    / has the $(grep -c '^[0-9]' "$WORK/listed") files of $(basename "$1")," \
            "with the right contents"
    else
        error "/ does not have the files of $(basename "$1") (< expected, > found):"
        diff "$WORK/expected" "$WORK/listed"
    fi
}

# check_some_files DIR N: memory was too small for the N files in DIR. What is in / must be some of
# them, all whole, and as many as the kernel says, and it must say that it left out the rest.
check_some_files() {
    find_files "$1"
    totals=$(tr -d '\r' < "$LOG" |
        sed -n 's/^Initial files: \([0-9]*\) unpacked, \([0-9]*\) left out$/\1 \2/p')
    unpacked=${totals% *}
    left_out=${totals#* }
    if grep -vxFf "$WORK/expected" "$WORK/listed"; then
        error "/ has files that are not in $(basename "$1"), or not whole"
    elif [ "${unpacked:-0}" -eq 0 ] || [ "${left_out:-0}" -eq 0 ] ||
        [ $((unpacked + left_out)) -ne "$2" ] ||
        [ "$(wc -l < "$WORK/listed")" -ne "$unpacked" ]; then
        error "the kernel says it unpacked ${unpacked:-no} files and left out ${left_out:-none}" \
            "of $2; $(wc -l < "$WORK/listed") are there"
    else
        echo "ok    $unpacked of $2 files of $(basename "$1") fit, all of them whole"
    fi
}

no_complaint() {
    if seen "^Initial files:"; then
        error "the kernel complained about the initial files"
    fi
}

# With --iso: the CD image must boot, and GRUB must load the initial files with the kernel.
if [ -n "$ISO" ]; then
    boot iso
    wait_for_shell &&
        run 'fstest files' &&
        run 'mem' &&
        run 'about'
    stop_qemu
    check "Graphics: 1024x768, 32-bit"
    check "GRUB"
    # However much RAM there is, GRUB puts its data below 1 MiB and the archive in the lowest free
    # place above that. The kernel reaches the first 256 MiB.
    grep "^Boot [dm]" "$LOG" || true
    check "^Boot data:    at 0x000"
    check "^Boot module:  0x00[0-9a-f]* - 0x00"
    check_files "$ROOT/initrd"
    no_complaint
    [ "$boot_failed" -eq 0 ] || dump_log "boot from the CD image"
    [ "$failed" -eq 0 ] || exit 1
    echo "The CD image boots with its files."
    exit 0
fi

# The commands for files and directories, with the mistakes that must not cost a file. What they
# leave behind is checked with ls here, and byte by byte in 'fstest shell'.
file_session() {
    session files <<'EOF'
# mkdir, touch, ls, in a directory of their own: / can have files from elsewhere.
> pwd
/
> mkdir t
> cd t
> ls
> mkdir docs docs/old "my files"
> touch docs/a docs/b 'my files/to do.txt'
> touch docs/a
> ls
         -  docs/
         -  my files/
> ls docs "my files" docs/a none
         0  docs/a
ls: none: no such file or directory

docs:
         -  old/
         0  a
         0  b

my files:
         0  to do.txt
> mkdir docs none/new docs/a/new
mkdir: docs: already exists
mkdir: none/new: no such file or directory
mkdir: docs/a/new: not a directory
> touch none/new ""
touch: none/new: no such file or directory
touch: "": no such file or directory
> touch docs/ none/ docs/a/
touch: none/: no such file or directory
touch: docs/a/: not a directory
> ls -l
usage: ls [path]...
> touch 'a b
touch: a quote is not closed
# cd, pwd
> cd docs/./old//../../my files
usage: cd [directory]
> cd "docs/./old//../../my files/"
> pwd
/t/my files
> ls
         0  to do.txt
> cd "to do.txt"
cd: to do.txt: not a directory
> cd none
cd: none: no such file or directory
> cd ../..
> pwd
/
> cd t/docs
# cat
> cat a old none
cat: old: is a directory
cat: none: no such file or directory
> cat
usage: cat <file>...
# cp
> cp a c
> cp a ./a
cp: ./a: is the source itself
> cp a b old
> cp a old/a .
cp: ./a: is the source itself
cp: ./a: is another source of this command
> cp old copy
cp: old: is a directory
> cp -r old copy
> cp -r old copy/..
cp: copy/../old: is the source itself
> cp -r . old/new
cp: .: a directory cannot be copied into itself
> cp none new
cp: none: no such file or directory
> cp a none/new
cp: none/new: no such file or directory
> cp a b c
cp: c: not a directory
> cp a old/a copy
cp: copy/a: was just put there
> cp a
usage: cp [-r] <from>... <to>
> ls . copy
.:
         -  old/
         0  a
         0  b
         0  c
         -  copy/

copy:
         0  b
         0  a
# mv
> mv a ./a
mv: ./a: is the source itself
> mv a .
mv: ./a: is the source itself
> mv copy copy/copy
mv: copy: a directory cannot be moved into itself
> mv c copy ../new
mv: ../new: no such file or directory
> mv c copy "../my files"
> mv c new
mv: c: no such file or directory
> mv a new
> mv b new
> mv old new
mv: new: already exists
> mv / newer
mv: /: in use by the system
> ls
         -  old/
         0  new
> ls "../my files"
         0  to do.txt
         0  c
         -  copy/
# The current directory goes along.
> mv ../docs ../papers
> pwd
/t/papers
> mv new .. "../my files"
mv: ..: is the current directory or contains it, so move it on its own
> cd old
> mv ../../papers "/t/my files"
> pwd
/t/my files/papers/old
# rm
> rm ..
rm: ..: is a directory
> rm -r ..
rm: ..: is the current directory or contains it
> rm -r .
rm: .: is the current directory or contains it
> rm -r /
rm: /: is the current directory or contains it
> rm -x a
usage: rm [-r] <path>...
> rm a none b
rm: none: no such file or directory
> ls
> touch -- -r ./-x
> rm -- -r ./-x
> cd
> pwd
/
# In /, and into it: the messages have the path as it was typed.
> touch f
> cp f .
cp: ./f: is the source itself
> cp f /
cp: /f: is the source itself
> cp f t/..
cp: t/../f: is the source itself
> cp t f .
cp: t: is a directory
cp: ./f: is the source itself
> mv t/none f ./
mv: t/none: no such file or directory
mv: ./f: is the source itself
> cd t
> cp /f ..
cp: ../f: is the source itself
> cd
> rm f
> rm t
rm: t: is a directory
> rm -r t
> ls t
ls: t: no such file or directory
EOF
}

# make_test_disk FILE SIZE: a blank disk image with the mark that lets 'disktest' write to it.
make_test_disk() {
    truncate -s "$2" "$1" && mark_test_disk "$1"
}

mark_test_disk() {
    printf 'QWERTY OS TEST DISK\n' | dd of="$1" conv=notrunc 2>/dev/null
}

# pattern FIRST LAST N: prints sectors FIRST to LAST as 'disktest <disk> write N' fills them:
# 32 lines of 16 bytes each, with N, the sector and the line.
pattern() {
    awk -v first="$1" -v last="$2" -v n="$3" 'BEGIN {
        for (s = first; s <= last; s++)
            for (l = 0; l < 32; l++)
                printf "%04d %07x %02x\n", n, s, l
    }'
}

# written N: prints "<first> <last>" for each run of sectors that the kernel says it wrote
# with pattern N.
written() {
    tr -d '\r' < "$LOG" |
        sed -n "s/^disktest: wrote sectors \([0-9]*\) to \([0-9]*\), pattern $1\$/\1 \2/p"
}

# check_written IMAGE N AREAS: the image must hold pattern N in the AREAS runs of sectors that
# the kernel says it wrote.
check_written() {
    written "$2" > "$WORK/areas"
    if [ "$(wc -l < "$WORK/areas")" -ne "$3" ]; then
        error "the kernel reported $(wc -l < "$WORK/areas") areas with pattern $2, expected $3"
        return
    fi
    while read -r first last; do
        pattern "$first" "$last" "$2" > "$WORK/expected"
        if dd if="$1" bs=512 skip="$first" count=$((last - first + 1)) 2>/dev/null |
            cmp -s - "$WORK/expected"; then
            echo "ok    sectors $first to $last of the image hold pattern $2"
        else
            error "sectors $first to $last of the image do not hold pattern $2"
        fi
    done < "$WORK/areas"
}

# The commands for files on a disk, where names keep their spelling but upper and lower case are
# the same. The session starts with the initial files in / and leaves $WORK/on-disk on the disk.
disk_session() {
    session disk <<'EOF'
> cd /disk
> ls
> mkdir Notes
> touch Notes/Plan.txt
> ls NOTES/PLAN.TXT
         0  NOTES/PLAN.TXT
> mkdir NOTES
mkdir: NOTES: already exists
> cp Notes/Plan.txt notes/plan.txt
cp: notes/plan.txt: is the source itself
> mv Notes/Plan.txt notes/PLAN.txt
> mv Notes notes
> ls . notes
.:
         -  notes/

notes:
         0  PLAN.txt
> touch what?
touch: what?: the name has characters that are not allowed
# From memory to the disk and on the disk.
> cp -r /docs .
> cp docs/files.txt "notes/A long name, with spaces.text"
> mv /welcome.txt notes
> cp NOTES/WELCOME.TXT welcome.txt
> cp -r docs gone
> mv docs/commands.txt gone
> cp gone/commands.txt docs
> rm -r gone
> rm GONE
rm: GONE: no such file or directory
> cd /
EOF
}

# new_disk IMAGE SIZE: a disk image as 'make run' makes it, which the kernel formats.
new_disk() {
    sh "$ROOT/tools/make-disk.sh" "$1" "$2" > /dev/null || error "no image $1"
}

# check_disk_files IMAGE DIR [START]: the files on the disk must be those in DIR, when the reader
# above copies them and, where it is installed, mtools does. mtools does not look for a partition,
# so START is the byte at which it starts. The geometry that mtools would check has no meaning here.
check_disk_files() {
    rm -rf "$WORK/copied"
    if python3 "$ROOT/tests/host/fat32_image.py" "$1" get "$WORK/copied" 2> /dev/null &&
        diff -r "$2" "$WORK/copied"; then
        echo "ok    the disk has the $(find "$2" -type f | wc -l) files, with the right contents"
    else
        error "the files on the disk are not those in $(basename "$2") (< expected, > found)"
    fi
    if ! command -v mcopy > /dev/null; then
        echo "skip  mcopy (mtools) is not installed"
        return
    fi
    rm -rf "$WORK/copied"
    mkdir "$WORK/copied"
    if MTOOLS_SKIP_CHECK=1 mcopy -s -Q -i "$1${3:+@@$3}" '::*' "$WORK/copied" &&
        diff -r "$2" "$WORK/copied"; then
        echo "ok    mtools reads the same files"
    else
        error "mtools does not read the files in $(basename "$2") (< expected, > found)"
    fi
}

disk() { # INDEX FILE: the QEMU option for a disk; 0 to 3 is primary master to secondary slave
    echo "-drive if=ide,index=$1,media=disk,format=raw,file=$2"
}

# check_up_to_date IMAGE COMMAND: COMMAND ended the session and must have flushed the volume. The
# number of free clusters in FSInfo, 1,000 bytes from the start, is all ones during a session.
check_up_to_date() {
    if [ "$(od -An -tu4 -j 1000 -N 4 "$1" | tr -d ' ')" != 4294967295 ]; then
        echo "ok    '$2' put the number of free clusters back"
    else
        error "'$2' did not bring the disk up to date"
    fi
}

# check_volume IMAGE [clean]: a reader of FAT32 that shares nothing with the kernel must find
# nothing wrong on the disk. A session that was cut off may leave lost clusters and the like;
# with clean there must be none, and fsck.fat has to agree.
check_volume() {
    if ! python3 "$ROOT/tests/host/fat32_image.py" "$1" > "$WORK/files" 2> "$WORK/problems"; then
        error "$1 is damaged: $(head -n 5 "$WORK/problems")"
    elif [ -n "${2:-}" ] && [ -s "$WORK/problems" ]; then
        error "$1 is not clean: $(head -n 5 "$WORK/problems")"
    else
        echo "ok    the volume on the disk is sound"
    fi
    [ -n "${2:-}" ] || return
    if ! command -v fsck.fat > /dev/null; then
        echo "skip  fsck.fat (dosfstools) is not installed"
    elif fsck.fat -n "$1" > "$WORK/fsck" 2>&1; then
        echo "ok    fsck.fat finds nothing wrong"
    else
        error "fsck.fat: $(cat "$WORK/fsck")"
    fi
}

# The boot with disks that fail. QEMU's blkdebug makes a read, a write and a flush fail, and the
# last disk takes 12 s for every read, longer than the driver waits (10 s). Every failure must
# come back as an error, and the disk before it on the same cable must still work after the
# driver has reset the slow one. The first disk gets a file system, away from its bad sector:
# then the kernel does not look for one on the others, the slow one among them. Because of that
# wait it runs in the background, beside the other boots, with a folder and a QEMU of its own.
# Its output is printed at the end.
bad_disk() { # INDEX FILE KIND [SECTOR]: a disk with errors in reads, writes or flushes
    inject=file.inject-error.0
    printf '%s' "-drive if=ide,index=$1,media=disk,format=raw,file.driver=blkdebug,"
    printf '%s' "file.image.driver=file,file.image.filename=$2,"
    echo "$inject.event=none,$inject.once=off,$inject.iotype=$3${4:+,$inject.sector=$4}"
}
bad_disks() {
    trap stop_qemu EXIT
    trap 'exit 1' HUP INT TERM
    WORK=$WORK/bad-disks
    mkdir "$WORK" || exit 1
    new_disk "$WORK/bad-read.img" 40M
    for name in bad-write bad-flush; do
        make_test_disk "$WORK/$name.img" 16M
    done
    slow=12000000000 # ns
    # shellcheck disable=SC2046
    boot bad-disks $(bad_disk 0 "$WORK/bad-read.img" read 3000) \
        $(bad_disk 1 "$WORK/bad-write.img" write 10007) $(bad_disk 2 "$WORK/bad-flush.img" flush) \
        -blockdev "driver=null-co,node-name=slow,size=16777216,read-zeroes=on,latency-ns=$slow" \
        -device ide-hd,drive=slow,bus=ide.1,unit=1
    wait_for_shell &&
        run 'disks' &&
        run 'disktest 0' &&
        run 'disktest 1 write 1' &&
        run 'disktest 1' &&
        run 'disktest 2 write 3' &&
        run 'disktest 3' &&
        run 'disktest 2 check 3' &&
        run 'uptime'
    stop_qemu

    check "^  FAT32 at /disk, 39\.[0-9] MiB, 39\.[0-9] MiB free"
    check "^  Not mounted: another disk is, at /disk\."
    check "^disktest: sector 3000: the disk reported an error"
    check "^disktest: FAILED: 1 of the first 16384 sectors cannot be read"
    check "^disktest: FAILED: writing sectors 10007 to 10007: the disk reported an error"
    check "^disktest: read 8192 KiB in [0-9]* ms"
    check "^disktest: FAILED: flushing the disk's cache: the disk reported an error"
    check "^disktest: FAILED: reading sectors 0 to 127: the disk did not answer in time"
    check "^disktest: sectors 32638 to 32767 hold pattern 0003"
    check "ticks)"
    if seen "KERNEL PANIC"; then
        error "kernel panicked"
    fi
    # The flush failed and QEMU was stopped, but the disk had accepted the writes, so they must be
    # in the image: closing QEMU's window loses nothing.
    pattern 1 8192 0003 > "$WORK/expected"
    if dd if="$WORK/bad-flush.img" bs=512 skip=1 count=8192 2>/dev/null |
        cmp - "$WORK/expected"; then
        echo "ok    accepted writes are in the image without a flush"
    else
        error "accepted writes are missing from the image without a flush"
    fi
    [ "$boot_failed" -eq 0 ] || dump_log "bad disks"
    return "$failed"
}
bad_disks > "$WORK/bad-disks.out" 2>&1 &
BAD_DISKS_PID=$!

# First boot: run a few commands, then power off with 'halt'. There is no archive with initial
# files, so / must be empty, and that is not worth a message.
boot shell
wait_for_shell &&
    run 'fstest files' &&
    run 'help' &&
    run 'about' &&
    run 'echo hello from Qwerty OS' &&
    run 'mem' &&
    run 'vm' &&
    run 'free' &&
    run 'heaptest' &&
    run 'free' &&
    run 'fstest' &&
    run 'fstest shell' &&
    run 'threadtest' &&
    run 'usertest' &&
    run 'threads' &&
    file_session &&
    typing_session &&
    run 'help files' &&
    run 'uptime' &&
    run 'color 0015' &&
    run 'theme dark' &&
    run 'accent teal' &&
    run 'theme light' &&
    run 'theme sepia' &&
    run 'accent red' &&
    run 'wallpaper blueprint' &&
    run 'wallpaper sky' &&
    run 'clock 12' &&
    run 'clock 24' &&
    run 'clock 13' &&
    run 'mouse 8' &&
    run 'mouse 11' &&
    run 'mouse 5' &&
    run 'widgets' &&
    run 'disks' &&
    run 'nosuchcommand' &&
    run 'halt nowx' &&
    run 'reboot later' &&
    type_line 'halt' &&
    wait_until "QEMU to power off after 'halt'" qemu_stopped
stop_qemu

check "Qwerty OS $VERSION"
check "GDT, IDT, PIC, paging, timer, keyboard and mouse ready."
check "^Page frames: [0-9]* of [0-9]* free, self-test passed\."
# The heap's self-test runs at boot.
check "^Kernel heap at 0xd0000000, self-test passed\."
# 'vm' reads CR0 and CR4 when it runs and walks the page tables. Nothing may be mapped below
# 0xc0000000. From there on are the first 256 MiB of RAM. In the first 4 MiB of them two pages are
# left out: the first one, and the guard page below the boot stack. The heap's pages follow at
# 0xd0000000, the desktop's back buffer among them. Their frames come from above those 256 MiB.
# Then there is nothing up to 0xfe800000, where the devices are: QEMU's framebuffer, 3 MiB at
# 0xfd000000 in physical memory, is mapped there, uncached. Below the last 4 MiB are the stacks of
# the idle thread and of the shell's, with nothing mapped around them. The last 4 MiB must be free
# again after the paging self-test, which borrows them.
check "^Paging: on (CR0.PG = 1, CR4.PSE = 1)"
check "^  00000000-c0000fff  not mapped"
check_kernel_pages
check "^  c0400000-cfffffff -> 00400000  4 MiB pages, read/write"
check "^  d0000000-d0[0-9a-f]* -> 10[0-9a-f]*  4 KiB pages, read/write"
check "^  d0[0-9a-f]*-fe7fffff  not mapped"
check "^  fe800000-feafffff -> fd000000  4 KiB pages, read/write, uncached"
check "^  feb00000-ff803fff  not mapped"
check "^  ff804000-ff80[4-7]fff -> 10[0-9a-f]*  4 KiB pages, read/write"
check "^  ff808000-ff80bfff  not mapped"
check "^  ff80c000-ff80[c-f]fff -> 10[0-9a-f]*  4 KiB pages, read/write"
check "^  ff810000-ffffffff  not mapped"
check "Graphics: 1024x768, 32-bit, framebuffer at 0xfd000000"
check "Type 'help' for a list of commands."
check "^CMOS clock, 1024x768 desktop with windows"
check "^  uptime  *- time since boot"
# The heap stress test checks every byte it writes and the whole heap as it goes, and
# prints "passed" only if the heap is back to where it started.
check "^heaptest: [0-9]* operations"
check "^heaptest: passed"
mkdir "$WORK/nothing"
check_files "$WORK/nothing"
no_complaint
# The file system test compares every call with a model, and prints "passed" only if the tree
# and the heap are back to where they started. The boot self-test panics if it fails.
check "^fstest: 20000 random calls"
check "^fstest: passed"
# 'fstest shell' is the second one. Its cat must keep the bytes of a binary file that would
# clear the screen or move the cursor away from the terminal.
check "^fstest: 300 directories inside each other, copied, moved and removed"
check "^fstest: cp and mv lost nothing while another thread changed the files"
check "^fstest: another thread could not change an unfinished copy"
check "^fstest: rm removed nothing else while another thread moved the directory"
check "^tab	here.\?$"
check "^bytes ?\[2J?????\..\?$"
check "^no end?.\?$"
check "^cp: /fstest/m/copy0\.tmp: an unfinished copy may be left"
check "^mv: /fstest/m/copy0\.tmp: an unfinished copy may be left"
check "^mv: b: the current directory is gone"
if [ "$(grep -c '^fstest: passed' "$LOG")" -ne 2 ]; then
    error "'fstest' or 'fstest shell' did not pass"
fi
# 'threadtest' prints "passed" only if locks, waits, sleeps, turns, the heap and the files were
# right with several threads at once, and all their memory is back. Each thread's line comes whole.
check "^threadtest: 4 threads counted to 800"
check "^threadtest: 4 threads used the same addresses, each with its own memory"
for n in 1 2 3 4; do
    check "^threadtest: thread $n of 4 wrote and read 200 files, 3000 bytes each.\?$"
done
check "^threadtest: passed"
# 'usertest' prints "passed" only if each of its programs did what it had to, or was ended by the
# right exception at the right place, and all that they had is back. What they print must come out,
# without the bytes that would clear the screen.
check "^usertest: this line comes from ring 3"
check "^usertest: ?\[2J?????.\?$"
check "^usertest: passed"
check "^  main            [a-z]* *[0-9]* of 16384 bytes of stack used"
check "^  shell           running  [0-9]* of 16384 bytes of stack used"
check "^  idle            ready    [0-9]* of 16384 bytes of stack used"
if seen "^  test [0-9]" || seen "^  usertest  *[a-z]"; then
    error "'threads' lists a thread of 'threadtest' or 'usertest' that has ended"
fi
check "^  mv <from>\.\.\. <to>  *- move or rename files and directories"
check "^hello from Qwerty OS"
check "^30[67][0-9]\.[0-9] MiB of usable memory below 4 GiB\."
check "Upper memory:"
check "^Usable RAM:   [0-9]* KiB (30[67][0-9]\.[0-9] MiB) below 4 GiB"
check "^Boot data:    at 0x000"
check "0000000000100000 - [0-9a-f]\{16\}  usable"
if seen "above 4 GiB" || seen "^Above 4 GiB"; then
    error "RAM above 4 GiB reported with -m 3G"
fi
check_page_frames
check_free 1
check_free 2
check_free_after_heaptest
check "^usage: color"
check "^Theme: dark, accent blue"
check "^Theme: dark, accent teal"
check "^Theme: light, accent teal"
check "^usage: theme light|dark"
check "^usage: accent blue|teal|green|purple|orange|pink"
check "^Wallpaper: blueprint"
check "^usage: wallpaper horizon|dusk|lagoon|blueprint|pegboard|slate"
if seen "^The wallpaper applies to the desktop only"; then
    error "the wallpaper command said there is no desktop while the desktop ran"
fi
# The clock command shows the time in the new format, from the RTC, whose time varies.
check "^Clock: 12-hour, now \([1-9]\|1[0-2]\):[0-5][0-9]:[0-5][0-9] [AP]M.\?$"
check "^Clock: 24-hour, now \([01][0-9]\|2[0-3]\):[0-5][0-9]:[0-5][0-9].\?$"
check "^usage: clock 12|24"
check "^Mouse speed: 8"
check "^usage: mouse <speed, 1 to 10; 5 is the default>"
check "^Mouse speed: 5"
if seen "applies to the desktop only"; then
    error "a settings command said there is no desktop while the desktop ran"
fi
check "^Opened the Widgets window\."
# QEMU adds an empty CD-ROM drive to every boot here, which is not a disk.
check "^No disks\."
check "ticks)"
check "nosuchcommand: command not found"
check "^usage: halt \[now\]"
check "^usage: reboot \[now\]"
check "Powering off."
if seen "KERNEL PANIC"; then
    error "kernel panicked"
fi
first_free=$(free_page_frames)
first_reserved=$(free_row "$(free_output 1)" reserved)
[ "$boot_failed" -eq 0 ] || dump_log "first boot"

# Second boot: with a 64 KiB Multiboot module, which the page frame allocator must
# reserve; its self-test checks that. It holds zeros, so the kernel must say that it is not
# an archive with initial files. Then the exception handler must catch a divide by zero.
# The kernel halts after the panic screen, so QEMU is stopped here instead of powering off.
dd if=/dev/zero of="$WORK/module.bin" bs=4096 count=16 2>/dev/null
boot crash -initrd "$WORK/module.bin"
wait_for_shell &&
    type_line 'crash' &&
    wait_until "the panic screen" seen "System halted."
stop_qemu

# The kernel prints the 'Page frames:' line only after the self-test passed. The
# boot loader page-aligns modules, so the module takes 16 more frames; its list entry
# and command line may need up to 2 more, if they do not fit in a frame that is
# reserved already.
module_free=$(free_page_frames)
if [ -z "$module_free" ]; then
    error "no 'Page frames:' line with the module: the self-test failed or did not run"
elif [ -z "$first_free" ]; then
    error "no 'Page frames:' line from the first boot to compare the module boot with"
elif [ $((first_free - module_free)) -lt 16 ] || [ $((first_free - module_free)) -gt 18 ]; then
    error "the 64 KiB module took $((first_free - module_free)) page frames, expected 16 to 18"
else
    echo "ok    the 64 KiB module took $((first_free - module_free)) page frames"
fi
check "^Initial files: the boot module is not a ustar archive"
if seen "KERNEL PANIC: Divide by zero (exception 0)"; then
    echo "ok    crash -> divide-by-zero panic screen"
else
    error "crash did not show the divide-by-zero panic screen"
fi
[ "$boot_failed" -eq 0 ] || dump_log "second boot"

# Third boot: 'reboot' must reset the machine. -action reboot=reset overrides
# -no-reboot for this boot, so the kernel must start again and reach the shell; a
# power-off or a crash would end QEMU instead. Of two new disks the kernel formats the first and
# must not touch the second, also when it starts again. 'reboot' brings the first up to date, and
# saves a setting that changed right before it.
new_disk "$WORK/first.img" 64M
new_disk "$WORK/second.img" 64M
cp --sparse=always "$WORK/second.img" "$WORK/second.orig"
# shellcheck disable=SC2046 # split into two words on purpose
boot reboot -action reboot=reset $(disk 0 "$WORK/first.img") $(disk 1 "$WORK/second.img")
wait_for_shell &&
    run 'mkdir /disk/new' &&
    run 'disks' &&
    type_line 'mouse 8' &&
    type_line 'reboot' &&
    prompts=$((prompts + 2)) &&
    wait_until "the shell to start again after 'reboot'" prompts_at_least "$prompts" &&
    run 'cat /disk/settings.txt'
stop_qemu

check "Rebooting..."
check "^  FAT32 at /disk, 62\.9 MiB, 62\.9 MiB free"
check "^  Not mounted: another disk is, at /disk\."
check "^mouse=8"
check_volume "$WORK/first.img" clean
check_up_to_date "$WORK/first.img" reboot
if grep -q '^/new' "$WORK/files" && cmp "$WORK/second.img" "$WORK/second.orig"; then
    echo "ok    only the first of two new disks was formatted"
else
    error "the first new disk has no directory, or the second one changed"
fi
[ "$boot_failed" -eq 0 ] || dump_log "third boot"

# Fourth boot: on a PC without ACPI, 'halt now' cannot power off. It must say so and
# stop the CPU, which leaves QEMU running. The clock starts 30 s after midnight here, a
# later -rtc than the one in QEMUFLAGS, so that 'clock 12' shows that 0:00 is 12 AM.
boot halt-no-acpi -machine pc,acpi=off -rtc base=2026-01-01T00:00:30
if wait_for_shell &&
    run 'clock 12' &&
    type_line 'halt now' &&
    wait_until "the message after 'halt now'" seen "It is now safe to turn off your computer."; then
    if qemu_running; then
        echo "ok    halt now without ACPI -> message, QEMU still running"
    else
        error "QEMU exited after 'halt now' without ACPI"
    fi
fi
stop_qemu
check "^Clock: 12-hour, now 12:0[0-9]:[0-5][0-9] AM"
[ "$boot_failed" -eq 0 ] || dump_log "fourth boot"

# Fifth boot: with 4 GiB of RAM, of which QEMU puts 1 GiB above 4 GiB. 'mem' must show
# that on its own line, and 'free', which counts only what the kernel can use, must still
# agree with the boot line and with the usable RAM below 4 GiB.
# Then 'crash null' reads address 0. The first page is not mapped, so the read must end
# in the page-fault panic with the address and the cause. If the page were mapped, the
# command would say so and return to the prompt instead.
null_read_done() {
    seen "System halted." || seen "without a page fault" ||
        prompts_at_least $((prompts + 1))
}
boot null -m 4G
wait_for_shell &&
    run 'mem' &&
    run 'free' &&
    type_line 'crash null' &&
    wait_until "the panic screen" null_read_done
stop_qemu

check "^30[67][0-9]\.[0-9] MiB of usable memory below 4 GiB\."
check "^1024\.0 MiB above 4 GiB, which the kernel cannot use\."
check "^Usable RAM:   [0-9]* KiB (30[67][0-9]\.[0-9] MiB) below 4 GiB"
check "^Above 4 GiB:  1048576 KiB (1024\.0 MiB), which the kernel cannot use"
check "^  0000000100000000 - 000000013fffffff  usable"
check_page_frames
check_free 1
check "KERNEL PANIC: Page fault (exception 14) \*\*\*"
check "^Address 0x00000000: page not present, read, kernel mode"
check "cr2=00000000"
check "^System halted\. Thread: shell"
[ "$boot_failed" -eq 0 ] || dump_log "fifth boot"

# Sixth boot: 'crash heap' frees a block twice. The heap must panic with the double free
# and the block. If it missed it, the command says so and returns to the prompt.
double_free_done() {
    seen "System halted." || seen "without a panic" || prompts_at_least 2
}
boot double-free
wait_for_shell &&
    type_line 'crash heap' &&
    wait_until "the panic screen" double_free_done
stop_qemu

check "KERNEL PANIC: Kernel heap: double free"
check "^kfree(0xd0[0-9a-f]*): block at 0xd0[0-9a-f]*, magic f4eeb10c"
check "^Problem at 0xd0[0-9a-f]*, called from 0xc0[0-9a-f]*\."
check "^System halted."
[ "$boot_failed" -eq 0 ] || dump_log "sixth boot"

# Seventh boot: with 16 MiB of RAM, so that frames run out long before the address space.
# 'heaptest oom' makes kmalloc and krealloc fail for want of frames, which must give back
# every frame they mapped, then fills the heap until kmalloc returns NULL and frees it all
# again. 'fstest oom' does the same with files, which must stay readable and removable with
# no memory left.
boot oom -m 16M
wait_for_shell &&
    run 'heaptest oom' &&
    run 'fstest oom'
stop_qemu

check "^Kernel heap at 0xd0000000, self-test passed\."
check "^heaptest: kmalloc([0-9]* KiB) -> NULL, frames back"
check "^heaptest: krealloc to [0-9]* KiB -> NULL, the block kept its contents"
check "^heaptest: [0-9]* blocks of 64 KiB filled the heap"
check "^heaptest: all freed, heap as before, frames back"
check "^heaptest: passed"
check "^fstest: two files hold [0-9]* KiB"
check "^fstest: passed"
if seen "KERNEL PANIC"; then
    error "kernel panicked"
fi
[ "$boot_failed" -eq 0 ] || dump_log "seventh boot"

# Eighth boot: with 4 MiB of RAM, which the first page table maps alone, so the direct map
# has no 4 MiB page. The paging self-test must pass without one. The desktop's 3 MiB back
# buffer does not fit: the kernel must say so, give back the frames it took for it, and
# start the shell in text mode. The root file system is then all there is in the heap's
# first 64 KiB, so 'heaptest oom' starts with a free end shorter than the 64 KiB that kfree
# unmaps (#81) and must still find the heap as it was. Without a desktop, 'wallpaper',
# 'clock' and 'mouse' must say that they apply to the desktop only, 'widgets' that there is
# no desktop to open its window on, and 'about' must not name a resolution. 'halt' has no
# windows to ask about unsaved text, and powers off.
boot small -m 4M
wait_for_shell &&
    run 'vm' &&
    run 'free' &&
    run 'heaptest oom' &&
    run 'wallpaper dusk' &&
    run 'clock 12' &&
    run 'mouse 8' &&
    run 'widgets' &&
    run 'about' &&
    typing_session &&
    run 'threadtest 20' &&
    run 'usertest' &&
    type_line 'halt' &&
    wait_until "QEMU to power off after 'halt'" qemu_stopped
stop_qemu

check "^Kernel heap at 0xd0000000, self-test passed\."
check "^Display adapter found, but setting up graphics failed"
check "Staying in text mode\."
check_kernel_pages
check "^  c0400000-cfffffff  not mapped"
check "^  d0000000-d00[0-9a-f]* -> [0-9a-f]*  4 KiB pages, read/write"
check "^heaptest: all freed, heap as before"
check "^heaptest: passed"
check "^Wallpaper: dusk"
check "^The wallpaper applies to the desktop only, which is not running\."
check "^The clock format applies to the desktop only, which is not running\."
check "^The mouse speed applies to the desktop only, which is not running\."
check "^widgets: the desktop is not running"
check "^CMOS clock, text mode, console"
check "^threadtest: passed"
check "^usertest: passed"
if seen "KERNEL PANIC" || seen "^Graphics:"; then
    error "kernel panicked or started the desktop with 4 MiB of RAM"
fi
# The failed back buffer must have given back every frame it took: what 'free' shows
# as free is what the boot line counted before the desktop tried to start, less the 16 KiB
# for the stack of the shell's thread.
boot_free=$(free_page_frames)
now_free=$(free_row "$(free_output 1)" free)
if [ -z "$boot_free" ] || [ -z "$now_free" ] || [ "$now_free" -ne $((boot_free * 4 - 16)) ]; then
    error "${now_free:-no} KiB free after the failed back buffer, ${boot_free:-no} frames at boot"
else
    echo "ok    the failed back buffer gave back its frames: $now_free KiB free"
fi
[ "$boot_failed" -eq 0 ] || dump_log "eighth boot"

# Ninth boot: with the archive that make builds from the folder initrd/. Its files must be in /,
# without a word at boot and still after 'fstest', and its memory must be free again: no more
# reserved than without it. The files must be plain ASCII with lines that fit the Terminal, too.
boot initrd -initrd "$INITRD"
wait_for_shell &&
    run 'fstest' &&
    run 'fstest files' &&
    run 'free'
stop_qemu

check_files "$ROOT/initrd"
no_complaint
check "^fstest: passed"
check "Graphics: 1024x768, 32-bit"
reserved=$(free_row "$(free_output 1)" reserved)
if [ -n "$reserved" ] && [ "$reserved" = "$first_reserved" ]; then
    echo "ok    the archive's memory is free again: $reserved KiB reserved, as without it"
else
    error "${reserved:-no} KiB reserved with the archive, ${first_reserved:-no} KiB without it"
fi
if LC_ALL=C grep -rnE '[^ -~]|.{80}' "$ROOT/initrd"; then
    error "a line in initrd/ has 80 characters or more, or is not plain ASCII"
fi
[ "$boot_failed" -eq 0 ] || dump_log "ninth boot"

# Tenth boot: an archive made to do harm. What is good in it must be unpacked, up to the header
# that is damaged, and the desktop must start. The first five bad entries get a line each at
# boot, and the sixth, a link, is only counted. The file with the 255-byte path, in directories
# the archive does not list, needs the prefix field. The first two entries are a pax header, which
# could hold the real name of the file after it, and a file of type 7, which tar never writes.
mkdir "$WORK/entries" "$WORK/hostile"
for n in 1 2 3 4 5 6 7 8 9; do
    echo "file $n" > "$WORK/entries/$n"
done
# Without the two blocks of zeros at the end, archives can be put one after the other.
tar --format=pax --pax-option=comment:=x -b1 -cf - -C "$WORK/entries" 8 |
    head -c -1024 > "$WORK/pax.tar"
tar --format=ustar -b1 -cf - -C "$WORK/entries" 9 | head -c -1024 > "$WORK/type7.tar"
sum=$(dd if="$WORK/type7.tar" bs=1 skip=148 count=6 2>/dev/null)
printf '%06o' $((0$sum + 7)) | dd of="$WORK/type7.tar" bs=1 seek=148 conv=notrunc 2>/dev/null
printf '7' | dd of="$WORK/type7.tar" bs=1 seek=156 conv=notrunc 2>/dev/null
ln -s 1 "$WORK/entries/link"
dir=$(printf '%077d' 0)
long=$dir/$dir/$(printf '%099d' 0)
tar --format=ustar -cPf "$WORK/names.tar" -C "$WORK/entries" --transform='flags=r' \
    --transform='s,^1$,good.txt,' --transform='s,^2$,/absolute.txt,' \
    --transform='s,^3$,docs/../../up.txt,' --transform='s,^4$,good.txt/below.txt,' \
    --transform="s,^5\$,$long," --transform='s,^6$,last.txt,' \
    --transform='s,^7$,damaged.txt,' 1 2 3 4 link 5 6 7
cat "$WORK/pax.tar" "$WORK/type7.tar" "$WORK/names.tar" > "$WORK/hostile.tar"
mkdir -p "$WORK/hostile/$dir/$dir"
cp "$WORK/entries/8" "$WORK/hostile/8"
cp "$WORK/entries/1" "$WORK/hostile/good.txt"
cp "$WORK/entries/5" "$WORK/hostile/$long"
cp "$WORK/entries/6" "$WORK/hostile/last.txt"
at=$(grep -abo 'damaged\.txt' "$WORK/hostile.tar" | cut -d: -f1)
printf 'D' | dd of="$WORK/hostile.tar" bs=1 seek="${at:-0}" conv=notrunc 2>/dev/null
boot hostile -initrd "$WORK/hostile.tar"
wait_for_shell &&
    run 'fstest files'
stop_qemu

check_files "$WORK/hostile"
check "^Initial files: \./PaxHeaders[^ ]*: pax headers are not read"
check "^Initial files: 9: not a file or directory"
check "^Initial files: /absolute\.txt: the name starts with /"
check "^Initial files: docs/\.\./\.\./up\.txt: the name has \.\. in it"
check "^Initial files: good\.txt/below\.txt: not a directory"
check "^Initial files: and 1 more"
check "^Initial files: the archive is damaged at byte ${at:-?}: wrong checksum"
check "^Initial files: 4 unpacked, 6 left out, the rest not read"
check "Graphics: 1024x768, 32-bit"
[ "$boot_failed" -eq 0 ] || dump_log "tenth boot"

# Eleventh boot: an archive that was cut off in the middle of its last file, as by a copy that
# failed. The files before that one must be there, and no part of it. This PC has a display
# adapter that the desktop cannot use, so the files must be there in text mode too. Small files
# take more memory than they do in the archive, so the kernel would overwrite the rest of the
# archive if it gave that memory back too early. It has a disk as well, on which text mode must save
# a setting after the command that changes it.
mkdir "$WORK/cut"
seq 100 | while read -r n; do echo "small $n" > "$WORK/cut/$n.txt"; done
seq 20000 > "$WORK/cut/last.txt"
tar --format=ustar --sort=name -cf "$WORK/whole.tar" -C "$WORK/cut" .
head -c 150000 "$WORK/whole.tar" > "$WORK/cut.tar"
rm "$WORK/cut/last.txt"
mkdir "$WORK/cut/disk" # not in the archive: where the disk is
new_disk "$WORK/text-mode.img" 64M
# shellcheck disable=SC2046
boot cut -initrd "$WORK/cut.tar" -vga cirrus $(disk 0 "$WORK/text-mode.img")
wait_for_shell &&
    run 'fstest files' &&
    run 'clock 12' &&
    run 'cat /disk/settings.txt'
stop_qemu

check_files "$WORK/cut"
check "^Initial files: the archive is damaged at byte 102912: a file runs past the end"
check "^Initial files: 100 unpacked, 0 left out, the rest not read"
check "No Bochs/QEMU display adapter found, staying in text mode\."
check "^clock=12"
[ "$boot_failed" -eq 0 ] || dump_log "eleventh boot"

# Twelfth boot: 7 MiB of RAM cannot hold 700 files of one byte, 4 KiB each, next to the kernel
# and the desktop. The kernel must unpack what fits, whole files only, say so, and leave enough
# memory for the desktop to start.
mkdir "$WORK/many"
(cd "$WORK/many" && seq 700 | while read -r n; do printf x > "$n"; done)
tar --format=ustar --sort=name -cf "$WORK/many.tar" -C "$WORK/many" .
boot little-memory -m 7M -initrd "$WORK/many.tar"
wait_for_shell &&
    run 'fstest files'
stop_qemu

check "^Initial files: .*: out of memory"
check "Graphics: 1024x768, 32-bit"
check_some_files "$WORK/many" 700
[ "$boot_failed" -eq 0 ] || dump_log "twelfth boot"

# Thirteenth boot: so little RAM that the desktop only fits once the archive of 1 MiB is gone
# from memory. It must start, as it does without the archive. Two names are in the archive twice:
# twice.txt is replaced, and counts as one file; the second note.txt comes last and does not fit,
# so the first one must stay.
mkdir "$WORK/large"
for n in 1 2 3 4 5 6 7 8 9 10 11; do
    seq "${n}00000" "${n}12800" > "$WORK/large/$n" # 88 KiB, or 100 KiB with 7 digits
done
for n in note twice-old twice; do
    echo "$n" > "$WORK/large/$n"
done
(cd "$WORK/large" && tar --format=ustar -cf ../large.tar --transform='s,^twice-old$,twice,' \
    --transform='s,^11$,note,' note twice-old twice 1 2 3 4 5 6 7 8 9 10 11)
rm "$WORK/large/twice-old"
mv "$WORK/large/11" "$WORK/new-note"
boot tight -m 5760K -initrd "$WORK/large.tar"
wait_for_shell &&
    run 'fstest files'
stop_qemu

check "^Initial files: note: out of memory"
check "Graphics: 1024x768, 32-bit"
# 10 files, note, twice, and the second note, which is left out
check_some_files "$WORK/large" 13
check "^$(cksum < "$WORK/large/note") /note"
[ "$boot_failed" -eq 0 ] || dump_log "thirteenth boot"

# Fourteenth boot: the same archive with less RAM, too little for the desktop. Nothing may be held
# back for it, so that all the files fit, the second note too. With 4 MiB they just did, until the
# kernel grew by two pages. 256 KiB more leave it room to grow, and the desktop needs over 5 MiB.
mv "$WORK/new-note" "$WORK/large/note"
boot no-desktop -m 4352K -initrd "$WORK/large.tar"
wait_for_shell &&
    run 'fstest files'
stop_qemu

check_files "$WORK/large"
no_complaint
check "^Display adapter found, but setting up graphics failed"
[ "$boot_failed" -eq 0 ] || dump_log "fourteenth boot"

# Fifteenth boot: the archive is the second of two modules. The kernel must find it, and give back
# its memory, not that of the first one, whose 64 KiB stay reserved.
boot two-modules -initrd "$WORK/module.bin,$INITRD"
wait_for_shell &&
    run 'fstest files' &&
    run 'mem' &&
    run 'free'
stop_qemu

check_files "$ROOT/initrd"
no_complaint
if [ "$(grep -c "^Boot module:  0x00[0-9a-f]* - 0x00" "$LOG")" -eq 2 ]; then
    echo "ok    'mem' shows both modules"
else
    error "'mem' does not show two modules right behind the kernel"
fi
reserved=$(free_row "$(free_output 1)" reserved)
if [ -n "$reserved" ] && [ "$reserved" -eq $((${first_reserved:-0} + 64)) ]; then
    echo "ok    only the archive's memory is free again: $reserved KiB reserved, 64 for the other"
else
    error "${reserved:-no} KiB reserved with two modules, ${first_reserved:-no} KiB without any," \
        "expected 64 more"
fi
[ "$boot_failed" -eq 0 ] || dump_log "fifteenth boot"

# Sixteenth boot: three disks and a CD, which is not one. The last sector numbers of the large disk
# need more than 24 bits (it takes no space: the file is sparse). 'disktest' writes to the two
# test disks and must refuse to write to the third, which has data but no mark. Then 'halt'.
make_test_disk "$WORK/large.img" 9G
head -c 1M /dev/urandom > "$WORK/data.img"
cp "$WORK/data.img" "$WORK/data.orig"
head -c 16M /dev/urandom > "$WORK/small.img"
mark_test_disk "$WORK/small.img"
cp "$WORK/small.img" "$WORK/small.expected"
# shellcheck disable=SC2046 # split into two words on purpose, here and below
boot disks $(disk 0 "$WORK/large.img") $(disk 1 "$WORK/data.img") -cdrom "$WORK/module.bin" \
    $(disk 3 "$WORK/small.img")
wait_for_shell &&
    run 'disks' &&
    run 'disktest 0 write 1234' &&
    run 'disktest 1' &&
    run 'disktest 1 write 1234' &&
    run 'disktest 2 write 4321' &&
    run 'disktest 2 check 1234' &&
    run 'disktest 3' &&
    type_line 'halt' &&
    wait_until "QEMU to power off after 'halt'" qemu_stopped
stop_qemu

check "^Disk 0: QEMU HARDDISK, 9216\.0 MiB (18874368 sectors), primary master"
check "^Disk 1: QEMU HARDDISK, 1\.0 MiB (2048 sectors), primary slave"
check "^Disk 2: QEMU HARDDISK, 16\.0 MiB (32768 sectors), secondary slave"
check "^  Not mounted: there is no FAT32 volume on it\."
check "^disktest: requests past the end refused"
check "^disktest: read 1024 KiB in [0-9]* ms"
check "^disktest: passed"
check "^disktest: this is not a test disk, so nothing was written or checked"
check "^disktest: FAILED: sector 1 does not hold pattern 1234"
check "^disktest: there is no disk 3"
# What the kernel says it wrote must be in the images, and nothing else may have changed.
check_written "$WORK/large.img" 1234 5
check_written "$WORK/small.img" 4321 3
written 4321 | while read -r first last; do
    pattern "$first" "$last" 4321 |
        dd of="$WORK/small.expected" bs=512 seek="$first" conv=notrunc 2>/dev/null
done
if cmp "$WORK/small.img" "$WORK/small.expected"; then
    echo "ok    nothing else on the small disk changed"
else
    error "the small disk changed outside the sectors that were written"
fi
if cmp "$WORK/data.img" "$WORK/data.orig"; then
    echo "ok    the disk that is not a test disk did not change"
else
    error "the disk that is not a test disk changed"
fi
[ "$boot_failed" -eq 0 ] || dump_log "sixteenth boot"

# Seventeenth boot: a new virtual machine must read back what the sixteenth boot wrote.
# shellcheck disable=SC2046
boot disks-again $(disk 0 "$WORK/large.img") $(disk 3 "$WORK/small.img")
wait_for_shell &&
    run 'disktest 0 check 1234' &&
    run 'disktest 1 check 4321'
stop_qemu

check "^disktest: sectors 16777166 to 16777265 hold pattern 1234"
check "^disktest: sectors 32638 to 32767 hold pattern 4321"
if [ "$(grep -c '^disktest: passed' "$LOG")" -eq 2 ]; then
    echo "ok    both disks kept what the boot before wrote"
else
    error "a disk lost what the boot before wrote"
fi
[ "$boot_failed" -eq 0 ] || dump_log "seventeenth boot"

# Eighteenth boot: a new disk, which the kernel formats and mounts at /disk, and one of zeros,
# which it must not touch. 'fstest /disk' runs the random calls there and removes everything
# again, the session leaves some files, and 'halt' leaves the volume clean.
new_disk "$WORK/files.img" 512M
truncate -s 64M "$WORK/zeros.img"
mkdir -p "$WORK/on-disk/notes"
cp -r "$ROOT/initrd/docs" "$ROOT/initrd/welcome.txt" "$WORK/on-disk"
cp "$ROOT/initrd/welcome.txt" "$WORK/on-disk/notes"
cp "$ROOT/initrd/docs/files.txt" "$WORK/on-disk/notes/A long name, with spaces.text"
: > "$WORK/on-disk/notes/PLAN.txt"
fast=,cache=unsafe # no fsync on the machine that runs the test: the page cache is enough here
# shellcheck disable=SC2046
boot files -m 64M -initrd "$INITRD" $(disk 0 "$WORK/zeros.img") \
    $(disk 1 "$WORK/files.img$fast")
wait_for_shell &&
    run 'disks' &&
    run 'fstest /disk 3000' &&
    run 'fstest /disks' &&
    disk_session &&
    type_line 'halt' &&
    wait_until "QEMU to power off after 'halt'" qemu_stopped
stop_qemu

check "^  Not mounted: there is no FAT32 volume on it\."
check "^  FAT32 at /disk, 51[01]\.[0-9] MiB, 51[01]\.[0-9] MiB free"
check "^fstest: 250 files in one directory"
check "^fstest: 3000 random calls"
check "^fstest: passed"
check "^usage: fstest \[/disk\]"
if seen "Read-only" || seen "KERNEL PANIC"; then
    error "the new disk is read-only, or the kernel panicked"
fi
check_volume "$WORK/files.img" clean
check_up_to_date "$WORK/files.img" halt
check_disk_files "$WORK/files.img" "$WORK/on-disk"
if cmp -s -n 67108864 "$WORK/zeros.img" /dev/zero; then
    echo "ok    the disk of zeros did not change"
else
    error "the kernel wrote to a disk without the mark"
fi
[ "$boot_failed" -eq 0 ] || dump_log "eighteenth boot"

# Nineteenth boot: QEMU is killed in the middle of the random calls, as when its window is
# closed. The volume must be sound.
# shellcheck disable=SC2046
boot files-killed -m 64M $(disk 0 "$WORK/files.img$fast")
wait_for_shell &&
    type_line 'fstest /disk 10000000' &&
    wait_until "the random calls to start" seen "^fstest: [0-9]* appends"
sleep 2
kill_qemu
check_volume "$WORK/files.img"
if grep -q '^/fstest/.' "$WORK/files"; then
    echo "ok    the test was cut off with $(grep -c '^/fstest/.' "$WORK/files") files and directories"
else
    error "nothing of the test is on the disk, so it did not stop in the middle"
fi
[ "$boot_failed" -eq 0 ] || dump_log "nineteenth boot"

# Twentieth boot: what was on the disk before must still be there, and the disk can be written.
# The rest of the test that was cut off must be in the way of another one, until it is removed.
# shellcheck disable=SC2046
boot files-again -m 64M $(disk 0 "$WORK/files.img$fast")
wait_for_shell &&
    run 'fstest /disk' &&
    run 'rm -r /disk/fstest' &&
    run 'fstest files' &&
    run 'fstest /disk 100' &&
    run 'disks' &&
    type_line 'halt' &&
    wait_until "QEMU to power off after 'halt'" qemu_stopped
stop_qemu

mkdir "$WORK/mounted"
cp -r "$WORK/on-disk" "$WORK/mounted/disk"
check "^fstest: FAILED: /disk/fstest: already exists"
check_files "$WORK/mounted"
check "^fstest: 100 random calls"
check "^  FAT32 at /disk, 51[01]\.[0-9] MiB, 5[01][0-9]\.[0-9] MiB free"
if seen "Read-only"; then
    error "the volume is read-only after QEMU was killed"
fi
check_volume "$WORK/files.img"
check_disk_files "$WORK/files.img" "$WORK/on-disk"
[ "$boot_failed" -eq 0 ] || dump_log "twentieth boot"

# Twenty-first boot: a disk with a partition, made without Qwerty OS, with its files in pieces.
# They must all be in /disk. The archive with the initial files has a directory disk too, and
# nothing of that may get onto the disk: a session that only reads must not change a byte, also
# when it ends with 'halt' and the number of free clusters is unknown.
mkdir -p "$WORK/other/disk/Příliš žluťoučký kůň" "$WORK/archive/disk/new"
cp -r "$ROOT/initrd/." "$WORK/other/disk"
head -c 70000 /dev/urandom > "$WORK/other/disk/Příliš žluťoučký kůň/random numbers.bin"
echo "from the archive" > "$WORK/archive/disk/welcome.txt"
echo "from the archive" > "$WORK/archive/disk/new.txt"
tar --format=ustar -cf "$WORK/archive.tar" -C "$WORK/archive" disk
python3 "$ROOT/tests/host/fat32_image.py" "$WORK/other.img" make "$WORK/other/disk" ||
    error "no image with files"
cp "$WORK/other.img" "$WORK/other.orig"
# shellcheck disable=SC2046
boot other-disk -m 64M -initrd "$WORK/archive.tar" $(disk 0 "$WORK/other.img")
wait_for_shell &&
    run 'fstest files' &&
    run 'disks' &&
    type_line 'halt' &&
    wait_until "QEMU to power off after 'halt'" qemu_stopped
stop_qemu

check_files "$WORK/other"
no_complaint
check "^  FAT32 at /disk, 0\.4 MiB, 0\.[0-9] MiB free"
if cmp "$WORK/other.img" "$WORK/other.orig"; then
    echo "ok    reading and the initial files did not change the disk"
else
    error "the disk changed in a session that only read"
fi
[ "$boot_failed" -eq 0 ] || dump_log "twenty-first boot"

# Twenty-second boot: the settings from a file that was made on another system, with its own
# spelling and a value that makes no sense. The desktop must come up in its resolution. A save that
# was cut off has left a file behind, which is read-only now: 'halt' must say so, and leave every
# file as it is.
mkdir -p "$WORK/settings/disk"
printf '# mine\r\nTheme = Dark\r\nfont=big\r\nmouse=fast\r\ndisplay=800x600\r\n' \
    > "$WORK/settings/disk/SETTINGS.TXT"
cp -r "$WORK/settings" "$WORK/settings2"
echo "left over" > "$WORK/settings/disk/settings.new"
chmod a-w "$WORK/settings/disk/settings.new"
for name in settings settings2; do
    python3 "$ROOT/tests/host/fat32_image.py" "$WORK/$name.img" make "$WORK/$name/disk" ||
        error "no image with $name"
done
# shellcheck disable=SC2046
boot settings -m 64M $(disk 0 "$WORK/settings.img")
wait_for_shell &&
    run 'accent pink' &&
    type_line 'halt' &&
    wait_until "QEMU to power off after 'halt'" qemu_stopped
stop_qemu

check "^Graphics: 800x600, 32-bit"
check "^Theme: dark, accent pink"
check "^The settings were not saved\. /disk/settings\.new: read-only\."
check_disk_files "$WORK/settings.img" "$WORK/settings/disk" $((63 * 512))
[ "$boot_failed" -eq 0 ] || dump_log "twenty-second boot"

# Twenty-third boot: the same with a directory in the place of the new file. Once that is gone,
# the next change saves both, at once with 'halt', and changes nothing else in the file.
# shellcheck disable=SC2046
boot settings2 -m 64M $(disk 0 "$WORK/settings2.img")
wait_for_shell &&
    run 'mkdir /disk/settings.new' &&
    run 'theme light' &&
    sleep 1 &&
    run 'cat /disk/settings.txt' &&
    run 'rm -r /disk/settings.new' &&
    run 'accent pink' &&
    type_line 'halt' &&
    wait_until "QEMU to power off after 'halt'" qemu_stopped
stop_qemu

check "^Theme = Dark"
if seen "^The settings were not saved"; then
    error "the settings were not saved in the end"
fi
printf '# mine\r\nTheme = light\r\nfont=big\r\nmouse=fast\r\ndisplay=800x600\r\naccent=pink\r\n' \
    > "$WORK/settings2/disk/SETTINGS.TXT"
check_volume "$WORK/settings2.img"
check_disk_files "$WORK/settings2.img" "$WORK/settings2/disk" $((63 * 512))
[ "$boot_failed" -eq 0 ] || dump_log "twenty-third boot"

# Twenty-fourth boot: 'crash stack' has a thread use up its stack. The CPU cannot push the page
# fault's frame on it any more, so the panic must come from the double fault, on a stack of its
# own, with the thread's name and the address in the 16 KiB below the stack, which is the third one
# after idle's and the shell's. Without that task the PC would reset, which ends QEMU.
boot stack
wait_for_shell &&
    type_line 'crash stack' &&
    wait_until "the panic screen" seen "System halted."
stop_qemu

check "KERNEL PANIC: Stack overflow \*\*\*"
check "^The thread \"deep\" ran into the guard page below its stack\."
check "cr2=ff813[0-9a-f]\{3\}"
check "^System halted\. Thread: deep"
[ "$boot_failed" -eq 0 ] || dump_log "twenty-fourth boot"

# Twenty-fifth boot: 'crash full' runs an invalid instruction with 900 bytes of the shell's stack
# left. A panic takes more, so it must go to a stack of its own. If it did not, a stack overflow
# would follow as a second panic, which the screen would not show.
boot full
wait_for_shell &&
    type_line 'crash full' &&
    wait_until "the panic screen" seen "System halted."
stop_qemu

check "KERNEL PANIC: Invalid opcode (exception 6) \*\*\*"
check "esp=ff80c384"
check "^System halted\."
if [ "$(grep -c "KERNEL PANIC" "$LOG")" -ne 1 ]; then
    error "a panic with little stack left ran into another one"
fi
[ "$boot_failed" -eq 0 ] || dump_log "twenty-fifth boot"

# Twenty-sixth boot: 'crash lost' pushes with a stack pointer that leads to the first page. That is
# a double fault too, but no stack was used up, and the panic must not say so.
boot lost
wait_for_shell &&
    type_line 'crash lost' &&
    wait_until "the panic screen" seen "System halted."
stop_qemu

check "KERNEL PANIC: Double fault (exception 8) \*\*\*"
check "esp=00000800  cr2=000007fc"
check "^System halted\."
[ "$boot_failed" -eq 0 ] || dump_log "twenty-sixth boot"

# Twenty-seventh boot: 'crash lock' has a thread fail in the middle of a kprintf. It holds the
# console's lock, and the panic must print all the same.
boot lock
wait_for_shell &&
    type_line 'crash lock' &&
    wait_until "the panic screen" seen "System halted."
stop_qemu

check "KERNEL PANIC: Page fault (exception 14) \*\*\*"
check "^Address 0x00000010: page not present, read, kernel mode"
check "^System halted\. Thread: printer"
[ "$boot_failed" -eq 0 ] || dump_log "twenty-seventh boot"

# Twenty-eighth boot: a PC like VirtualBox, with RAM up to 3.5 GiB and the framebuffer right behind
# it, at 0xe0000000: a display adapter with 256 MiB of memory leaves QEMU no other place. The heap
# can get to that address, so the framebuffer must be mapped somewhere else, and the desktop must
# start.
boot framebuffer-behind-ram -m 3583M -vga none -device VGA,vgamem_mb=256
wait_for_shell &&
    run 'vm' &&
    run 'heaptest' &&
    run 'about'
stop_qemu

check "^Graphics: 1024x768, 32-bit, framebuffer at 0xe0000000"
check "^  fe800000-feafffff -> e0000000  4 KiB pages, read/write, uncached"
check "^heaptest: passed"
check "^CMOS clock, 1024x768 desktop with windows"
if seen "KERNEL PANIC"; then
    error "kernel panicked"
fi
[ "$boot_failed" -eq 0 ] || dump_log "twenty-eighth boot"

# Twenty-ninth boot: 'crash low' reads the physical address 0x100000, where the kernel is loaded.
# The kernel starts there before paging is on, but nothing may be mapped at that address any more.
boot low
wait_for_shell &&
    type_line 'crash low' &&
    wait_until "the panic screen" null_read_done
stop_qemu

check "KERNEL PANIC: Page fault (exception 14) \*\*\*"
check "^Address 0x00100000: page not present, read, kernel mode"
check "^System halted\. Thread: shell"
[ "$boot_failed" -eq 0 ] || dump_log "twenty-ninth boot"

# Thirtieth boot: the archive ends above the first 256 MiB of RAM, which are all that the kernel can
# read. It must say so, start without the files, and have all of that memory for itself. The archive
# is a small one with zeros after it, in a sparse file.
cp "$INITRD" "$WORK/huge.tar"
truncate -s 256M "$WORK/huge.tar"
boot huge -initrd "$WORK/huge.tar"
wait_for_shell &&
    run 'mem' &&
    run 'fstest files' &&
    run 'free'
stop_qemu

check "^Initial files: a boot module ends above 256 MiB, out of reach"
check "^Boot module:  0x00[0-9a-f]* - 0x10"
check "^fstest: 0 files"
check "Graphics: 1024x768, 32-bit"
reserved=$(free_row "$(free_output 1)" reserved)
if [ -n "$reserved" ] && [ "$reserved" = "$first_reserved" ]; then
    echo "ok    the archive takes no memory: $reserved KiB reserved, as without it"
else
    error "${reserved:-no} KiB reserved with a huge archive, ${first_reserved:-no} KiB without it"
fi
archive_start=$(tr -d '\r' < "$LOG" | sed -n 's/^Boot module:  0x\([0-9a-f]*\) - .*/\1/p')
[ "$boot_failed" -eq 0 ] || dump_log "thirtieth boot"

# Thirty-first boot: the same file as the second module. The first one must be unpacked.
boot huge-second -initrd "$INITRD,$WORK/huge.tar"
wait_for_shell &&
    run 'fstest files'
stop_qemu

check_files "$ROOT/initrd"
no_complaint
[ "$boot_failed" -eq 0 ] || dump_log "thirty-first boot"

# Thirty-second boot: the archive ends exactly at 256 MiB. The kernel can read it, but nothing is
# left there for its page tables. The panic must say what took the memory.
truncate -s $((0x10000000 - 0x${archive_start:-0})) "$WORK/huge.tar"
boot exact -initrd "$WORK/huge.tar"
wait_until "the panic screen" null_read_done
stop_qemu

check "KERNEL PANIC: No RAM left below 256 MiB for the kernel's page tables\. \*\*\*"
check "^Boot modules, such as the initial files, take 26[0-9]* KiB of it\."
[ "$boot_failed" -eq 0 ] || dump_log "thirty-second boot"
rm "$WORK/huge.tar"

# Thirty-third boot: 'crash code' writes to a function of the kernel's.
boot code
wait_for_shell &&
    type_line 'crash code' &&
    wait_until "the panic screen" null_read_done
stop_qemu

check "KERNEL PANIC: Page fault (exception 14) \*\*\*"
check "^Address 0xc01[0-9a-f]*: protection violation, write, kernel mode"
check "^System halted\. Thread: shell"
[ "$boot_failed" -eq 0 ] || dump_log "thirty-third boot"

# Thirty-fourth boot: 'crash call' makes a system call in the kernel. SYS_EXIT there would take a
# thread of the kernel's apart. This CPU, QEMU's usual one, has no SMAP, so 'crash program' before
# it only says that nobody noticed.
boot call
wait_for_shell &&
    run 'crash program' &&
    type_line 'crash call' &&
    wait_until "the panic screen" null_read_done
stop_qemu

check "^Read a program's memory, and nobody noticed: this CPU has no SMAP\."
check "KERNEL PANIC: The kernel made a system call \*\*\*"
check "^System halted\. Thread: shell"
[ "$boot_failed" -eq 0 ] || dump_log "thirty-fourth boot"

# Thirty-fifth boot: a CPU with SMEP and SMAP. The kernel must turn them on, and all that it copies
# from and to programs must still work. 'crash program' reads a program's memory in another way,
# which must end in the page-fault panic, and the panic must name the program's thread.
boot smap -cpu max
wait_for_shell &&
    run 'usertest' &&
    run 'threadtest 20' &&
    type_line 'crash program' &&
    wait_until "the panic screen" null_read_done
stop_qemu

check "^usertest: passed"
check "^threadtest: passed"
check "KERNEL PANIC: Page fault (exception 14) \*\*\*"
check "^Address 0x00500000: protection violation, read, kernel mode"
check "^System halted\. Thread: touched"
[ "$boot_failed" -eq 0 ] || dump_log "thirty-fifth boot"

# The boot with the bad disks, which ran beside the others.
wait "$BAD_DISKS_PID" || failed=1
BAD_DISKS_PID=
cat "$WORK/bad-disks.out"

[ "$failed" -eq 0 ] || exit 1
echo "All checks passed."
