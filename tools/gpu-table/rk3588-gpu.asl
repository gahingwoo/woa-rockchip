/*
 * The Mali-G610 of the RK3588 for a firmware that neither describes nor powers it.
 * Windows loads it as System32\acpitabl.dat when test signing is on.
 *
 * Proven on a TaishanPi 4M (Windows 11 build 26300) with the firmware's GPU option off.
 *
 * Resources: rk3588-base.dtsi gpu@fb000000 (2 MiB; GIC_SPI 92, 93, 94, plus 32).
 * Power and clocks, checked against mainline Linux and TF-A:
 *   pm-domains.c   rk3588_pmu and RK3588_PD_GPU: pwr 0x14C bit 0, req 0x10C bit 0,
 *                  ack 0x118 bit 0, idle 0x120 bit 0, repair status 0x290 bit 1 (1 = on)
 *   clk-rk3588.c   CLKGATE_CON(66) bits 1, 4, 6, 7 (1 = gated); CLKSEL_CON(158):
 *                  mux [7:5] (0 GPLL), divider [4:0]
 *   TF-A rk3588_clk.c  CLKSEL_CON(158) bit 14 (PVTPLL), order divider, mux, bit 14
 * PMU 0xFD8D8000, CRU 0xFD7C0000; the upper half of a register is the write mask.
 *
 * The reset value of CLKSEL_CON(158) is SPLL / 1, too fast for a rail nobody here can
 * check, so the clock is GPLL / 4 = 297 MHz before the domain goes on. A GPU that can
 * be used already is left as it is, its clock too.
 *
 * Not here: the voltage (PMIC), the TSADC and its over-temperature reset.
 * After a hibernation the domain is off and Windows does not ask _STA first:
 * hibernation and fast startup must be off.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
DefinitionBlock ("t3588.aml", "SSDT", 2, "GAHING", "RKGPU88", 1)
{
  External (\_SB, DeviceObj)
  External (\_SB.GPU0, DeviceObj)
  External (\_SB.GPU0._STA, IntObj)
  Scope (\_SB)
  {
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

      OperationRegion (RKPM, SystemMemory, 0xFD8D8000, 0x400)
      Field (RKPM, DWordAcc, NoLock, Preserve) {
        Offset (0x10C), PREQ, 32,
        Offset (0x118), PACK, 32,
        Offset (0x120), PIDL, 32,
        Offset (0x14C), PPWR, 32,
        Offset (0x290), PREP, 32
      }
      OperationRegion (RKCR, SystemMemory, 0xFD7C0000, 0xA00)
      Field (RKCR, DWordAcc, NoLock, Preserve) {
        Offset (0x578), CSEL, 32,
        Offset (0x908), CGAT, 32
      }

      Name (GUPS, 0)                            // 0 not tried yet, 1 on, 2 failed

      // Has the firmware a GPU that is present? _STA first: ours describes it and
      // hides it when it is not to be used.
      Method (RKFG, 0, Serialized) {
        If (CondRefOf (\_SB.GPU0._STA)) { Return (\_SB.GPU0._STA & 1) }
        If (CondRefOf (\_SB.GPU0)) { Return (1) }
        Return (0)
      }

      // Can its registers be used?
      Method (GUSE, 0, Serialized) {
        If ((PREP & 2) == 0) { Return (0) }
        If (CGAT & 0xD2) { Return (0) }
        If (PACK & 1) { Return (0) }
        If (PIDL & 1) { Return (0) }
        Return (1)
      }

      // The steps; 0 when one did not end in time (10 ms each, as mainline).
      Method (GSTP, 0, Serialized) {
        CGAT = 0x00D200D2                       // clocks off while the source changes
        CSEL = 0x001F0003                       // GPLL / 4
        CSEL = 0x00E00000
        CSEL = 0x40000000
        CGAT = 0x00D20000
        If ((PREP & 2) == 0) {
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
        Return (GUSE ())
      }

      Method (GPON, 0, Serialized) {
        If (GUSE ()) { Return (1) }
        If (GSTP ()) { Return (1) }
        PREQ = 0x00010001                       // failed: closed again
        PPWR = 0x00010001
        Return (0)
      }

      Method (_STA, 0, Serialized) {
        If (RKFG ()) { Return (0) }
        If (GUPS == 0) {
          If (GPON ()) { GUPS = 1 } Else { GUPS = 2 }
        }
        If (GUPS == 1) { Return (0xF) }
        Return (0)
      }
    }
  }
}
