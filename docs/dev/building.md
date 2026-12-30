# Building and installing the drivers

English | [简体中文](building.zh-CN.md)

These are Windows ARM64 kernel drivers. They build with the WDK on Windows or
in CI, not on Linux.

## From CI

- [ci.yml](../../.github/workflows/ci.yml) builds `build/RockchipDrivers.sln`,
  `rk3xspi`, `gt9271`, `bcm4345bt` and `tools/pageverify` on every push with
  WDK 10.0.26100 and fails on any error. Its packages are not signed.
- [winpe.yml](../../.github/workflows/winpe.yml) builds the same drivers,
  test-signs them with a throwaway certificate, injects them into an ADK 22621
  WinPE and uploads the image. The signed packages are in its `woa-drivers\`
  folder. That is the set to install.

## Locally

An ARM64 Windows machine builds natively. Install Visual Studio 2022 with the
ARM64 build tools and Spectre-mitigated ARM64 libraries, and WDK 10.0.26100.

```cmd
msbuild build\RockchipDrivers.sln /p:Configuration=Release /p:Platform=ARM64
msbuild drivers\spi\rk3xspi\rk3xspi.vcxproj /p:Configuration=Release /p:Platform=ARM64
msbuild drivers\input\gt9271\gt9271.vcxproj /p:Configuration=Release /p:Platform=ARM64
msbuild drivers\bluetooth\bcm4345bt\bcm4345bt.vcxproj /p:Configuration=Release /p:Platform=ARM64
```

Packages land in `build\ARM64\Release\Output\<driver>\`. Sign them the way
`winpe.yml` does: `inf2cat /os:10_RS3_ARM64`, then `signtool sign` the `.cat`
and `.sys`.

## Installing

The board needs test signing: `bcdedit /set testsigning on`, then reboot. A
signature that does not chain to a trusted root is then accepted; an unsigned
driver still is not.

- New installation: `tools/woa-deploy/deploy-windows.cmd` injects the drivers.
  See [INSTALL.md](INSTALL.md).
- Existing installation, offline from WinPE: `tools/woa-deploy/add-drivers.cmd`.
- Existing installation, one driver, online: see [drivers](drivers.md).

## Headers without a WDK

The [wdk-headers](../../.github/workflows/wdk-headers.yml) workflow exports the
runner's `Include\10.0.26100.0\{km,shared}` tree as an artifact, the same
headers CI compiles against. Grep that instead of guessing at an identifier.

## Project settings that are not obvious

Each of these was a build failure first.

| Setting | Why |
|---|---|
| `MARMASM` with explicit `marmasm.props`/`.targets` imports | The ARM64 toolset has no masm build customization; `<MASM>` items are silently ignored. |
| `$(SPB_INC_PATH)\$(SPB_VERSION_MAJOR).$(SPB_VERSION_MINOR)` and `SpbCxStubs.lib` | `spbcx.h` is not in `km`, and there is no `spbcx.lib`. |
| `msgpioclxstub.lib` and `ksguid.lib` | There is no `gpioclx.lib`. |
| `NetAdapterDriver=true` and `NETADAPTER_VERSION_*` | This adds the NetCx include path and import library. Naming `netadaptercx.lib` does nothing. |
| `KMDF_VERSION_*` in the `Label="Configuration"` group | Declared after `Microsoft.Cpp.props` it is read too late: the build used KMDF 1.15 while stampinf wrote 1.33 into the INF. |
| `Inf2CatWindowsVersionList` starting at `10_RS3_ARM64` | The ARM64 default, `Server10_ARM64` (14393), is older than the 16299 these INFs need for DIRID 13. `10_GE_ARM64` (24H2) is left out because 24H2 cannot run on RK3576. |
| `FilesToPackage` | Without it the package holds only the INF and inf2cat fails with `22.9.1 ... .sys is missing`. |
| INF models decorated `NTARM64.10.0...16299` | DIRID 13 requires it; undecorated, InfVerif reports error 1199. |

`_KERNEL_MODE` is predefined by the WDK toolset. Defining it again is C4117,
which `/WX` turns into an error in every file.

## What a push runs

`ci.yml` runs on every push. `winpe.yml` runs on a push that changes
`drivers/**`, `build/**`, `tools/woa-debug/**`, `tools/woa-deploy/**`, the
driver table or the workflow itself.

On `main`, both put their result on the rolling `ci` pre-release:
`winpe.yml` the WinPE image, `ci.yml` the Rockchip Tools bundle as
`rockchip-tools-arm64.zip`. Both go through `.github/scripts/ci-release.sh`,
which uploads the new files first, keeps the other workflow's files and
their `SHA256SUMS.txt` lines, moves the tag, and only then removes the files
it replaced. It never deletes the release, so a failed step leaves the
previous build in place.

## Static analysis

`static-analysis.yml` runs on pull requests that touch the drivers and every
Monday, or by hand. It runs MSVC `/analyze` with the WDK's driver rules,
InfVerif, ApiValidator and CodeQL with Microsoft's Windows driver queries, in
about 6 minutes, and fails on a finding that
[baseline.tsv](../../.github/analysis/baseline.tsv) does not have.

- A real defect: fix it.
- Anything else: copy its line from the run's `static-analysis-*` artifact
  into `baseline.tsv` with a class (`annotation`, `noise` or `accepted`) and a
  reason.
- A new INF: add it to `infverif.tsv` with the modes it passes; the log names
  them.

## Making a release

1. Push a branch `rel-<version>` (`rel-0.9.0`). `drivers.yml`, `winpe.yml` and
   `ci.yml` build it, and
   [release.yml](../../.github/workflows/release.yml) puts the release files
   together from their results as `<version>-dryrun`. Nothing is published:
   the files are the artifact `release-files` of the run (3 days).
2. Merge it to `main` and push the tag `<version>`. The same workflows run for
   the tag, and `release.yml` makes a **draft** release with the files.
3. Add the notes to the draft, check it, publish it by hand.

`.github/scripts/make-release.sh` makes the files: the WinPE image, the driver
package and the tools, each a second time under its name from before 0.9.0
(`woa-rk3576-winpe-`, `rk3576-drivers-arm64-`, `rk3576-tools-arm64-`; Maskrom
Studio 0.3 looks for those), the RK3588 installer (`woa-rk3588-installer-`), and
`SHA256SUMS.txt` with all seven.

The GPU and NPU drivers come from the latest successful `main` builds of
wddm-mali and woa-rockchip-npu at the time `drivers.yml` runs. For a board
test of another GPU build, run it by hand with the input `gpu_branch`. The NPU tools
come from the commit in `NPU_REF` in `ci.yml`: set it to the driver's commit
before a release.

## Which board needs which driver

`tools/rk3576-drivers/drivers.tsv` is the list the package is built from.
`tools/rk3576-drivers/board-ids.tsv` lists the devices each board's firmware
publishes. `drivers.yml` runs `check_ids.py` on the finished package: every
device must have exactly one driver on its board's list, on every supported
Windows build. When the firmware publishes a new device, add its line.
