/*
 * Copyright (c) 2026, GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT gd_gd32f5hc_rcu

#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <gd32_pmu.h>
#include <gd32_rcu.h>

#define GD32_PLL_NODE    DT_NODELABEL(pll)
#define GD32_PLLI2S_NODE DT_NODELABEL(plli2s)
#define GD32_RCU_NODE    DT_NODELABEL(rcu)
#define GD32_HXTAL_NODE  DT_NODELABEL(hxtal)
#define GD32_IRC16M_NODE DT_NODELABEL(irc16m)

#define GD32_IRC16M_FREQ DT_PROP(GD32_IRC16M_NODE, clock_frequency)
#define GD32_HXTAL_FREQ  DT_PROP_OR(GD32_HXTAL_NODE, clock_frequency, 0)

/* System clock source from the rcu clocks phandle */
#if DT_NODE_HAS_COMPAT(DT_CLOCKS_CTLR(GD32_RCU_NODE), gd_gd32f5hc_pll_clock)
#define GD32_CKSYS_IS_PLL 1
#elif DT_NODE_HAS_COMPAT(DT_CLOCKS_CTLR(GD32_RCU_NODE), gd_gd32_hxtal_clock)
#define GD32_CKSYS_IS_HXTAL 1
#define GD32_USES_HXTAL     1
#elif !DT_SAME_NODE(DT_CLOCKS_CTLR(GD32_RCU_NODE), GD32_IRC16M_NODE)
#error "rcu clocks must reference pll, hxtal or irc16m"
#endif

#if defined(GD32_CKSYS_IS_PLL)
#define GD32_CKSYS_SRC  RCU_CKSYSSRC_PLLP
#define GD32_CKSYS_SCSS RCU_SCSS_PLLP
#elif defined(GD32_CKSYS_IS_HXTAL)
#define GD32_CKSYS_SRC  RCU_CKSYSSRC_HXTAL
#define GD32_CKSYS_SCSS RCU_SCSS_HXTAL
#else
#define GD32_CKSYS_SRC  RCU_CKSYSSRC_IRC16M
#define GD32_CKSYS_SCSS RCU_SCSS_IRC16M
#endif

/* PLL input source from the pll clocks phandle */
#if defined(GD32_CKSYS_IS_PLL)
#if DT_NODE_HAS_COMPAT(DT_CLOCKS_CTLR(GD32_PLL_NODE), gd_gd32_hxtal_clock)
#define GD32_PLL_SRC    RCU_PLLSRC_HXTAL
#define GD32_USES_HXTAL 1
#elif DT_SAME_NODE(DT_CLOCKS_CTLR(GD32_PLL_NODE), GD32_IRC16M_NODE)
#define GD32_PLL_SRC RCU_PLLSRC_IRC16M
#else
#error "pll clocks must reference hxtal or irc16m"
#endif
#endif

/* Clock tree frequencies derived at build time for the sanity checks below. */
#define GD32_PLL_IN_FREQ                                                                           \
	DT_PROP_OR(DT_CLOCKS_CTLR(GD32_PLL_NODE), clock_frequency, GD32_IRC16M_FREQ)
#define GD32_PLL_PSC          DT_PROP_OR(GD32_PLL_NODE, pll_psc, 1)
#define GD32_PLL_N            DT_PROP_OR(GD32_PLL_NODE, pll_n, 1)
#define GD32_PLL_P            DT_PROP_OR(GD32_PLL_NODE, pll_p, 1)
#define GD32_PLL_VCO_SRC_FREQ (GD32_PLL_IN_FREQ / GD32_PLL_PSC)
/* Multiply before dividing so a non-integer VCO input does not lose precision */
#define GD32_PLL_VCO_FREQ     ((uint64_t)GD32_PLL_IN_FREQ * GD32_PLL_N / GD32_PLL_PSC)
#define GD32_PLLP_FREQ        (GD32_PLL_VCO_FREQ / GD32_PLL_P)

#if defined(GD32_CKSYS_IS_PLL)
#define GD32_CKSYS_FREQ GD32_PLLP_FREQ
#elif defined(GD32_CKSYS_IS_HXTAL)
#define GD32_CKSYS_FREQ GD32_HXTAL_FREQ
#else
#define GD32_CKSYS_FREQ GD32_IRC16M_FREQ
#endif

#if defined(GD32_CKSYS_IS_HXTAL)
BUILD_ASSERT(DT_SAME_NODE(DT_CLOCKS_CTLR(GD32_RCU_NODE), GD32_HXTAL_NODE),
	     "rcu clocks must reference the hxtal node");
