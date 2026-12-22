# Boots Qwerty OS in QEMU for Windows (winget install SoftwareFreedomConservancy.QEMU).
# Build first in WSL: make
$qemu = "C:\Program Files\qemu\qemu-system-i386.exe"
$kernel = Join-Path $PSScriptRoot "build\kernel.elf"
$initrd = Join-Path $PSScriptRoot "build\initrd.tar"

if (-not (Test-Path -LiteralPath $kernel) -or -not (Test-Path -LiteralPath $initrd)) {
    Write-Error "No $kernel or $initrd yet - run 'make' in WSL first."
    exit 1
}

# The hard disk, the same file that 'make run' uses. It keeps the files stored in Qwerty OS:
# it is made only if there is none, and Move refuses to replace a file. A new one starts with a
# line that asks the kernel to format it, which the kernel does with no other disk. One that
# exists never gets that line, whatever is in it. The same rules are in tools/make-disk.sh.
$ErrorActionPreference = "Stop"                 # a disk not made in full must not be used
$mark = [Text.Encoding]::ASCII.GetBytes("QWERTY OS NEW DISK: FORMAT ME AS FAT32`n")
$disk = Join-Path $PSScriptRoot "disk.img"
if (-not (Test-Path -LiteralPath $disk)) {
    $file = [IO.File]::Create("$disk.new")
    try { $file.SetLength(512MB); $file.Write($mark, 0, $mark.Length) } finally { $file.Close() }
    [IO.File]::Move("$disk.new", $disk)
}
# QEMU for Windows does not lock the image, and two machines on one disk destroy its contents.
try { [IO.File]::Open($disk, "Open", "ReadWrite", "None").Close() }
catch { Write-Error "Cannot open $disk. Is Qwerty OS already running? $($_.Exception.Message)" }
$drive = "file=" + $disk.Replace(",", ",,") + ",format=raw,if=ide,index=0,media=disk"

# QEMU cuts the path of -initrd at a space or a comma, so it gets one without the folder's name.
Push-Location -LiteralPath $PSScriptRoot
try {
    & $qemu -kernel $kernel -initrd build\initrd.tar -m 3G -rtc base=localtime -name "Qwerty OS" `
        -drive $drive
} finally {
    Pop-Location
}
