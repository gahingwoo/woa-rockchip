# rkcp0d20-ehci

INF-only package for the USB 2.0 EHCI host the firmware publishes as
`ACPI\RKCP0D20` (USB 2.0 ports of the TaishanPi 1M and 4M). The firmware
hides the generic EHCI ID from Windows, so nothing else binds them. Windows 11 24H2 (26100)
and later only: it installs the inbox `usbehci` with
`NoInterlockedOpOnCommonBuffers=1`. Nothing to build; CI catalogs and
test-signs it.

Install on a running 24H2: `pnputil /add-driver rkcp0d20-ehci.inf /install`
(trust the signer certificate first, as for the other test-signed packages).

Windows 11 22H2/23H2 need worproject's `usbehci_nointerlocked` instead, which
this repository does not ship; see [INSTALL.md](../../../docs/dev/INSTALL.md).
