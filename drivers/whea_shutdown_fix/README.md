# Occasional WHEA crash during Windows shutdown

Sometimes during system shutdown, the system will crash with a WHEA memory
error.

Cause:

- Hibernation and Fast Startup read the hardware signature from the ACPI
  FACS table (`PopGetHwConfigurationSignature`), at the 32-bit address in the
  FADT, without checking that address.
- The firmware has no FACS, so the address is 0. Physical address 0 is not
  readable memory for the OS on these SoCs, and the read aborts.
- The same happens on any board whose firmware has no FACS.

Workaround (bit 0x40 skips that read):

- Add a DWORD registry value PowerSimulateHiberBugcheck set to 0x40 to registry
  key `HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Control\Session Manager`.

You can use the `PowerSimulateHiberBugcheck.reg` file to do this.
