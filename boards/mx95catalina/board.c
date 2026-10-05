/*
 * Copyright 2025 Gateworks Corporation
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdio.h>
#include <strings.h>

#include "clock.h"
#include "oei.h"
#include "board.h"
#include "time.h"
#include "fsl_ccm.h"
#include "fsl_clock.h"
#include "fsl_lpi2c.h"
#include "fsl_lpuart.h"
#include "fsl_rgpio.h"
#include "build_info.h"
#include "../../oei/ddr/ddr.h"

#define ENODEV	19
#define EINVAL	22

/*******************************************************************************
 * Variables
 ******************************************************************************/

__attribute__((weak)) char *dram_name = "UNKNOWN";

/* returns 0 if probe success */
int i2c_probe(LPI2C_Type *base, uint8_t slave, bool quiet)
{
        lpi2c_master_transfer_t xfer;
	int rc;

        xfer.flags          = kLPI2C_TransferRepeatedStartFlag;
        xfer.slaveAddress   = slave;
        xfer.direction      = kLPI2C_Read;
        xfer.subaddress     = 0;
        xfer.subaddressSize = 1;
        xfer.data           = NULL;
        xfer.dataSize       = 0;

	rc = LPI2C_MasterTransferBlocking(base, &xfer);
	if (rc && !quiet) {
		printf("%s 0x%08x@0x%02x failed: %d\n", __func__, base, slave, rc);
	}
	return rc;
}

/*
 * Sequential read of len bytes starting at reg, as a single transaction.
 *
 * Reading a byte at a time means a START, a repeated START and a STOP per
 * byte. That is cheap against a real EEPROM but expensive against the GSC,
 * whose eUSCI slave software-ACKs every address phase (clock stretching until
 * its ISR runs) and drops back into LPM3 between transactions. U-Boot reads
 * these structures in one transfer - do the same here.
 */
int i2c_read(LPI2C_Type *base, uint8_t slave, uint8_t reg, uint8_t *rx, size_t len)
{
	int rc;
	lpi2c_master_transfer_t xfer;

	xfer.flags          = kLPI2C_TransferDefaultFlag;
	xfer.slaveAddress   = slave;
	xfer.direction      = kLPI2C_Read;
	xfer.subaddress     = reg;
	xfer.subaddressSize = 1;
	xfer.data           = rx;
	xfer.dataSize       = len;

	memset(rx, 0, len);
	rc = LPI2C_MasterTransferBlocking(base, &xfer);
	if (rc) {
		printf("%s 0x%08x:0x%02x:0x%02x+%d failed: %d\n", __func__,
			base, slave, reg, (int)len, rc);
	}

	return rc;
}

int i2c_readb(LPI2C_Type *base, uint8_t slave, uint8_t reg, uint8_t *rx)
{
	int rc;
	lpi2c_master_transfer_t xfer;

	xfer.flags          = kLPI2C_TransferRepeatedStartFlag;
	xfer.slaveAddress   = slave;
	xfer.direction      = kLPI2C_Read;
	xfer.subaddress     = reg;
	xfer.subaddressSize = 1;
	xfer.data           = rx;
	xfer.dataSize       = 1;

	*rx = 0;
	rc = LPI2C_MasterTransferBlocking(base, &xfer);
	if (rc) {
		printf("%s 0x%08x:0x%02x:0x%02x failed: %d\n", __func__, base, slave, reg, rc);
	}

	return rc;
}

/* write */
int i2c_write(LPI2C_Type *base, uint8_t slave, uint8_t cmd)
{
	int rc;
	lpi2c_master_transfer_t xfer;

	xfer.flags          = 0;
	xfer.slaveAddress   = slave;
	xfer.direction      = kLPI2C_Write;
	xfer.subaddress     = cmd;
	xfer.subaddressSize = 1;
	xfer.data           = NULL;
	xfer.dataSize       = 0;

	rc = LPI2C_MasterTransferBlocking(base, &xfer);
	if (rc) {
		printf("%s 0x%08x:0x%02x:0x%02x failed: %d\n", __func__, base, slave, cmd, rc);
	}

	return rc;
}

/* write byte */
bool i2c_writeb(LPI2C_Type *base, uint8_t slave, uint8_t reg, uint8_t val)
{
	lpi2c_master_transfer_t xfer;
	bool rc;

	xfer.flags          = 0;
	xfer.slaveAddress   = slave;
	xfer.direction      = kLPI2C_Write;
	xfer.subaddress     = reg;
	xfer.subaddressSize = 1;
	xfer.data           = &val;
	xfer.dataSize       = 1;

	rc = LPI2C_MasterTransferBlocking(base, &xfer);
	if (rc)
		printf("%s 0x%08x:0x%02x:0x%02x failed: %d\n", __func__, base, slave, reg, rc);

	return rc;
}

