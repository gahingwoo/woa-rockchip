# Tests without Windows and without a board

```sh
tools/checks/run.sh
```

It needs bash, python3 and gcc, takes under a minute and prints a table. `tools/checks/run.sh inf` runs only the tests with "inf" in their name. The same script runs for every push and pull request.

| Test | What it catches |
| --- | --- |
| `inf.py` | an INF that names a section, file or text that is not there, a DriverVer Windows cannot rank, a board's device that no driver takes |
| `scripts.py` | `.cmd` files with Unix line ends, a `goto` without its label, a script that changes one of the two driver databases only |
| `isr.py` | a kernel routine that an interrupt routine may not call |
| `pagedcode.py` | in any driver: a routine that Windows calls at DISPATCH_LEVEL or above (interrupt, DPC, timer, completion, an audio event handler, `GetPosition`), that runs with a spin lock held, or that runs when the device returns to D0, in a paged section |
| `tools/status-table.py --check` | a status page that differs from `docs/dev/status.toml`, a board that "works" without getting the driver |
| `cxstruct.py` | a structure for WiFiCx without zeros behind it, which Windows 11 26100 reads too far |
| `drivers/input/test` | a touch driver that loses the lift of a finger, or breaks a Windows rule for touch reports, when the I2C bus, an interrupt or a report fails |
| `real-image.ps1` | drivers that do not get into a real Windows image; nightly, `image-tests.yml` |

**A line "known: ..."** is a fault that is known and does not fail the run; `known.txt` says who fixes it. Take the line out when the fix is in.

**A new driver** needs nothing here: its INF and sources are found by themselves. A new device needs a line in `tools/rk3576-drivers/board-ids.tsv`.
