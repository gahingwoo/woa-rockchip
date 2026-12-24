# The check before the first start

[简体中文](deploy-check.zh-CN.md)

`deploy-windows.cmd` ends with `precheck.cmd`. It reads the new Windows
without starting it and prints one line per finding:

    block   START-TYPE   sdstor   sdstor has Start=3 but must be 0 ...
    warn    ACPI-ID-TWICE   RKCP0D40   2 injected driver packages match ...

`block` means: do not restart, do what the line says, run it again. `warn`
does not stop anything. The same lines, in English and Chinese, are in
`W:\Windows\Logs\woa-precheck.txt`.

By hand, from the WinPE prompt:

    E:\woa-deploy\precheck.cmd W: S: RK3576

Exit code 0: restart. 2: blocked. 1: the check could not run.

## What it looks at

| Finding | What would happen |
|---|---|
| `BCD-TESTSIGNING`, `BCD-NO-LOADER`, `BCD-UNREADABLE` | 0xc0000428, or no Windows entry |
| `START-TYPE`, `SERVICE-MISSING`, `NOT-STAGED` | INACCESSIBLE_BOOT_DEVICE (0x7B) |
| `IMAGE-MISSING`, `WRONG-ARCH`, `NOT-ARM64-WINDOWS` | the loader stops |
| `IMPORT-MISSING`, `IMPORT-MODULE` | a driver built for a newer Windows does not load |
| `BUILD-TOO-OLD`, `BUILD-TOO-NEW` | the driver set is for another Windows build |
| `BOOTSTART-FILE-MISSING`, `ELAM-THIRD-PARTY` | a boot driver of somebody else |
| `ACPI-ID-TWICE` | two packages for one device |
| `BOOT-SET-NOT-STAGED` | a package of `boot-set.tsv` is not in this Windows |
| `STORNVME-ON-RK3588` | Windows can hang with an NVMe drive on the RK3588 |
| `PENDING-ACTIONS`, `VOLUME-DIRTY` | a long or repeated first start |

Which services must be boot-start, off, or of which build is in
`tools/woa-deploy/precheck-services.tsv`, one line each.

## If the first start still crashes

For the first starts the blue screen stays on the display with its stop code
and four parameters, a small dump goes to `C:\Windows\Minidump`, and Windows
does not go into automatic repair. After the first sign-in of an
administrator the normal settings come back
(`C:\Windows\Setup\Scripts\woa-firststart-done.cmd`).

## Tests

    tools/checks/run.sh precheck

builds `tools/woa-deploy/precheck/woa-precheck.c` and runs it against Windows
trees the test writes itself (hives, drivers, BCD). To add a rule, add a case
to `test_precheck.py` first.