#endif

#if defined(GD32_USES_HXTAL)
BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(GD32_HXTAL_NODE),
	     "hxtal node must be enabled when it feeds the clock tree");
#endif

#define GD32_HCLK_FREQ DT_PROP(GD32_RCU_NODE, clock_frequency)
#define GD32_AHB_PSC   DT_PROP(GD32_RCU_NODE, ahb_prescaler)
#define GD32_APB1_PSC  DT_PROP(GD32_RCU_NODE, apb1_prescaler)
#define GD32_APB2_PSC  DT_PROP(GD32_RCU_NODE, apb2_prescaler)

BUILD_ASSERT((GD32_HCLK_FREQ * GD32_AHB_PSC) == GD32_CKSYS_FREQ,
	     "rcu clock-frequency does not match the selected clock source divided by "
	     "ahb-prescaler");
BUILD_ASSERT(GD32_CKSYS_FREQ <= MHZ(200), "GD32F5HC SYSCLK must not exceed 200 MHz");
BUILD_ASSERT(GD32_HCLK_FREQ <= 200000000, "GD32F5HC HCLK must not exceed 200 MHz");
BUILD_ASSERT(GD32_HCLK_FREQ / GD32_APB1_PSC <= 50000000, "GD32F5HC PCLK1 must not exceed 50 MHz");
BUILD_ASSERT(GD32_HCLK_FREQ / GD32_APB2_PSC <= 100000000, "GD32F5HC PCLK2 must not exceed 100 MHz");

#if defined(GD32_CKSYS_IS_PLL)
/* The SoC has a single main PLL and HXTAL, both described by fixed node labels */
BUILD_ASSERT(DT_SAME_NODE(DT_CLOCKS_CTLR(GD32_RCU_NODE), GD32_PLL_NODE),
	     "rcu clocks must reference the pll node");
#if defined(GD32_USES_HXTAL)
BUILD_ASSERT(DT_SAME_NODE(DT_CLOCKS_CTLR(GD32_PLL_NODE), GD32_HXTAL_NODE),
	     "pll clocks must reference the hxtal node");
#endif
BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(GD32_PLL_NODE),
	     "pll node must be enabled when it drives the system clock");
BUILD_ASSERT(IN_RANGE(GD32_PLL_IN_FREQ, MHZ(1) * GD32_PLL_PSC, MHZ(2) * GD32_PLL_PSC),
	     "GD32F5HC PLL VCO source clock must be within 1 MHz .. 2 MHz");
BUILD_ASSERT(IN_RANGE(GD32_PLL_VCO_FREQ, MHZ(64), MHZ(500)),
	     "GD32F5HC PLL VCO clock must be within 64 MHz .. 500 MHz");
#endif

#if DT_PROP(GD32_PLL_NODE, spread_spectrum)
#define GD32_SS_FREQ   DT_PROP(GD32_PLL_NODE, ss_modulation_freq)
#define GD32_SS_DEPTH  DT_PROP(GD32_PLL_NODE, ss_modulation_depth)
/* MODCNT = round(f(VCO source) / 4 / f(modulation)) */
#define GD32_SS_MODCNT ((GD32_PLL_VCO_SRC_FREQ + 2 * GD32_SS_FREQ) / (4 * GD32_SS_FREQ))
/* MODSTEP = round(depth[%] * PLLN * 2^14 / (MODCNT * 100)), depth given in 0.1 % */
#define GD32_SS_MODSTEP                                                                            \
	(((GD32_SS_DEPTH * GD32_PLL_N * 16384) + (500 * GD32_SS_MODCNT)) / (1000 * GD32_SS_MODCNT))

#if DT_ENUM_HAS_VALUE(GD32_PLL_NODE, ss_type, down)
#define GD32_SS_TYPE (RCU_SS_TYPE_DOWN)
#else
#define GD32_SS_TYPE (RCU_SS_TYPE_CENTER)
#endif

BUILD_ASSERT((GD32_SS_MODSTEP * GD32_SS_MODCNT) <= 65535,
	     "GD32F5HC spread spectrum requires MODSTEP * MODCNT <= 65535");
BUILD_ASSERT(GD32_SS_MODCNT <= 8191,
	     "GD32F5HC spread spectrum MODCNT must fit the 13-bit field (<= 8191)");
BUILD_ASSERT(GD32_SS_MODSTEP <= 32767,
	     "GD32F5HC spread spectrum MODSTEP must fit the 15-bit field (<= 32767)");