static void hexdump(uint8_t *buf, int size)
{
	int i = 0;
	char ascii[20];

	ascii[0] = 0;
	for (i = 0; i < size; i++) {
		if (0 == (i % 16)) {
			if (ascii[0]) {
				ascii[16] = 0;
				printf("  |%s|\n", ascii);
				memset(ascii, 0, sizeof(ascii));
			}
			printf("%04x ", i);
		}
		if (0 == (i % 8))
			printf(" ");
		printf("%02x ", buf[i]);
		ascii[i % 16] = (buf[i] < ' ' || buf[i] > 127) ? '.' : buf[i];
	}
	printf("  |%s|\n", ascii);
}

struct __attribute__((packed)) catalina_board_info {
	uint8_t mac[6];		/* 0x00: MAC base */
	uint8_t equiv_dts[16];	/* 0x06: equivalent device-tree */
	uint8_t res0[2];	/* 0x16: reserved */
	uint32_t serial;	/* 0x18: Serial Number */
	uint8_t res1[4];	/* 0x1C: reserved */
	uint8_t mfgdate[4];	/* 0x20: MFG date */
	uint8_t macno;		/* 0x24: number of mac addrs */
	uint8_t res2[6];	/* 0x25 */
	uint8_t sdram_size;	/* 0x2B: (16 << n) MB */
	uint8_t sdram_speed;	/* 0x2C: (33.333 * n) MHz */
	uint8_t sdram_width;	/* 0x2D: (8 << n) bit */
	uint8_t sdram_variant; /* 0x2E */
	uint8_t res3[1];	/* 0x2D */
	char model[16];		/* 0x30: model string */
	uint8_t config[14];	/* 0x40: model config */
	uint8_t chksum[2];	/* 0x4E */
};

static int eeprom_read(LPI2C_Type *base, int slave, struct catalina_board_info *info)
{
	unsigned char *buf = (unsigned char *)info;
	const char *desc = ((slave == 0x54) ? "SOM" : "BASE");
	int i, crc, ret;

	/* read eeprom config section in a single transaction */
	ret = i2c_read(base, slave, 0, buf, sizeof(*info));
	if (ret) {
		printf("imx-oei: Failed reading %s EEPROM I2C@0x%x 0x%02x: %d\n",
			desc, base, slave, ret);
		memset(info, 0, sizeof(*info));
		return ret;
	}

	/* validate checksum */
	for (crc = 0, i = 0; i < (int)sizeof(*info) -2; i++)
		crc += buf[i];
	if ((info->chksum[0] != ((crc >> 8) & 0xff)) ||
	    (info->chksum[1] != (crc & 0xff))) {
		printf("imx-oei: %s EEPROM I2C@0x%x 0x%02x: Invalid Checksum\n",
			desc, base, slave);
		hexdump(buf, sizeof(*info));
		memset(info, 0, sizeof(*info));
		return -EINVAL;
	}

	/* sanity check valid model */
	if (info->model[0] != 'G' || info->model[1] != 'W') {
		printf("imx-oei: %s EEPROM: I2C@0x%x 0x%02x: Invalid Model\n",
			desc, base, slave);
		hexdump(buf, sizeof(*info));
		memset(info, 0, sizeof(*info));
		return -EINVAL;
	}

	return 0;
}

/* determine BOM revision from model */
int get_bom_rev(const char *str, ssize_t len)
{
	int  rev_bom = 0;
	int i;

	for (i = (int)(len-1); i > 0; i--) {
		if (str[i] == '-')
			break;
		if (str[i] >= '1' && str[i] <= '9') {
			rev_bom = str[i] - '0';
			break;
		}
	}
	return rev_bom;
}

/* determine PCB revision from model */
char get_pcb_rev(const char *str, size_t len)
{
	char rev_pcb = 'A';
	int i;

	for (i = (int)(len-1); i > 0; i--) {
		if (str[i] == '-')
			break;
		if (str[i] >= 'A') {
			rev_pcb = str[i];
			break;
		}
	}
	return rev_pcb;
}

int gsc_init(LPI2C_Type *i2cbase)
{
	struct catalina_board_info som, base;
	int szgb, ret;
#ifdef SHOW_MODEL
	char model[64];
	char rev_pcb;
	int rev_bom;
#endif

	/* wait for board EEPROMs */
	while(1) {
		if (!i2c_probe(i2cbase, 0x51, 1) && !i2c_probe(i2cbase, 0x54, 1))
			break;
		udelay(100000U);
	}
	udelay(1000U);

	/* read som EEPROM */
	ret = eeprom_read(i2cbase, 0x54, &som);
	if (ret)
		return ret;
	/* read base EEPROM */
	ret = eeprom_read(i2cbase, 0x51, &base);
	if (ret)
		return ret;
	szgb = (16 << som.sdram_size) / 1024;
#ifdef SHOW_MODEL
	/* create model strings */
	if (base.model[0]) {
		int i = 0;
		model[i++] = 'G';
		model[i++] = 'W';
		model[i++] = base.model[2]; /* family */
		model[i++] = base.model[3]; /* baseboard */
		model[i++] = base.model[4]; /* subload base */
		model[i++] = base.model[5]; /* subload base */
		model[i++] = '-';
		model[i++] = som.model[4]; /* subload som */
		model[i++] = som.model[5]; /* subload som */
		model[i++] = '-';

		/* baseboard revision */
		rev_pcb = get_pcb_rev(base.model, sizeof(base.model));
		rev_bom = get_bom_rev(base.model, sizeof(base.model));
		model[i++] = rev_pcb;
		if (rev_bom)
			model[i++] = '0' + rev_bom;
		/* som revision */
		rev_pcb = get_pcb_rev(som.model, sizeof(som.model));
		rev_bom = get_bom_rev(som.model, sizeof(som.model));
		model[i++] = rev_pcb;
		if (rev_bom)
			model[i++] = '0' + rev_bom;
	}
	printf("Model  : %s\n", model);
	printf("Serial : %d\n", som.serial);
#endif
	printf("imx-oei: LPDDR5 %dGB %s\n", szgb, dram_name);

	return 0;
}

