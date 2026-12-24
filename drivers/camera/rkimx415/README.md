# rkimx415

Step 1 of a MIPI CSI camera on Windows: a KMDF driver for the Sony IMX415
module (`ACPI\RKCP0415`). It powers the module, reads the sensor id over I2C
and prints it. Nothing captures yet.

- Firmware: the camera option in setup must be on (off by default).
- Check: `camtest` (tools\camtest), as administrator. `camtest sweep` tries
  all pin polarities and says which one answers.
- Host test of the plain C parts: `make -C drivers/camera/test run`.

The sensor facts in `imx415.h` follow the Linux driver
`drivers/media/i2c/imx415.c` (GPL-2.0).