#endif /* spread-spectrum */

#if DT_NODE_HAS_STATUS(GD32_PLLI2S_NODE, okay)
#define GD32_PLLI2S_PSC_VAL  DT_PROP(GD32_PLLI2S_NODE, plli2s_psc)
#define GD32_PLLI2S_N_VAL    DT_PROP(GD32_PLLI2S_NODE, plli2s_n)
#define GD32_PLLI2S_DIV_VAL  DT_PROP(GD32_PLLI2S_NODE, plli2s_div)

/* PLLSEL is programmed by rcu_pll_config(), which only runs when SYSCLK uses the main PLL. */
BUILD_ASSERT(IS_ENABLED(GD32_CKSYS_IS_PLL),
	     "GD32F5HC plli2s requires the main pll as SYSCLK source");
BUILD_ASSERT(GD32_PLLI2S_PSC_VAL >= 1 && GD32_PLLI2S_PSC_VAL <= 8,
	     "GD32F5HC plli2s-psc must be within 1 .. 8");
BUILD_ASSERT(GD32_PLLI2S_N_VAL >= 8 && GD32_PLLI2S_N_VAL <= 127,
	     "GD32F5HC plli2s-n must be within 8 .. 127");
BUILD_ASSERT(GD32_PLLI2S_DIV_VAL == 0 || (GD32_PLLI2S_DIV_VAL >= 3 && GD32_PLLI2S_DIV_VAL <= 63),
	     "GD32F5HC plli2s-div must be 0 or within 3 .. 63");
BUILD_ASSERT(IN_RANGE(GD32_PLL_IN_FREQ, MHZ(2) * GD32_PLLI2S_PSC_VAL,
		      MHZ(16) * GD32_PLLI2S_PSC_VAL),
	     "GD32F5HC PLLI2S VCO source clock must be within 2 MHz .. 16 MHz");
BUILD_ASSERT((uint64_t)GD32_PLL_IN_FREQ * GD32_PLLI2S_N_VAL <=
		     (uint64_t)MHZ(550) * GD32_PLLI2S_PSC_VAL,
	     "GD32F5HC PLLI2S VCO clock must not exceed 550 MHz");
#endif /* plli2s */

struct gd32_f5hc_pll_config {
	uint32_t pll_psc;
	uint32_t pll_n;
	uint32_t pll_p;
	uint16_t ahb_psc;
	uint16_t apb1_psc;
	uint16_t apb2_psc;
};

/* Map divider value to HAL AHB prescaler encoding. */
static uint32_t gd32_ahb_psc_to_reg(uint16_t psc)
{
	switch (psc) {
	case 1U:
		return RCU_AHB_CKSYS_DIV1;
	case 2U:
		return RCU_AHB_CKSYS_DIV2;
	case 4U:
		return RCU_AHB_CKSYS_DIV4;
	case 8U:
		return RCU_AHB_CKSYS_DIV8;
	case 16U:
		return RCU_AHB_CKSYS_DIV16;
	case 64U:
		return RCU_AHB_CKSYS_DIV64;
	case 128U:
		return RCU_AHB_CKSYS_DIV128;
	case 256U:
		return RCU_AHB_CKSYS_DIV256;
	case 512U:
		return RCU_AHB_CKSYS_DIV512;
	default:
		return UINT32_MAX; /* invalid, not a valid encoding */
	}
}

/* Map divider value to HAL APB1 prescaler encoding. Dividers below 4 are reserved. */
static uint32_t gd32_apb1_psc_to_reg(uint16_t psc)
{
	switch (psc) {
	case 4U:
		return RCU_APB1_CKAHB_DIV4;
	case 8U:
		return RCU_APB1_CKAHB_DIV8;
	case 16U:
		return RCU_APB1_CKAHB_DIV16;
	default:
		return UINT32_MAX; /* invalid, not a valid encoding */
	}
}

/* Map divider value to HAL APB2 prescaler encoding. */
static uint32_t gd32_apb2_psc_to_reg(uint16_t psc)
{
	switch (psc) {
	case 1U:
		return RCU_APB2_CKAHB_DIV1;
	case 2U:
		return RCU_APB2_CKAHB_DIV2;
	case 4U:
		return RCU_APB2_CKAHB_DIV4;
	case 8U:
		return RCU_APB2_CKAHB_DIV8;
	case 16U:
		return RCU_APB2_CKAHB_DIV16;
	default:
		return UINT32_MAX; /* invalid, not a valid encoding */
	}
}

