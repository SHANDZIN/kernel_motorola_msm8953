/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * SLIMbus support for Cirrus Logic Madera codecs on Qualcomm platforms
 */

#ifndef ASOC_MADERA_SLIMBUS_H
#define ASOC_MADERA_SLIMBUS_H

#include <sound/soc.h>

#include "madera.h"

#ifdef CONFIG_SND_SOC_MADERA_SLIMBUS
extern const struct snd_soc_dai_ops madera_slim_dai_ops;

int madera_slim_tx_ev(struct snd_soc_dapm_widget *w,
		      struct snd_kcontrol *kcontrol, int event);
int madera_slim_rx_ev(struct snd_soc_dapm_widget *w,
		      struct snd_kcontrol *kcontrol, int event);
#else
#define madera_slim_dai_ops madera_simple_dai_ops

static inline int madera_slim_tx_ev(struct snd_soc_dapm_widget *w,
				    struct snd_kcontrol *kcontrol, int event)
{
	return 0;
}

static inline int madera_slim_rx_ev(struct snd_soc_dapm_widget *w,
				    struct snd_kcontrol *kcontrol, int event)
{
	return 0;
}
#endif

#endif
