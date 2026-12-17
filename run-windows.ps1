# Boots Qwerty OS in QEMU for Windows (winget install SoftwareFreedomConservancy.QEMU).
# Build first in WSL: make
$qemu = "C:\Program Files\qemu\qemu-system-i386.exe"
$kernel = Join-Path $PSScriptRoot "build\kernel.elf"

if (-not (Test-Path $kernel)) {
    Write-Error "No $kernel yet - run 'make' in WSL first."
    exit 1
}

& $qemu -kernel $kernel -m 3G -rtc base=localtime -name "Qwerty OS"
