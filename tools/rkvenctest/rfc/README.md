# Reference for the register test

`rkvenc-vepu580.c` and `rkvenc-regs.h` are the last state of Arun Iyengar's
RFC "media: rockchip: Add a VEPU580 stateless H.264/HEVC encoder driver for
the RK3588" (linux-media, 2026-11-10, patches 2 to 11 applied), unchanged:
<https://lore.kernel.org/all/20261110-rkvenc-v1-0-ea8b47122d8c@gmail.com/>.
GPL-2.0, Copyright (c) 2026 Arun Iyengar. He tested it on an RK3588 and
later withdrew it in favour of the driver by Detlev Casanova, not for a fault.

`rkvenc.h` is ours and only gives them what they need from the kernel.
`../rfctest.c` compares the registers they set with those of our builder. No
driver contains these files.
