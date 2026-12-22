# Boots Qwerty OS in QEMU for Windows (winget install SoftwareFreedomConservancy.QEMU).
# Build first in WSL: make
$qemu = "C:\Program Files\qemu\qemu-system-i386.exe"
$kernel = Join-Path $PSScriptRoot "build\kernel.elf"
$initrd = Join-Path $PSScriptRoot "build\initrd.tar"

if (-not (Test-Path -LiteralPath $kernel) -or -not (Test-Path -LiteralPath $initrd)) {
    Write-Error "No $kernel or $initrd yet - run 'make' in WSL first."
    exit 1
}

# QEMU cuts the path of -initrd at a space or a comma, so it gets one without the folder's name.
Push-Location -LiteralPath $PSScriptRoot
try {
    & $qemu -kernel $kernel -initrd build\initrd.tar -m 3G -rtc base=localtime -name "Qwerty OS"
} finally {
    Pop-Location
}
