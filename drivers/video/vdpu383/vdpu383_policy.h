/*
 * vdpu383_policy.h - small decisions driver.c makes about a caller's
 * request, as plain C so that tools/drvtest checks them on the host. What
 * a session may do is in vdpu383_check.h (shared with maliwddm); this is
 * the driver's own.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef VDPU383_POLICY_H
#define VDPU383_POLICY_H

/* A decode waits this long when the caller names no time, and never longer
 * than the second: the wait holds the decode gate and cannot be cancelled. */
#define V383_RUN_TIMEOUT_DEFAULT_MS 1000u
#define V383_RUN_TIMEOUT_MAX_MS     10000u

static __inline unsigned v383_run_timeout_ms(unsigned asked)
{
    if (asked == 0)
        return V383_RUN_TIMEOUT_DEFAULT_MS;
    return asked > V383_RUN_TIMEOUT_MAX_MS ? V383_RUN_TIMEOUT_MAX_MS : asked;
}

/* A buffer's address is an IO address or a physical one, fixed when it was
 * made. It may be given to the decoder only while the IOMMU is in the same
 * state, which a D0 entry can change. */
static __inline int v383_buffer_usable(int buffer_iova, int iommu_on)
{
    return !buffer_iova == !iommu_on;
}

/* Raw register writes go around the address check of a decode, so they
 * are refused when the device is open to every user (UserAccess). */
static __inline int v383_raw_write_ok(unsigned user_access)
{
    return user_access == 0;
}

/* May a decode start? Not when it would hand IO addresses to a decoder
 * whose paging is off. */
static __inline int v383_paging_ok(int iommu_on, int paging_live)
{
    return !iommu_on || paging_live;
}

/* More page faults than this since a decode started (or since the IOMMU was
 * set up): its interrupt is masked until the decode has been stopped, so a
 * runaway core cannot storm. */
#define V383_MMU_FAULTS_MAX     32u

static __inline int v383_mask_faults(unsigned faults)
{
    return faults > V383_MMU_FAULTS_MAX;
}

#endif /* VDPU383_POLICY_H */
