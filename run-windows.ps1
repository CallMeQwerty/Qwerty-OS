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
# it is made only if there is none, and Move refuses to replace a file. It starts with a line
# that asks the kernel to format it, which the kernel does with no other disk. An image that is
# zeros from start to end, as they were before there was that line, gets it too. The same rules
# are in tools/make-disk.sh.
$ErrorActionPreference = "Stop"                 # a disk not made in full must not be used
$mark = [Text.Encoding]::ASCII.GetBytes("QWERTY OS NEW DISK: FORMAT ME AS FAT32`n")
$disk = Join-Path $PSScriptRoot "disk.img"
if (-not (Test-Path -LiteralPath $disk)) {
    $file = [IO.File]::Create("$disk.new")
    try { $file.SetLength(512MB); $file.Write($mark, 0, $mark.Length) } finally { $file.Close() }
    [IO.File]::Move("$disk.new", $disk)
}

function Test-Blank($file) {
    $part = New-Object byte[] 512               # the first sector, then all in larger pieces
    while (($n = $file.Read($part, 0, $part.Length)) -gt 0) {
        if ([Text.Encoding]::ASCII.GetString($part, 0, $n).TrimStart([char]0)) { return $false }
        if ($part.Length -eq 512) { $part = New-Object byte[] 4MB }
    }
    return $file.Length -ge 512
}

# QEMU for Windows does not lock the image, and two machines on one disk destroy its contents.
try { $file = [IO.File]::Open($disk, "Open", "ReadWrite", "None") }
catch { Write-Error "Cannot open $disk. Is Qwerty OS already running? $($_.Exception.Message)" }
try { if (Test-Blank $file) { $file.Position = 0; $file.Write($mark, 0, $mark.Length) } }
finally { $file.Close() }
$drive = "file=" + $disk.Replace(",", ",,") + ",format=raw,if=ide,index=0,media=disk"

# QEMU cuts the path of -initrd at a space or a comma, so it gets one without the folder's name.
Push-Location -LiteralPath $PSScriptRoot
try {
    & $qemu -kernel $kernel -initrd build\initrd.tar -m 3G -rtc base=localtime -name "Qwerty OS" `
        -drive $drive
} finally {
    Pop-Location
}
