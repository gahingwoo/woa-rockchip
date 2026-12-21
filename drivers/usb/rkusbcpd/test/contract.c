/*
 * contract.c - rk_usbc_port.h, the contract rkusbcpd and maliwddm share,
 * checked on the host: the object attributes, the codes and the layout.
 * wddm-mali keeps a copy of the header; both sides compile against these
 * values, so a change here breaks the channel unless both change.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

/* ntdef.h, what the header uses */
typedef void *PVOID;
typedef unsigned long long ULONG_PTR;
typedef uint32_t ULONG;
typedef int32_t LONG;
#define OBJ_PERMANENT           0x00000010L
#define OBJ_CASE_INSENSITIVE    0x00000040L
#define OBJ_KERNEL_HANDLE       0x00000200L

#include "../../../include/rk_usbc_port.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    /* ExCreateCallback closes its handle before it returns: a temporary
     * object would leave the namespace at once and each side would get
     * an object of its own. */
    CHECK((RK_USBC_PORT_OBJ_ATTRIBUTES & OBJ_PERMANENT) != 0);
    CHECK((RK_USBC_PORT_OBJ_ATTRIBUTES & OBJ_KERNEL_HANDLE) != 0);
    CHECK(wcscmp(RK_USBC_PORT_CALLBACK_NAME, L"\\Callback\\RkUsbcPort0") == 0);
    CHECK(RK_USBC_PORT_VERSION != 0);

    /* Argument1 is the code, Argument2 the data. */
    CHECK((ULONG_PTR)RK_USBC_PORT_STATE_CHANGED == 1);
    CHECK((ULONG_PTR)RK_USBC_PORT_PHY_PREPARE == 2);
    CHECK((ULONG_PTR)RK_USBC_PORT_PHY_DONE == 3);
    CHECK((ULONG_PTR)RK_USBC_PORT_QUERY == 4);

    CHECK(sizeof(RK_USBC_PORT_STATE) == 48);
    CHECK(offsetof(RK_USBC_PORT_STATE, Version) == 4);
    CHECK(offsetof(RK_USBC_PHY_PREPARE, Listeners) == 48);
    CHECK(offsetof(RK_USBC_PHY_PREPARE, Acks) == 52);

    printf("%s: %d failure(s)\n", __FILE__, fails);
    return fails != 0;
}
