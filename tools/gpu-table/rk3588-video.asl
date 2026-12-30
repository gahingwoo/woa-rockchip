// The video decoders of the RK3588 (RKCP0381, RKCP0981) for a firmware that neither
// describes nor powers them. Bodies from edk2-rk3588 Vdec.asl, power up as its Vdec.c.
// Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
// SPDX-License-Identifier: BSD-2-Clause-Patent
DefinitionBlock ("t3588v.aml", "SSDT", 2, "GAHING", "RKVDC88", 1)
{
  External (\_SB, DeviceObj)
  External (\_SB.VDEC, DeviceObj)
  External (\_SB.AV1D, DeviceObj)
  Scope (\_SB)
  {
    Device (RKV0) {
      Name (_HID, "RKCP0381")
      Name (_UID, 9)
      Name (_CCA, 0)

      // PMU_REQ (0x10C), ACK (0x118), IDLE (0x120), 0xFD8D8000 + 0x10C.
      OperationRegion (PMUI, SystemMemory, 0xFD8D810C, 0x18)
      Field (PMUI, DWordAcc, NoLock, WriteAsZeros) {
        PREQ, 32,
        Offset (0x0C),
        PACK, 32,
        Offset (0x14),
        PIDL, 32
      }
      // PMU_PWR_STATUS, 0xFD8D8000 + 0x180.  Read only.
      OperationRegion (PMUS, SystemMemory, 0xFD8D8180, 0x4)
      Field (PMUS, DWordAcc, NoLock, Preserve) {
        PSTA, 32
      }
      // PMU_REPAIR_STATUS, 0xFD8D8000 + 0x290.  Read only.
      OperationRegion (PMUR, SystemMemory, 0xFD8D8290, 0x4)
      Field (PMUR, DWordAcc, NoLock, Preserve) {
        PREP, 32
      }
      // CRU_CLKGATE_CON40..44, 0xFD7C0000 + 0x800 + 40 * 4.  Read only.
      OperationRegion (CRUG, SystemMemory, 0xFD7C08A0, 0x14)
      Field (CRUG, DWordAcc, NoLock, Preserve) {
        GT40, 32,
        GT41, 32,
        Offset (0x10),
        GT44, 32
      }
      Field (CRUG, DWordAcc, NoLock, WriteAsZeros) {
        GW40, 32,
        GW41, 32,
        Offset (0x10),
        GW44, 32
      }
      // CRU_SOFTRST_CON40..41, 0xFD7C0000 + 0xA00 + 40 * 4.  Masked writes.
      OperationRegion (CRUR, SystemMemory, 0xFD7C0AA0, 0x8)
      Field (CRUR, DWordAcc, NoLock, WriteAsZeros) {
        SR40, 32,
        SR41, 32
      }

      // Core Arg0 powered and clocked: 1, else 0.
      Method (CORE, 1, Serialized) {
        If (((PSTA & 0x4) != 0) || ((PREP & 0x200) == 0) || ((GT44 & 0x27) != 0)) {
          Return (0)
        }
        If (Arg0 == 0) {
          If (((PREP & 0x80) != 0) && ((GT40 & 0x3FF) == 0)) {
            Return (1)
          }
        }
        If (Arg0 == 1) {
          If (((PREP & 0x100) != 0) && ((GT41 & 0x1FF) == 0)) {
            Return (1)
          }
        }
        Return (0)
      }

      // Wait until (PACK & Arg0) and (PIDL & Arg0) both equal Arg1: 1, or
      // 0 after 1000 * 10 us.
      Method (WIDL, 2, Serialized) {
        Local0 = 0
        While (Local0 < 1000) {
          If (((PACK & Arg0) == Arg1) && ((PIDL & Arg0) == Arg1)) {
            Return (1)
          }
          Stall (10)
          Local0++
        }
        Return (0)
      }

      // Reset core Arg0: the bus idle bit and the reset bits of the core.
      Method (CRST, 1, Serialized) {
        If (Arg0 == 0) {
          Local0 = 0x40         // PD_RKVDEC0 idle bit 6
          Local1 = 0x3F8        // SOFTRST_CON40 bits 3-9
        } ElseIf (Arg0 == 1) {
          Local0 = 0x80         // PD_RKVDEC1 idle bit 7
          Local1 = 0x1FC        // SOFTRST_CON41 bits 2-8
        } Else {
          Return (1)
        }

        PREQ = (Local0 << 16) | Local0
        If (WIDL (Local0, Local0) == 0) {
          PREQ = Local0 << 16
          Return (2)
        }

        If (Arg0 == 0) {
          SR40 = (Local1 << 16) | Local1
          Stall (10)
          SR40 = Local1 << 16
        } Else {
          SR41 = (Local1 << 16) | Local1
          Stall (10)
          SR41 = Local1 << 16
        }

        PREQ = Local0 << 16
        WIDL (Local0, 0)
        Return (0)
      }


      // ---- power up, once, when _STA is first asked ----
      // PMU_PWR 0x14C, MEM_PWR 0x1A0, CHAIN_STATUS 0x1F0, MEM_STATUS 0x1F8
      OperationRegion (PMUW, SystemMemory, 0xFD8D814C, 0xB0)
      Field (PMUW, DWordAcc, NoLock, WriteAsZeros) {
        PPWR, 32,
        Offset (0x54), PMPW, 32,
        Offset (0xA4), PCHN, 32,
        Offset (0xAC), PMST, 32
      }
      OperationRegion (CRUW, SystemMemory, 0xFD7C0910, 0x4)          // CLKGATE_CON(68)
      Field (CRUW, DWordAcc, NoLock, WriteAsZeros) { GT68, 32 }
      // The clock selectors, read only: CLKSEL_CON(89) to (94), (163); the audio PLL
      OperationRegion (CRUS, SystemMemory, 0xFD7C0464, 0x18)
      Field (CRUS, DWordAcc, NoLock, Preserve) {
        SL89, 32, SL90, 32, SL91, 32, Offset (0x10), SL93, 32, SL94, 32
      }
      OperationRegion (CRUT, SystemMemory, 0xFD7C058C, 0x4)
      Field (CRUT, DWordAcc, NoLock, Preserve) { S163, 32 }
      Name (VUPS, 0)                    // 0 not tried yet, 1 tried

      // The rates are the reset values, which are mainline's assigned ones: aclk AUPLL / 1
      // (786 MHz; mainline 800), core and cabac GPLL / 2 (594; 600), hevc cabac 1000 MHz
      // (1000), av1 GPLL / 3 (396; 400). With anything else this table does not start.
      Method (VCLK, 0, Serialized) {
        If ((SL89 & 0x1FC) != 0x100) { Return (0) }
        If ((SL90 & 0x1FFF) != 0x1801) { Return (0) }
        If ((SL91 & 0x3F) != 0x1) { Return (0) }
        If ((SL93 & 0x7FFC) != 0x300) { Return (0) }
        If ((SL94 & 0x1FFF) != 0xE0) { Return (0) }
        If ((S163 & 0x1FF) != 0x2) { Return (0) }
        Return (1)
      }

      // Does the firmware describe a decoder? Then hands off, present or not: its _STA
      // reads the live power state, so it would appear as soon as this table powered it.
      Method (RKFV, 0, Serialized) {
        If (CondRefOf (\_SB.VDEC)) { Return (1) }
        If (CondRefOf (\_SB.AV1D)) { Return (1) }
        Return (0)
      }
      // Wait up to 10 ms until status Arg0 under mask Arg1 is Arg2: 1, else 0.
      Method (PWT, 3, Serialized) {
        Local0 = 100
        While (Local0 > 0) {
          If (Arg0 == 0) { Local1 = PACK }
          If (Arg0 == 1) { Local1 = PIDL }
          If (Arg0 == 2) { Local1 = PREP }
          If (Arg0 == 3) { Local1 = PCHN }
          If (Arg0 == 4) { Local1 = PMST }
          If (Arg0 == 5) { Local1 = PSTA }
          If ((Local1 & Arg1) == Arg2) { Return (1) }
          Stall (100)
          Local0--
        }
        Return (0)
      }
      // rockchip_pd_power (on). Arg0 pwr bit, Arg1 mem / chain bit, Arg2 repair bit, Arg3 idle bit.
      Method (PSTP, 4, Serialized) {
        If ((PREP & Arg2) == 0) {
          Local2 = (PMST & Arg1)                                  // 0: its memory is on
          PPWR = Arg0 << 16
          If (Local2 == 0) {                                      // rockchip_pmu_domain_mem_reset
            If (PWT (3, Arg1, Arg1) == 0) { Return (0) }
            Stall (20)
            PMPW = (Arg0 << 16) | Arg0
            If (PWT (4, Arg1, Arg1) == 0) { Return (0) }
            PMPW = Arg0 << 16
            If (PWT (4, Arg1, 0) == 0) { Return (0) }
          }
          If (PWT (2, Arg2, Arg2) == 0) { Return (0) }
        }
        PREQ = Arg3 << 16
        If (PWT (0, Arg3, 0) == 0) { Return (0) }
        Return (PWT (1, Arg3, 0))
      }
      Method (PDON, 4, Serialized) {
        If (PSTP (Arg0, Arg1, Arg2, Arg3)) { Return (1) }
        PREQ = (Arg3 << 16) | Arg3                                // failed: closed again
        PPWR = (Arg0 << 16) | Arg0
        Return (0)
      }
      Method (VPON, 0, Serialized) {
        If (VUPS) { Return (0) }
        VUPS = 1
        If (RKFV ()) { Return (0) }
        If (CORE (0)) { Return (0) }                              // usable already: left as it is
        If (VCLK () == 0) { Return (0) }
        If ((SR40 & 0x3FC) || (SR41 & 0x1FC)) { Return (0) }      // resets are released at reset
        GW44 = 0x00270000                                          // clocks on before the domains
        GW40 = 0x03FF0000
        GW41 = 0x01FF0000
        GT68 = 0x003F0000
        If (PSTA & 4) {                                            // PD_VCODEC, 1 is off
          PPWR = 0x00040000
          If (PWT (5, 4, 0) == 0) { PPWR = 0x00040004 Return (0) }
        }
        If (PDON (0x400, 0x40000, 0x200, 0x100) == 0) { Return (0) }  // PD_VDPU
        If (PDON (0x100, 0x10000, 0x80, 0x40)) {                      // PD_RKVDEC0
          PDON (0x200, 0x20000, 0x100, 0x80)                          // PD_RKVDEC1
        }
        PDON (0x1000, 0x100000, 0x800, 0x200)                         // PD_AV1
        Return (1)
      }

      Method (_STA, 0, Serialized) {
        VPON ()
        If (RKFV ()) { Return (0) }
        If (CORE (0) == 1) { Return (0xF) }
        Return (0)
      }

      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0xFDC38000, 0x1000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 127 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 128 }
        Memory32Fixed (ReadWrite, 0xFF001000, 0x78000)
        Memory32Fixed (ReadWrite, 0xFDC40000, 0x1000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 129 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 130 }
        Memory32Fixed (ReadWrite, 0xFF079000, 0x77000)
      })

      Method (_DSM, 4, Serialized) {
        If (Arg0 == ToUUID ("3f6b3a1c-5d0e-4f43-9a51-0e2bd7f3a381")) {
          If (Arg2 == 0) {
            Return (Buffer () { 0x07 })
          }
          If (Arg2 == 1) {
            Return (CRST (DerefOf (Arg3[0])))
          }
          If (Arg2 == 2) {
            Return (CORE (DerefOf (Arg3[0])))
          }
        }
        Return (Buffer () { 0x00 })
      }
    }

    Device (RKV1) {
      Name (_HID, "RKCP0981")
      Name (_UID, 9)
      Name (_CCA, 0)

      // PMU_REQ, ACK, IDLE (0xFD8D8000 + 0x10C, 0x118, 0x120)
      OperationRegion (PMUI, SystemMemory, 0xFD8D810C, 0x18)
      Field (PMUI, DWordAcc, NoLock, WriteAsZeros) {
        PREQ, 32,
        Offset (0x0C),
        PACK, 32,
        Offset (0x14),
        PIDL, 32
      }
      // PMU_PWR_STATUS.  Read only.
      OperationRegion (PMUS, SystemMemory, 0xFD8D8180, 0x4)
      Field (PMUS, DWordAcc, NoLock, Preserve) {
        PSTA, 32
      }
      // PMU_REPAIR_STATUS.  Read only.
      OperationRegion (PMUR, SystemMemory, 0xFD8D8290, 0x4)
      Field (PMUR, DWordAcc, NoLock, Preserve) {
        PREP, 32
      }
      // CRU_CLKGATE_CON44 and CON68 (0xFD7C0000 + 0x800 + n * 4).  Read only.
      OperationRegion (CRG4, SystemMemory, 0xFD7C08B0, 0x4)
      Field (CRG4, DWordAcc, NoLock, Preserve) {
        GT44, 32
      }
      OperationRegion (CRG6, SystemMemory, 0xFD7C0910, 0x4)
      Field (CRG6, DWordAcc, NoLock, Preserve) {
        GT68, 32
      }
      // CRU_SOFTRST_CON68 (0xFD7C0000 + 0xA00 + 68 * 4).  Masked writes.
      OperationRegion (CRR6, SystemMemory, 0xFD7C0B10, 0x4)
      Field (CRR6, DWordAcc, NoLock, WriteAsZeros) {
        SR68, 32
      }

      // Wait until (PACK & Arg0) and (PIDL & Arg0) both equal Arg1.
      Method (WIDL, 2, Serialized) {
        Local0 = 0
        While (Local0 < 1000) {
          If (((PACK & Arg0) == Arg1) && ((PIDL & Arg0) == Arg1)) {
            Return (1)
          }
          Stall (10)
          Local0++
        }
        Return (0)
      }

      Method (CRST, 1, Serialized) {
        If (Arg0 != 0) {
          Return (1)
        }
        PREQ = 0x02000200        // PD_AV1 idle request, bit 9
        If (WIDL (0x200, 0x200) == 0) {
          PREQ = 0x02000000
          Return (2)
        }
        SR68 = 0x00360036        // SOFTRST_CON68 bits 1, 2, 4, 5
        Stall (10)
        SR68 = 0x00360000
        PREQ = 0x02000000
        WIDL (0x200, 0)
        Return (0)
      }

      Method (_STA, 0, Serialized) {
        \_SB.RKV0.VPON ()
        If (\_SB.RKV0.RKFV ()) { Return (0) }
        If (((PSTA & 0x4) != 0) || ((PREP & 0xA00) != 0xA00) || ((GT68 & 0x3F) != 0) ||
            ((GT44 & 0x5) != 0)) {
          Return (0x0)
        }
        Return (0xF)
      }

      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0xFDC70000, 0x800)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 140 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 141 }
        Memory32Fixed (ReadWrite, 0xFDCA0000, 0x600)
      })
    }
  }
}
