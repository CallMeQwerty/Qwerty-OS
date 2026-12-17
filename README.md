# Qwerty OS

A small 32-bit x86 operating system written from scratch in C and NASM. It boots
through Multiboot into a 1024x768 desktop with a mouse, windows, a taskbar and a
terminal running its own shell.

## Quick start

On Ubuntu or WSL:

```sh
sudo apt install build-essential nasm qemu-system-x86
make          # build/kernel.elf
make run      # boot it in QEMU
make test     # headless smoke test over the serial port
```

On Windows with [QEMU for Windows](https://www.qemu.org/download/#windows), build in WSL
and run `.\run-windows.ps1`.

## License

[MIT](LICENSE)
