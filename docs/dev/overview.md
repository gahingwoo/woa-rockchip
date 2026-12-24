# Overview

The map of this repository; each driver in detail is in
[architecture](architecture.md).

```
 firmware (edk2-rk3576, edk2-rk3588, quartz64_uefi)
   sets up clocks, power and pins once, and describes each device in ACPI
        |
        |  ACPI\RKCP3001, RKCP9271, ...
        v
 Windows looks for an INF with that ID
        |
        v
 drivers/<class>/<name>     one folder, one .inf, one .sys
        |
        +-- bus drivers: GPIO, I2C, SPI, DMA    used by the others
        +-- storage, network, sound, input, video
 the picture comes from wddm-mali, the NPU from woa-rockchip-npu
```

Windows has no driver for this chip's clocks, power and pins. So when a
device stays silent, the cause is as often in the firmware as in the driver.

| Folder | What it is |
| --- | --- |
| `drivers` | the drivers, by class; `drivers/include` has what they share |
| `build` | the Visual Studio solution |
| `tools/rk3576-drivers` | the driver package: which board gets what, and `install.cmd` |
| `tools/woa-deploy` | the scripts that install Windows from a WinPE stick |
| `tools/checks` | the quick tests, on Linux |
| `tools/rockchip-tools`, `tools/rk-monitor` | the user tools and their installer |

## From a change to a board

1. `drivers.yml` builds and test-signs every driver here, adds the GPU and
   NPU drivers of the other two repositories, and makes one zip.
2. `check_ids.py` compares it with `board-ids.tsv`: each device of each board
   must have exactly one driver.
3. `install.cmd` installs the board's list. `winpe.yml` puts the same drivers
   on the WinPE stick; Maskrom Studio takes the zip.

## Where to start reading

`drivers/input/ft5x06`, a touch screen in two source files: it finds its I2C
bus in ACPI, waits for the interrupt, reads the fingers and tells Windows.
For logic that is tested on Linux, `drivers/adc/rk3xsaradc` with its `test`
folder. Finding out why a driver does not start:
[debugging](debugging.md).
