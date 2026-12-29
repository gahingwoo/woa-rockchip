/*
 * rk3588-gpu.asl - the Mali-G610 of the RK3588 for a firmware that does not
 * describe it. The driver package puts the compiled table into Windows as
 * System32\acpitabl.dat, on request only (install.cmd /online rk3588
 * /gputable); Windows loads that file at its start when test signing is on.
 *
 * Resources: edk2-rk3588 Silicon/Rockchip/RK3588/AcpiTables/Gpu.asl, from
 * mainline rk3588-base.dtsi gpu@fb000000 (2 MiB; GIC_SPI 92, 93, 94, plus 32).
 *
 * Power. A firmware without the device also leaves the GPU without power, and
 * an access to a register of a domain that is off is a fatal bus error. So
 * the table powers it, as RK3588Dxe/Gpu.c of edk2-rk3588 does, checked
 * against mainline Linux:
 *   drivers/pmdomain/rockchip/pm-domains.c  rk3588_pmu (pwr 0x14C, req 0x10C,
 *       idle 0x120, ack 0x118, repair status 0x290) and
 *       rk3588_pm_domains[RK3588_PD_GPU] (pwr, req, idle, ack BIT(0), repair
 *       status BIT(1)); rockchip_pd_power(), 10 ms for each wait
 *   drivers/clk/rockchip/clk-rk3588.c  CLKGATE_CON(66) bits 1, 4, 6, 7
 *       (CLK_GPU_SRC, CLK_GPU, CLK_GPU_COREGROUP, CLK_GPU_STACKS; 1 is off),
 *       CLKSEL_CON(158) (CLK_GPU_SRC: mux [7:5], 0 is GPLL; divider [4:0])
 *   PMU 0xFD8D8000, CRU 0xFD7C0000; the upper half of a register is the
 *   write mask of its lower half.
 *
 * It is done in _STA, the first time it is asked, and not in _INI or _PS0:
 * Windows runs _INI only after _STA has said that the device is there, and
 * _PS0 when it already is. Here the answer of _STA is the result. When a step
 * does not end in time the device is not there and nothing touches the GPU.
 *
 * After a hibernation the domain is off again and Windows does not ask _STA
 * first, so the installer refuses the table while hibernation is on. (_PS0
 * would need a _PS3 beside it, a power state the driver was never run with.)
 *
 * A GPU that can be used already (domain on, clocks on, bus not idle) is left
 * exactly as it is, its clock too.
 *
 * What the table cannot do:
 *   - Voltage. vdd_gpu_s0 comes from the PMIC, and only the firmware knows
 *     the board. Without it the domain does not come up in time.
 *   - The SCMI clock, a call into the secure firmware. When the table turns
 *     the GPU on it selects GPLL / 6 = 198 MHz in CLKSEL_CON(158) itself,
 *     below the lowest operating point of mainline (300 MHz at 675 mV), with
 *     the clock still off. maliwddm keeps the clock it finds as long as it
 *     can read no temperature, and goes higher when the firmware runs the
 *     temperature sensor (TSADC).
 *   - The hardware reset of a chip that is too hot. It needs a running
 *     TSADC, and with that maliwddm would go up to 750 MHz, on a supply
 *     nobody here has checked. So the table does not start the TSADC.
 *
 * The device hides when the firmware has its own GPU, \_SB.GPU0. The names
 * here are in no firmware of ours.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
DefinitionBlock ("rk3588-gpu.aml", "SSDT", 2, "GAHING", "RKGPU88", 1)
{
    External (\_SB, DeviceObj)
    External (\_SB.GPU0, DeviceObj)
    External (\_SB.GPU0._STA, IntObj)

    Scope (\_SB)
    {
        // Is there a GPU of the firmware? GPU0 with _STA bit 0, or without _STA.
        Method (RKFG, 0, Serialized)
        {
            If (CondRefOf (\_SB.GPU0._STA)) { Return (\_SB.GPU0._STA & 1) }
            If (CondRefOf (\_SB.GPU0)) { Return (1) }
            Return (0)
        }

        Device (RKG0)
        {
            Name (_HID, "RKCP7410")
            Name (_UID, 9)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0xFB000000, 0x200000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 124 }  // job
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 125 }  // MMU
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 126 }  // GPU
            })

            OperationRegion (PMUR, SystemMemory, 0xFD8D8000, 0x400)
            Field (PMUR, DWordAcc, NoLock, Preserve)
            {
                Offset (0x10C), PREQ, 32,
                Offset (0x118), PACK, 32,
                Offset (0x120), PIDL, 32,
                Offset (0x14C), PPWR, 32,
                Offset (0x290), PREP, 32
            }
            OperationRegion (CRUR, SystemMemory, 0xFD7C0000, 0xA00)
            Field (CRUR, DWordAcc, NoLock, Preserve)
            {
                Offset (0x578), CSEL, 32,   // CLKSEL_CON(158)
                Offset (0x908), CGAT, 32    // CLKGATE_CON(66)
            }

            Name (GUPS, 0)                  // 0 not asked yet, 1 on, 2 failed

            // Can its registers be used?
            Method (GUSE, 0, Serialized)
            {
                If ((PREP & 2) == 0) { Return (0) }
                If (CGAT & 0xD2) { Return (0) }
                If (PACK & 1) { Return (0) }
                If (PIDL & 1) { Return (0) }
                Return (1)
            }

            // 1 when the GPU is on and can be used, 0 when a step failed.
            Method (GPON, 0, Serialized)
            {
                If (GUSE ()) { Return (1) }

                // GPLL / 6, in the order of TF-A: divider, mux, PVTPLL off.
                CSEL = 0x001F0005
                CSEL = 0x00E00000
                CSEL = 0x40000000
                // The clocks run before the domain changes.
                CGAT = 0x00D20000

                If ((PREP & 2) == 0)
                {
                    PPWR = 0x00010000
                    Local0 = 100
                    While (((PREP & 2) == 0) && (Local0 > 0)) { Stall (100) Local0-- }
                    If ((PREP & 2) == 0) { Return (0) }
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
        }
    }
}
