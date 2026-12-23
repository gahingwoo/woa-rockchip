/*
 * rxlength.h - the length of a received frame out of its descriptor, as
 * plain C so that tools/drvtest checks it on the host.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

/* PacketLength counts the 4-byte CRC. A length the buffer cannot hold, or
 * one below the CRC, is not a frame. */
static __inline int RxPacketLengthOk(unsigned packetLength, unsigned bufferSize)
{
    return packetLength > 4 && packetLength - 4 <= bufferSize;
}