/* Debug UART base pointer list */
static LPUART_Type *const s_uartBases[] = LPUART_BASE_PTRS;

/* Debug UART clock list */
static uint32_t const s_uartClks[] =
{
    0U,
    CLOCK_ROOT_LPUART1,
    CLOCK_ROOT_LPUART2,
    CLOCK_ROOT_LPUART3,
    CLOCK_ROOT_LPUART4,
    CLOCK_ROOT_LPUART5,
    CLOCK_ROOT_LPUART6,
    CLOCK_ROOT_LPUART7,
    CLOCK_ROOT_LPUART8
};

/* Debug UART configuration info */
static board_uart_config_t const s_uartConfig =
{
    .base = s_uartBases[BOARD_DEBUG_UART_INSTANCE],
    .clockId = s_uartClks[BOARD_DEBUG_UART_INSTANCE],
    .baud = BOARD_DEBUG_UART_BAUDRATE,
    .inst = BOARD_DEBUG_UART_INSTANCE
};

/*--------------------------------------------------------------------------*/
/* Return the debug UART info                                               */
/*--------------------------------------------------------------------------*/
const board_uart_config_t *BOARD_GetDebugUart(void)
{
    return &s_uartConfig;
}

/*--------------------------------------------------------------------------*/
/* Initialize debug console                                                 */
/*--------------------------------------------------------------------------*/
void BOARD_InitDebugConsole(void)
{
    if (s_uartConfig.base != NULL)
    {
        uint64_t rate = 24000000;

        /* Configure debug UART */
        lpuart_config_t lpuart_config;
        LPUART_GetDefaultConfig(&lpuart_config);
        lpuart_config.baudRate_Bps = s_uartConfig.baud;
        lpuart_config.rxFifoWatermark = ((uint8_t)
            FSL_FEATURE_LPUART_FIFO_SIZEn(s_uartConfig.base)) - 1U;
        lpuart_config.txFifoWatermark = ((uint8_t)
            FSL_FEATURE_LPUART_FIFO_SIZEn(s_uartConfig.base)) - 1U;
        lpuart_config.enableTx = true;
        lpuart_config.enableRx = true;
        (void) LPUART_Init(s_uartConfig.base, &lpuart_config,
            (uint32_t) rate & 0xFFFFFFFFU);
    }
}

/*--------------------------------------------------------------------------*/
/* Initialize board                                                         */
/*--------------------------------------------------------------------------*/
void BOARD_InitHardware(void)
{
	static LPI2C_Type *const s_i2cBases[] = LPI2C_BASE_PTRS;
	LPI2C_Type *i2cbase = s_i2cBases[2];
	rgpio_pin_config_t gpioConfig = { kRGPIO_DigitalOutput, 1L };
	lpi2c_master_config_t lpi2cConfig = {0};

	Clock_Init();
	BOARD_InitPins();
	BOARD_InitDebugConsole();

	/* banner from build_info.h */
	printf("\nimx-oei %s %s (%s %s)\n", OEI_COMMIT_FULL, OEI_BOARD, OEI_DATE, OEI_TIME);

	/* Configure GPIO1_9 (BASE_EN) */
	RGPIO_PinInit(GPIO1, 9, &gpioConfig);
	udelay(50000);

	/* init LPI2C2 */
	LPI2C_MasterGetDefaultConfig(&lpi2cConfig);
	lpi2cConfig.pinConfig = kLPI2C_2PinOutputOnly; /* kLPI2C_2PinOpenDrain */
	lpi2cConfig.baudRate_Hz = 100000U;
	lpi2cConfig.enableDoze = false;
	lpi2cConfig.busIdleTimeout_ns = 0;          /*!< Bus idle timeout in nanoseconds. Set to 0 to disable. */
	lpi2cConfig.pinLowTimeout_ns = 0;           /*!< Pin low timeout in nanoseconds. Set to 0 to disable. */

	LPI2C_MasterInit(i2cbase, &lpi2cConfig, CCM_RootGetRate(CLOCK_ROOT_LPI2C2));

	if (gsc_init(i2cbase)) {
		/* hang if we can't read EEPROMs */
		while(1);
	}
}
