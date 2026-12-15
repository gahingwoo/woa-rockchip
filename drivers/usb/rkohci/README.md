# rkohci

OHCI host controller driver on UCX for the full and low speed companion of
the RK3588 USB 2.0 hosts (`ACPI\RKCP0D21`). It is for USB 1.1 keyboards
and mice on the TaishanPi 4M, where Windows on ARM64 has no OHCI driver.

Not board-tested. Needs edk2-rk3588 firmware that names the OHCI nodes
RKCP0D21 (older firmware calls them PRP0001, which nothing binds). See
[DESIGN.md](DESIGN.md) for what is written, what is not, and the open
risks.

Install like the other test-signed packages: trust the signer, then
`pnputil /add-driver rkohci.inf` and restart
([adding drivers](../../../docs/drivers.md)).
