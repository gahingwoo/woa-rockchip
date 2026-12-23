# rkohci

OHCI host controller driver on UCX for the full and low speed companions
of the RK3588 USB 2.0 hosts (`ACPI\RKCP0D21`, OHC0 and OHC1). Windows on
ARM64 has no OHCI driver, so without it a USB 1.1 keyboard or mouse (many
2.4 GHz receivers) on these ports gets nothing.

TaishanPi 4M: it makes USB 1.1 devices work on the upper Type-A port (the
one whose USB 2.0 lines are EHC0/OHC0; its SuperSpeed lines are
combphy2). Board-tested there 2026-12-16 with a 2.4 GHz keyboard receiver
under Windows 11 26H2, together with the EHCI driver (rkcp0d20-ehci) that
hands such devices over. OHC1 sits behind the onboard USB 2.0 hub, whose
ports reach full and low speed devices through EHCI instead.

Needs edk2-rk3588 firmware that names the OHCI nodes RKCP0D21 (older
firmware calls them PRP0001, which nothing binds). Install like the other
test-signed packages: trust the signer, then `pnputil /add-driver
rkohci.inf /install` ([adding drivers](../../../docs/dev/drivers.md)).

Registry switches (`Disable`, `DiagRegistry`, `BringUp`) are in
[platform.c](platform.c); [DESIGN.md](DESIGN.md) has the design and what
is not written yet (isochronous, selective suspend).
