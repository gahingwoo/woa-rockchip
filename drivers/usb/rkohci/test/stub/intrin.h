/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#define __iso_volatile_store8(p, v) (*(p) = (v))
#define __iso_volatile_store32(p, v) (*(p) = (v))
#define __iso_volatile_store64(p, v) (*(p) = (v))
#define __iso_volatile_load8(p) (*(p))
#define __iso_volatile_load32(p) (*(p))
#define __iso_volatile_load64(p) (*(p))