/* Software delay matching the one the vendor reset sequence inserts around AHB changes. */
static void gd32_soft_delay(void)
{
	for (volatile uint32_t i = 0U; i < 0x50U; i++) {
	}
}

static int gd32_pll_init(const struct device *dev)
{
	const struct gd32_f5hc_pll_config *config = dev->config;
	const uint32_t ahb_psc = gd32_ahb_psc_to_reg(config->ahb_psc);
	const uint32_t apb1_psc = gd32_apb1_psc_to_reg(config->apb1_psc);
	const uint32_t apb2_psc = gd32_apb2_psc_to_reg(config->apb2_psc);

	if ((ahb_psc == UINT32_MAX) || (apb1_psc == UINT32_MAX) || (apb2_psc == UINT32_MAX)) {
		return -EINVAL;
	}

	/* No timeout: boot cannot continue on a wrong clock tree, so hang for debug */
#if defined(GD32_USES_HXTAL)
	/* An external clock on the HXTAL pin needs bypass before enabling */
	if (DT_PROP(GD32_HXTAL_NODE, hxtal_bypass)) {
		RCU_CTL |= RCU_CTL_HXTALBPS;
	}

	/* Enable HXTAL and wait until it is stable. */
	RCU_CTL |= RCU_CTL_HXTALEN;
	while ((RCU_CTL & RCU_CTL_HXTALSTB) == 0U) {
	}
#endif

	/* Enable the PMU clock and select the LDO output voltage. */
	rcu_periph_clock_enable(RCU_PMU);
	PMU_CTL0 |= PMU_CTL0_LDOVS;

	/* Keep AHB divided by 2 during the SYSCLK switch to limit Vcore fluctuations. */
	rcu_ahb_clock_config(RCU_AHB_CKSYS_DIV2);
	rcu_apb1_clock_config(apb1_psc);
	rcu_apb2_clock_config(apb2_psc);

#if defined(GD32_CKSYS_IS_PLL)
#if DT_PROP(GD32_PLL_NODE, spread_spectrum)
	/* Must be programmed while the PLL is off, and before rcu_pll_config() which
	 * validates PLLN against the active modulation type.
	 */
	rcu_spread_spectrum_config(GD32_SS_TYPE, GD32_SS_MODSTEP, GD32_SS_MODCNT);
	rcu_spread_spectrum_enable();
#else
	rcu_spread_spectrum_disable();
#endif

	if (rcu_pll_config(GD32_PLL_SRC, config->pll_psc, config->pll_n, config->pll_p) !=
	    SUCCESS) {
		return -EINVAL;
	}

	RCU_CTL |= RCU_CTL_PLLEN;
	while ((RCU_CTL & RCU_CTL_PLLSTB) == 0U) {
	}
#endif /* GD32_CKSYS_IS_PLL */

	rcu_system_clock_source_config(GD32_CKSYS_SRC);
	while (GD32_CKSYS_SCSS != rcu_system_clock_source_get()) {
	}

	/* Ramp AHB up to the requested prescaler now that SYSCLK is settled. */
	gd32_soft_delay();
	rcu_ahb_clock_config(ahb_psc);
	gd32_soft_delay();

	SystemCoreClock = GD32_HCLK_FREQ;

#if DT_NODE_HAS_STATUS(GD32_PLLI2S_NODE, okay)
	if (rcu_plli2s_config(DT_PROP(GD32_PLLI2S_NODE, plli2s_n),
			      PLLCFG_PLLI2SPSC(DT_PROP(GD32_PLLI2S_NODE, plli2s_psc) - 1U),
			      PLLCFG_PLLI2SDIV(DT_PROP(GD32_PLLI2S_NODE, plli2s_div))) != SUCCESS) {
		return -EINVAL;
	}

	RCU_CTL |= RCU_CTL_PLLI2SEN;
	while ((RCU_CTL & RCU_CTL_PLLI2SSTB) == 0U) {
	}
#endif

	return 0;
}

static const struct gd32_f5hc_pll_config gd32_pll_config = {
	.pll_psc = GD32_PLL_PSC,
	.pll_n = GD32_PLL_N,
	.pll_p = GD32_PLL_P,
	.ahb_psc = GD32_AHB_PSC,
	.apb1_psc = GD32_APB1_PSC,
	.apb2_psc = GD32_APB2_PSC,
};

DEVICE_DT_DEFINE(GD32_RCU_NODE, gd32_pll_init, NULL, NULL, &gd32_pll_config, PRE_KERNEL_1,
		 CONFIG_CLOCK_CONTROL_INIT_PRIORITY, NULL);
