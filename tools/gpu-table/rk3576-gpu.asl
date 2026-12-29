/*
 * rk3576-gpu.asl - the display controller and the Mali-G52 of the RK3576 for
 * a firmware that does not describe them. The driver package puts the
 * compiled table into Windows as System32\acpitabl.dat, on request only
 * (install.cmd /online rk3576 /gputable); Windows loads that file at its
 * start when test signing is on. Each chip has a source for each part here,
 * <chip>-gpu.asl, -video.asl and -npu.asl, and build_tables.py puts them
 * together; a chip without any is refused by the installer.
 *
 * Rules for every table (gputable.ps1 and test_tables.py rely on them):
 *   - _UID 9 for each device, the hardware IDs of our firmware;
 *   - names of its own, RKxx, and a device hides when the firmware has the
 *     same block: GPU0 and DSP0 here;
 *   - no register of a block is touched before its power domain is known to
 *     be on: an access to one that is off is a fatal bus error. A block that
 *     can be used already is left as it is;
 *   - every wait ends, and a step that failed hides the device.
 *
 * The power is turned on in _STA, the first time it is asked, and not in _INI
 * or _PS0: Windows runs _INI only after _STA has said that the device is
 * there, and _PS0 when it already is. Here the answer of _STA is the result.
 * After a hibernation the domain is off again and Windows does not ask _STA
 * first, so the installer refuses the table while hibernation is on.
 *
 * What a table cannot do: set a voltage (vdd_gpu_s0 comes from the PMIC, and
 * only the firmware knows the board), and call the SCMI clocks.
 *
 * Resources: edk2-rk3576 Silicon/Rockchip/RK3576/AcpiTables/Display.asl and
 * Gpu.asl, from mainline rk3576.dtsi vop@27d00000 and gpu@27800000 (GIC_SPI
 * 347, 348, 349, plus 32). Windows needs both, and the display before the GPU
 * (Display.asl says why).
 *
 * Power: RK3576Dxe/Gpu.c of edk2-rk3576, checked against mainline Linux:
 *   drivers/pmdomain/rockchip/pm-domains.c  rk3576_pmu (pwr 0x210, status
 *       0x230, req 0x110, idle 0x128, ack 0x120, repair status 0x570, clock
 *       ungate 0x140) and rk3576_pm_domains[RK3576_PD_GPU] (pwr offset 4
 *       BIT(9), repair status BIT(25), req, idle, ack, ungate BIT(0))
 *   drivers/clk/rockchip/clk-rk3576.c  CLKGATE_CON(69) bits 1, 3, 8
 *       (CLK_GPU_SRC_PRE, CLK_GPU, PCLK_GPU_ROOT; 1 is off), CLKSEL_CON(165)
 *       (mux [7:5], 0 is GPLL; divider [4:0])
 *   PMU 0x27380000, CRU 0x27200000.
 * The order matters: the clock is selected first (198 MHz, the rate mainline
 * assigns; the reset value takes another PLL), then all three clocks and the
 * PMU's own ungate bit are on while the domain comes up and its bus leaves
 * idle. Without PCLK_GPU_ROOT or the supply the bus never answers.
 *
 * maliwddm sets its own clock on this SoC, up to 600 MHz, where mainline's
 * operating points ask for the lowest voltage.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
DefinitionBlock ("rk3576-gpu.aml", "SSDT", 2, "GAHING", "RKGPU76", 1)
{
    External (\_SB, DeviceObj)
    External (\_SB.GPU0, DeviceObj)
    External (\_SB.GPU0._STA, IntObj)
    External (\_SB.DSP0, DeviceObj)
    External (\_SB.DSP0._STA, IntObj)

    Scope (\_SB)
    {
        // Is there a GPU of the firmware? GPU0 with _STA bit 0, or without _STA.
        Method (RKFG, 0, Serialized)
        {
            If (CondRefOf (\_SB.GPU0._STA)) { Return (\_SB.GPU0._STA & 1) }
            If (CondRefOf (\_SB.GPU0)) { Return (1) }
            Return (0)
        }
        // And a display controller?
        Method (RKFD, 0, Serialized)
        {
            If (CondRefOf (\_SB.DSP0._STA)) { Return (\_SB.DSP0._STA & 1) }
            If (CondRefOf (\_SB.DSP0)) { Return (1) }
            Return (0)
        }

        Device (RKD0)
        {
            Name (_HID, "RKCP7403")
            Name (_UID, 9)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0x27D00000, 0x3000)   // VOP
                Memory32Fixed (ReadWrite, 0x27D05000, 0x1000)   // gamma table
            })
            Method (_STA, 0, Serialized)
            {
                If (\_SB.RKFD ()) { Return (0) }
                Return (\_SB.RKG0._STA ())
            }
        }

        Device (RKG0)
        {
            Name (_HID, "RKCP7402")
            Name (_UID, 9)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0x27800000, 0x20000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 379 }  // job
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 380 }  // MMU
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 381 }  // GPU
            })

            OperationRegion (PMUR, SystemMemory, 0x27380000, 0x600)
            Field (PMUR, DWordAcc, NoLock, Preserve)
            {
                Offset (0x110), PREQ, 32,
                Offset (0x120), PACK, 32,
                Offset (0x128), PIDL, 32,
                Offset (0x140), PUNG, 32,
                Offset (0x214), PPWR, 32,
                Offset (0x230), PSTS, 32,
                Offset (0x570), PREP, 32
            }
            OperationRegion (CRUR, SystemMemory, 0x27200000, 0xA00)
            Field (CRUR, DWordAcc, NoLock, Preserve)
            {
                Offset (0x594), CSEL, 32,   // CLKSEL_CON(165)
                Offset (0x914), CGAT, 32    // CLKGATE_CON(69)
            }

            Name (GUPS, 0)                  // 0 not asked yet, 1 on, 2 failed

            // Is the domain on? Status: 1 is off. Repair: 1 is done.
            Method (GDOM, 0, Serialized)
            {
                If (PSTS & 0x02000000) { Return (0) }
                If ((PREP & 0x02000000) == 0) { Return (0) }
                Return (1)
            }

            // Can its registers be used?
            Method (GUSE, 0, Serialized)
            {
                If (GDOM () == 0) { Return (0) }
                If (CGAT & 0x010A) { Return (0) }
                If (PACK & 1) { Return (0) }
                If (PIDL & 1) { Return (0) }
                Return (1)
            }

            // The domain on and its bus out of idle. 0 when a step failed.
            Method (GDON, 0, Serialized)
            {
                If (GDOM () == 0)
                {
                    PPWR = 0x02000000
                    Local0 = 100
                    While ((GDOM () == 0) && (Local0 > 0)) { Stall (100) Local0-- }
                    If (GDOM () == 0) { Return (0) }
                }

                PREQ = 0x00010000
                Local0 = 100
                While ((PACK & 1) && (Local0 > 0)) { Stall (100) Local0-- }
                If (PACK & 1) { Return (0) }
                Local0 = 100
                While ((PIDL & 1) && (Local0 > 0)) { Stall (100) Local0-- }
                If (PIDL & 1) { Return (0) }
                Return (1)
            }

            // 1 when the GPU is on and can be used, 0 when a step failed.
            Method (GPON, 0, Serialized)
            {
                If (GUSE ()) { Return (1) }
                CSEL = 0x00FF0005
                CGAT = 0x010A0000
                PUNG = 0x00010001
                Local1 = GDON ()
                PUNG = 0x00010000
                Return (Local1)
            }

            Method (_STA, 0, Serialized)
            {
                If (\_SB.RKFG ()) { Return (0) }
                If (GUPS == 0)
                {
                    If (GPON ()) { GUPS = 1 } Else { GUPS = 2 }
                }
                If (GUPS == 1) { Return (0xF) }
                Return (0)
            }

            // maliwddm asks for the monitor's EDID here. All zeros: not known.
            Method (EDID, 0, Serialized) { Return (Buffer (512) {}) }
        }
    }
}
