# rktsadc: TSADC temperature sensor for ACPI thermal zones

KMDF driver for `ACPI\RKCP0E50`, one device per TSADC channel. It serves the
RK3576 and RK3588 boards. With it, a thermal zone gets its temperature from a
sensor driver and not from `_TMP`. The ACPI driver keeps one
`IOCTL_THERMAL_READ_TEMPERATURE` waiting with the zone's next trip points, and
rktsadc completes it when the temperature crosses one. Fans and, later,
passive cooling then react within one poll period. Microsoft Learn: "Thermal
management in Windows" (temperature sensor, implementation 1) and
"Device-Specific Method for Microsoft Thermal Extensions".

The driver never touches the TSADC. It evaluates the device's AML method
`RTMP`, which returns what the zone's `_TMP` returns. That keeps the code
table, the RK3576 trim and the "TSADC not running" case in one place,
`Thermal.asl`. When `RTMP` fails or returns something that is not a
temperature, the driver reports 100.0 C. That is the firmware's value for an
untrusted reading: below `_CRT`, but hot enough to run a fan.

It does nothing until the firmware publishes the devices. No released
firmware does yet; the change is below.

## Setting

DWORD in the device's hardware key
(`HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0E50\<n>\Device Parameters`),
read when the device starts:

| Value | Default | Meaning |
|---|---|---|
| `PollIntervalMs` | 1000 | How often the sensor is read while a request waits, 100 to 60000 ms. |

## Firmware

These changes go in `Thermal.asl` (edk2-rk3576 `Silicon/Rockchip/RK3576`,
edk2-rk3588 `Silicon/Rockchip/RK3588`), inside `Scope (\_SB)`. `TSDV` = 0
leaves the zones exactly as they are now.

```
// 1: the zones take their temperature from the rktsadc devices
// (ACPI\RKCP0E50); 0: from _TMP, as before.
Name (TSDV, 0)

Device (TSN0) {
  Name (_HID, "RKCP0E50")
  Name (_UID, 0)
  Method (_STA) {
    If (TSDV) { Return (0xF) }
    Return (0)
  }
  // RK3576: the same as TZ00._TMP
  Method (RTMP, 0, Serialized) {
    If (TSEN == 0) { Return (TBAD) }
    Return (TSCV (TSD0, TSB0))
  }
  // RK3588 instead: Method (RTMP, 0, NotSerialized) { Return (TSRD (0)) }
}
```

Add the following to each zone, with its own `TSNn`:

```
ThermalZone (TZ00) {
  // ... the existing _STR, _TZP, _CRT, _TMP ...
  Method (_DEP, 0, NotSerialized) {
    If (TSDV) { Return (Package () { \_SB.TSN0 }) }
    Return (Package () { })
  }
  Method (_DSM, 4, Serialized) {
    If (TSDV && (Arg0 == ToUUID ("14d399cd-7a27-4b18-8fb4-7cb7b9f4e500"))) {
      Switch (ToInteger (Arg2)) {
        Case (0) { Return (Buffer () { 0x05 }) }    // functions 0 and 2
        Case (2) { Return ("\\_SB.TSN0") }          // the zone's sensor
      }
    }
    Return (Buffer () { 0x00 })
  }
}
```

The RK3576 has `TSN0` to `TSN2` (TZ00 to TZ02). The RK3588 has `TSN0` to
`TSN6` (TZ00 to TZ06). Only set `TSDV` to 1 (a setup option, patched like
`TSEN`) once rktsadc is installed. A zone with `_DEP` on a device that has no
driver does not start, and then `_CRT` does nothing. The hardware TSHUT
still resets the chip.

## GPU temperature

wddm-mali reads `TSADC_DATA5` (RK3588) itself, read-only, after it has
checked the CRU (`drivers/maliwddm/adapter.c`, `TsadcMapIfRunning`). That stays the GPU
driver's source for DVFS and the WDDM temperature. rktsadc and wddm-mali only
read the data registers, so neither gets in the other's way.
