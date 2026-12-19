# rtkbtusb: RTL8852B Bluetooth patch loader

Bluetooth on the JLCLab (LCKFB) TaishanPi 4M comes from the RTL8852BE
combo card (USB `VID_0BDA&PID_B85B`). Windows' own BthUsb drives it.
Without the Realtek patch the radio runs its ROM firmware. `rtkbtusb.sys`
is a lower filter below BthUsb. When the radio starts, it loads the patch
the way Linux's btrtl does.

## Install

As administrator, with a network connection:

    powershell -ExecutionPolicy Bypass -File install-firmware.ps1
    pnputil /add-driver rtkbtusb\rtkbtusb.inf /install

Then restart, or disable and enable the Bluetooth radio in Device Manager.

`install-firmware.ps1` downloads `rtl8852bu_fw.bin` and the config from a
pinned linux-firmware commit, checks their SHA-256, and puts them in
`System32\drivers\rtl_bt` with Realtek's licence. This repository does not
carry the files.

## Check

    rtkbtprobe.exe

`rtkbtprobe.exe` prints the LMP subversion. 0x8852 means the ROM firmware
is running. Any other value means the patch is loaded. The filter also
writes what it did under the radio's `Device Parameters` key:

| Value | Meaning |
|---|---|
| `FwLoaded` | 1 when the radio runs the patch |
| `LastStep` | how far the last start got (11 = patched, 4 = already patched) |
| `LastStatus` | NTSTATUS of the last attempt |
| `LmpSubverBefore`, `LmpSubverAfter` | LMP subversion before and after |
| `RomVersion`, `KeyId`, `FwBytes` | what the patch was picked by, and its size |

If anything fails, the radio still starts, on its ROM firmware. Set
`Enable` to 0 to leave the radio alone.
