# STM32 Flasher

A CardputerZero app that flashes firmware onto an STM32 (or compatible chip) over USB DFU, using files from the SD card.

1. Open **STM32 Flasher** from the launcher.
2. Pick the location (SD card), then browse to a firmware file: `.bin`, `.hex` or `.dfu`.
3. For a `.bin`, confirm the flash address (default `0x08000000`). `.hex` and `.dfu` files carry their own addresses.
4. Put the board in DFU mode: hold **BOOT0** high, then tap **RESET** or plug in USB.
5. The app spots the DFU device and runs `dfu-util` for you, showing its output.

Keys: `UP/DOWN` move, `ENTER` open/confirm, `ESC` back/exit, hold `ESC` to cancel a running flash.
On the address screen type hex digits (`0-9 A-F`), `BACKSPACE` deletes, `UP/DOWN` cycle common presets.

The flasher output is also saved to `/tmp/stm32-flasher.log`.

## Supported chips

Anything that shows up as a USB DFU device with one of these IDs: ST `0483:df11` (STM32 parts with the ROM USB bootloader, such as F0/F2/F3/F4/F7/H7/L0/L4/G0/G4),
Artery `2e3c:df11`, GigaDevice `28e9:0189`, Geehy `314b:0106`.
Parts without USB in the ROM bootloader (for example most F103 chips) need SWD or UART instead.

## HEX files

`dfu-util` cannot read Intel HEX, so the app converts the file to a raw binary first (gaps filled with `0xFF`) and flashes it at the lowest address in the file.

## dfu-util and USB permission

The app looks for `dfu-util` in: the bundled copy (`/usr/share/stm32-flasher/bin/dfu-util`), `/usr/local/bin`, `/usr/bin`, `~/.local/bin`, then `$PATH`.
If it is missing the app offers to install it with `sudo -n apt-get install -y dfu-util` (needs internet and passwordless sudo, or run the app as root).
To bundle it, add the aarch64 file as `vendor/dfu-util` before building.

Talking to a DFU device normally needs USB permission. The `.deb` installs this udev rule for you (`/etc/udev/rules.d/50-stm32-dfu.rules`), so no root is needed. If you built the app another way, either let it retry as root when it asks (`S`), or add the rule yourself:

    # /etc/udev/rules.d/50-stm32-dfu.rules
    SUBSYSTEM=="usb", ATTRS{idVendor}=="0483", ATTRS{idProduct}=="df11", MODE="0666"

## Build

Built from the CardputerZero Template (LVGL + CMake): `cmake --workflow --preset cp0-cross-package`, then copy the `.deb` from `dist/` to the device.

## Install

Download the latest `.deb` from the [Releases page](https://github.com/TheBeserkerBob/CPZ-STM32-Flasher/releases), copy it to your CardputerZero (for example with `scp`), then:

    sudo apt install ./STM32-Flasher_*_arm64.deb
    sudo apt install -y dfu-util

Restart the launcher and open **STM32 Flasher**.
