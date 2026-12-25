/*
 * imx415.h - what rkimx415.sys knows about the Sony IMX415, as plain C
 *
 * No Windows types here: drivers\camera\test compiles this file with gcc.
 *
 * Register addresses, the chip id and the order of the power-up steps are
 * those of the Linux driver drivers/media/i2c/imx415.c
 * (Copyright (C) 2023 WolfVision GmbH, GPL-2.0): MODE 0x3000 bit 0 is
 * standby, SENSOR_INFO 0x3f12 is 16 bits little endian and its low 12 bits
 * read 0x514, and it only answers once the sensor has left standby.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef IMX415_H
#define IMX415_H

#define IMX415_REG_MODE             0x3000u
#define IMX415_MODE_OPERATING       0x00u
#define IMX415_MODE_STANDBY         0x01u
#define IMX415_REG_SENSOR_INFO      0x3F12u     /* 2 bytes, little endian */
#define IMX415_SENSOR_INFO_MASK     0x0FFFu
#define IMX415_CHIP_ID              0x0514u

/* Input clock the board gives the module (cam_clk2_out, 37.125 MHz). */
#define IMX415_INCK_HZ              37125000u

/* After XCLR is released, before the first I2C transfer. */
#define IMX415_RESET_RELEASE_US     1000u
/* After leaving standby, before SENSOR_INFO reads true. */
#define IMX415_WAKEUP_US            30000u

/* Logical lines of the module, the order of GpioIo in _CRS. */
#define IMX415_LINE_RESET           0u
#define IMX415_LINE_PWDN            1u
#define IMX415_LINE_POWER           2u
#define IMX415_LINE_COUNT           3u

/* Polarity bits: set = the line is high while the sensor runs. */
#define IMX415_RUN_HIGH_RESET       0x1u
#define IMX415_RUN_HIGH_PWDN        0x2u
#define IMX415_RUN_HIGH_POWER       0x4u
#define IMX415_RUN_HIGH_ALL         0x7u

typedef struct _IMX415_STEP {
    unsigned char Line;         /* IMX415_LINE_* */
    unsigned char Level;        /* 0 or 1, the level of the pin */
    unsigned int  DelayUs;      /* wait after the write */
} IMX415_STEP;

/* A register address goes out high byte first. */
static inline void
Imx415RegAddress(unsigned int Reg, unsigned char Out[2])
{
    Out[0] = (unsigned char)(Reg >> 8);
    Out[1] = (unsigned char)(Reg & 0xFF);
}

/* The model number in the two bytes read at SENSOR_INFO. */
static inline unsigned int
Imx415Model(const unsigned char Raw[2])
{
    return (Raw[0] | ((unsigned int)Raw[1] << 8)) & IMX415_SENSOR_INFO_MASK;
}

static inline int
Imx415IsImx415(const unsigned char Raw[2])
{
    return Imx415Model(Raw) == IMX415_CHIP_ID;
}

/*
 * The steps to power the module up (On != 0) or down, for the polarity in
 * RunHigh. Up: supplies, then power-down released, then reset released.
 * Down: the reverse. Returns the number of steps written, at most 3.
 */
static inline unsigned int
Imx415PowerSteps(int On, unsigned int RunHigh, IMX415_STEP Steps[IMX415_LINE_COUNT])
{
    static const unsigned char up[IMX415_LINE_COUNT] = {
        IMX415_LINE_POWER, IMX415_LINE_PWDN, IMX415_LINE_RESET
    };
    static const unsigned int upDelay[IMX415_LINE_COUNT] = {
        5000u, 1000u, IMX415_RESET_RELEASE_US
    };
    unsigned int i;

    for (i = 0; i < IMX415_LINE_COUNT; i++) {
        unsigned int k = On ? i : IMX415_LINE_COUNT - 1 - i;
        unsigned int run = (RunHigh >> up[k]) & 1u;

        Steps[i].Line = up[k];
        Steps[i].Level = (unsigned char)(On ? run : !run);
        Steps[i].DelayUs = On ? upDelay[k] : 1000u;
    }
    return IMX415_LINE_COUNT;
}

#endif /* IMX415_H */
