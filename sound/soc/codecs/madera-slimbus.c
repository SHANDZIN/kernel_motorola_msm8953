// SPDX-License-Identifier: GPL-2.0-only
/*
 * SLIMbus support for Cirrus Logic Madera codecs on Qualcomm platforms,
 * based on the driver of the downstream 4.9 kernel.
 *
 * All the SLIMbus state is kept here so that the generic Madera code does
 * not need to know about it.
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slimbus/slimbus.h>

#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include <linux/mfd/madera/core.h>
#include <linux/mfd/madera/registers.h>

#include "madera-slimbus.h"

#define TX_STREAM_1 128
#define TX_STREAM_2 132

#define RX_STREAM_1 144
#define RX_STREAM_2 146

/* DAI ids of the SLIMbus interfaces of the codec */
#define MADERA_SLIM1_DAI_ID 4
#define MADERA_SLIM2_DAI_ID 5

#define MADERA_SLIM_NUM_DAIS 2

/*
 * As there is no sane way to recover an entry point to the slimbus core
 * from anything other than a slim_device probe, simply use this as a bridge
 * between ASoC and the slimbus core to get our slimbus generic device
 * associated with our ASoC specific slimbus code
 */
static struct slim_device *stashed_slim_dev;

static DEFINE_MUTEX(slim_tx_lock);
static DEFINE_MUTEX(slim_rx_lock);

static u8 slim_logic_addr;

static unsigned int tx_chan_map_num[MADERA_SLIM_NUM_DAIS];
static unsigned int rx_chan_map_num[MADERA_SLIM_NUM_DAIS];
static unsigned int tx_chan_map_slot[MADERA_SLIM_NUM_DAIS][4];
static unsigned int rx_chan_map_slot[MADERA_SLIM_NUM_DAIS][2];

static u32 rx_samplerate[MADERA_SLIM_NUM_DAIS] = { 48000, 48000 };
static u32 rx_sampleszbits[MADERA_SLIM_NUM_DAIS] = { 16, 16 };

static u32 rx_porth1[2], rx_porth2[2];
static u32 tx_porth1[4], tx_porth2[2];
static u16 rx_handles1[] = { RX_STREAM_1, RX_STREAM_1 + 1 };
static u16 rx_handles2[] = { RX_STREAM_2, RX_STREAM_2 + 1 };
static u16 tx_handles1[] = { TX_STREAM_1, TX_STREAM_1 + 1,
			     TX_STREAM_1 + 2, TX_STREAM_1 + 3 };
static u16 tx_handles2[] = { TX_STREAM_2, TX_STREAM_2 + 1 };
static u16 rx_group1, rx_group2;
static u16 tx_group1, tx_group2;

static int madera_slim_get_la(struct slim_device *slim, u8 *la)
{
	int ret;
	const unsigned long timeout = jiffies + msecs_to_jiffies(100);

	do {
		ret = slim_get_logical_addr(slim, slim->e_addr, 6, la);
		if (!ret)
			break;
		/* Give SLIMBUS time to report present and be ready. */
		usleep_range(1000, 1100);
		dev_info(&slim->dev, "retrying get logical addr\n");
	} while (time_before(jiffies, timeout));

	return ret;
}

static void madera_slim_fixup_prop(struct slim_ch *prop,
				   u32 samplerate, u32 sampleszbits)
{
	prop->prot = SLIM_AUTO_ISO;
	prop->baser = SLIM_RATE_4000HZ;
	prop->dataf = SLIM_CH_DATAF_NOT_DEFINED;
	prop->auxf = SLIM_CH_AUXF_NOT_APPLICABLE;
	prop->ratem = samplerate / 4000;
	prop->sampleszbits = sampleszbits;
}

int madera_slim_tx_ev(struct snd_soc_dapm_widget *w,
		      struct snd_kcontrol *kcontrol,
		      int event)
{
	struct snd_soc_component *component =
			snd_soc_dapm_to_component(w->dapm);
	struct slim_ch prop;
	int ret = 0, i;
	u32 *porth;
	u16 *handles, *group;
	int chcnt;

	if (!stashed_slim_dev) {
		dev_err(component->dev, "slim device undefined.\n");
		return -EINVAL;
	}

	mutex_lock(&slim_tx_lock);

	switch (w->shift) {
	case MADERA_SLIMTX1_ENA_SHIFT:
		dev_dbg(component->dev, "TX1\n");
		chcnt = tx_chan_map_num[0];
		porth = tx_porth1;
		handles = tx_handles1;
		group = &tx_group1;
		break;
	case MADERA_SLIMTX5_ENA_SHIFT:
		dev_dbg(component->dev, "TX2\n");
		chcnt = tx_chan_map_num[1];
		porth = tx_porth2;
		handles = tx_handles2;
		group = &tx_group2;
		break;
	default:
		goto exit;
	}

	madera_slim_fixup_prop(&prop, 48000, 16);

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		dev_dbg(component->dev, "Start slimbus TX\n");
		ret = slim_define_ch(stashed_slim_dev, &prop,
				     handles, chcnt, true, group);
		if (ret != 0) {
			dev_err(component->dev, "slim_define_ch() failed: %d\n",
				ret);
			goto exit;
		}

		for (i = 0; i < chcnt; i++) {
			ret = slim_connect_src(stashed_slim_dev,
					       porth[i], handles[i]);
			if (ret != 0) {
				dev_err(component->dev,
					"src connect fail %d:%d\n", i, ret);
				goto exit;
			}
		}

		ret = slim_control_ch(stashed_slim_dev, *group,
				      SLIM_CH_ACTIVATE, true);
		if (ret != 0)
			dev_err(component->dev, "Failed to activate: %d\n",
				ret);
		break;

	case SND_SOC_DAPM_PRE_PMD:
		dev_dbg(component->dev, "Stop slimbus Tx\n");
		ret = slim_control_ch(stashed_slim_dev, *group,
				      SLIM_CH_REMOVE, true);
		if (ret != 0)
			dev_err(component->dev, "Failed to remove tx: %d\n",
				ret);
		break;
	default:
		break;
	}

exit:
	mutex_unlock(&slim_tx_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(madera_slim_tx_ev);

int madera_slim_rx_ev(struct snd_soc_dapm_widget *w,
		      struct snd_kcontrol *kcontrol,
		      int event)
{
	struct snd_soc_component *component =
			snd_soc_dapm_to_component(w->dapm);
	struct slim_ch prop;
	int ret = 0, i;
	u32 *porth;
	u16 *handles, *group;
	int chcnt;
	u32 sampleszbits, samplerate;

	if (!stashed_slim_dev) {
		dev_err(component->dev, "slim device undefined.\n");
		return -EINVAL;
	}

	mutex_lock(&slim_rx_lock);

	switch (w->shift) {
	case MADERA_SLIMRX1_ENA_SHIFT:
		dev_dbg(component->dev, "RX1\n");
		chcnt = rx_chan_map_num[0];
		porth = rx_porth1;
		handles = rx_handles1;
		group = &rx_group1;
		sampleszbits = rx_sampleszbits[0];
		samplerate = rx_samplerate[0];
		break;
	case MADERA_SLIMRX5_ENA_SHIFT:
		dev_dbg(component->dev, "RX2\n");
		chcnt = rx_chan_map_num[1];
		porth = rx_porth2;
		handles = rx_handles2;
		group = &rx_group2;
		sampleszbits = rx_sampleszbits[1];
		samplerate = rx_samplerate[1];
		break;
	default:
		goto exit;
	}

	madera_slim_fixup_prop(&prop, samplerate, sampleszbits);

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		dev_dbg(component->dev, "Start slimbus RX, rate=%d, bit=%d\n",
			samplerate, sampleszbits);
		ret = slim_define_ch(stashed_slim_dev, &prop,
				     handles, chcnt, true, group);
		if (ret != 0) {
			dev_err(component->dev, "slim_define_ch() failed: %d\n",
				ret);
			goto exit;
		}

		for (i = 0; i < chcnt; i++) {
			ret = slim_connect_sink(stashed_slim_dev, &porth[i], 1,
						handles[i]);
			if (ret != 0) {
				dev_err(component->dev,
					"snk connect fail %d:%d\n", i, ret);
				goto exit;
			}
		}

		ret = slim_control_ch(stashed_slim_dev, *group,
				      SLIM_CH_ACTIVATE, true);
		if (ret != 0)
			dev_err(component->dev, "Failed to activate: %d\n",
				ret);
		break;

	case SND_SOC_DAPM_PRE_PMD:
		dev_dbg(component->dev, "Stop slimbus Rx\n");
		ret = slim_control_ch(stashed_slim_dev, *group,
				      SLIM_CH_REMOVE, true);
		if (ret != 0)
			dev_err(component->dev, "Failed to remove rx: %d\n",
				ret);
		break;
	default:
		break;
	}

exit:
	mutex_unlock(&slim_rx_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(madera_slim_rx_ev);

static int madera_slim_set_channel_map(struct snd_soc_dai *dai,
				       unsigned int tx_num,
				       unsigned int *tx_slot,
				       unsigned int rx_num,
				       unsigned int *rx_slot)
{
	int i, ret, idx;
	u32 *tx_porth, *rx_porth;
	u16 *tx_handles, *rx_handles;
	unsigned int tx_chcnt, rx_chcnt;
	int tx_idx_step, rx_idx_step;
	int tx_stream_idx, rx_stream_idx;

	if (!stashed_slim_dev) {
		dev_err(dai->dev, "%s: no slim device available\n", __func__);
		return -EINVAL;
	}

	switch (dai->id) {
	case MADERA_SLIM1_DAI_ID:
		idx = 0;

		tx_porth = tx_porth1;
		tx_handles = tx_handles1;
		tx_chcnt = ARRAY_SIZE(tx_porth1);
		tx_idx_step = 8;
		tx_stream_idx = TX_STREAM_1;

		rx_porth = rx_porth1;
		rx_handles = rx_handles1;
		rx_chcnt = ARRAY_SIZE(rx_porth1);
		rx_idx_step = 0;
		rx_stream_idx = RX_STREAM_1;
		break;
	case MADERA_SLIM2_DAI_ID:
		idx = 1;

		tx_porth = tx_porth2;
		tx_handles = tx_handles2;
		tx_chcnt = ARRAY_SIZE(tx_porth2);
		tx_idx_step = 12;
		tx_stream_idx = TX_STREAM_2;

		rx_porth = rx_porth2;
		rx_handles = rx_handles2;
		rx_chcnt = ARRAY_SIZE(rx_porth2);
		rx_idx_step = 4;
		rx_stream_idx = RX_STREAM_2;
		break;
	default:
		dev_err(dai->dev, "set_channel_map unknown dai->id %d\n",
			dai->id);
		return -EINVAL;
	}

	/*
	 * Same reason as with stashed_slim_dev, there is no clever way to link
	 * the codec and the slimbus driver: keep the codec component in the
	 * slimbus device to use it from the slimbus callbacks.
	 */
	slim_set_clientdata(stashed_slim_dev, dai->component);

	if (!slim_logic_addr) {
		ret = madera_slim_get_la(stashed_slim_dev, &slim_logic_addr);
		if (ret) {
			dev_err(dai->dev, "Failed to get logical addr: %d\n",
				ret);
			slim_logic_addr = 0;
			return ret;
		}
	}

	if (rx_num > rx_chcnt)
		rx_num = rx_chcnt;
	if (rx_num > 0)
		rx_chan_map_num[idx] = rx_num;

	if (tx_num > tx_chcnt)
		tx_num = tx_chcnt;
	if (tx_num > 0)
		tx_chan_map_num[idx] = tx_num;

	/* This actually allocates the channel or refcounts it if there... */
	for (i = 0; i < rx_num; i++) {
		slim_get_slaveport(slim_logic_addr, i + rx_idx_step,
				   &rx_porth[i], SLIM_SINK);

		ret = slim_query_ch(stashed_slim_dev, rx_stream_idx + i,
				    &rx_handles[i]);
		if (ret != 0) {
			dev_err(dai->dev, "slim_query_ch() failed: %d\n", ret);
			return ret;
		}

		rx_chan_map_slot[idx][i] = rx_stream_idx + i;
		rx_slot[i] = rx_stream_idx + i;
	}

	for (i = 0; i < tx_num; i++) {
		slim_get_slaveport(slim_logic_addr, i + tx_idx_step,
				   &tx_porth[i], SLIM_SRC);

		ret = slim_query_ch(stashed_slim_dev, tx_stream_idx + i,
				    &tx_handles[i]);
		if (ret != 0) {
			dev_err(dai->dev, "slim_query_ch() failed: %d\n", ret);
			return ret;
		}

		tx_chan_map_slot[idx][i] = tx_stream_idx + i;
		tx_slot[i] = tx_stream_idx + i;
	}

	return 0;
}

static int madera_slim_get_channel_map(struct snd_soc_dai *dai,
				       unsigned int *tx_num,
				       unsigned int *tx_slot,
				       unsigned int *rx_num,
				       unsigned int *rx_slot)
{
	int i, idx;

	switch (dai->id) {
	case MADERA_SLIM1_DAI_ID:
		idx = 0;
		break;
	case MADERA_SLIM2_DAI_ID:
		idx = 1;
		break;
	default:
		dev_err(dai->dev, "get_channel_map unknown dai->id %d\n",
			dai->id);
		return -EINVAL;
	}

	/* Callers use the returned slots: fail until both maps are set */
	if (!rx_chan_map_num[idx] || !tx_chan_map_num[idx])
		return -EINVAL;

	if (rx_num && rx_slot) {
		*rx_num = rx_chan_map_num[idx];
		for (i = 0; i < rx_chan_map_num[idx]; i++)
			rx_slot[i] = rx_chan_map_slot[idx][i];
	}

	if (tx_num && tx_slot) {
		*tx_num = tx_chan_map_num[idx];
		for (i = 0; i < tx_chan_map_num[idx]; i++)
			tx_slot[i] = tx_chan_map_slot[idx][i];
	}

	return 0;
}

static int madera_slim_hw_params(struct snd_pcm_substream *substream,
				 struct snd_pcm_hw_params *params,
				 struct snd_soc_dai *dai)
{
	int width = snd_pcm_format_width(params_format(params));
	int idx = dai->id == MADERA_SLIM2_DAI_ID;
	int ret;

	ret = madera_simple_dai_ops.hw_params(substream, params, dai);
	if (ret)
		return ret;

	rx_samplerate[idx] = params_rate(params);
	rx_sampleszbits[idx] = width < 16 ? 16 : width;

	return 0;
}

static int madera_slim_set_sysclk(struct snd_soc_dai *dai, int clk_id,
				  unsigned int freq, int dir)
{
	return madera_simple_dai_ops.set_sysclk(dai, clk_id, freq, dir);
}

/*
 * No .startup on purpose: these DAIs only sit behind DPCM back ends, and the
 * rate constraint of madera_simple_dai_ops would end up applied to the front
 * end, refusing the rates that the DSP can resample.
 */
const struct snd_soc_dai_ops madera_slim_dai_ops = {
	.hw_params = madera_slim_hw_params,
	.set_sysclk = madera_slim_set_sysclk,
	.set_channel_map = madera_slim_set_channel_map,
	.get_channel_map = madera_slim_get_channel_map,
};
EXPORT_SYMBOL_GPL(madera_slim_dai_ops);

static const struct slim_device_id madera_slim_id[] = {
	{ "madera-slim-audio", 0 },
	{ },
};

static int madera_slim_audio_probe(struct slim_device *slim)
{
	stashed_slim_dev = slim;
	dev_info(&slim->dev, "%s SLIM PROBE\n", __func__);

	return 0;
}

static int madera_slim_device_reset(struct slim_device *slim)
{
	struct snd_soc_component *component;

	component = slim_get_devicedata(slim);
	if (component) {
		dev_info(&slim->dev, "%s handle SLIM RESET\n", __func__);
		snd_soc_card_change_online_state(component->card, 1);
	}

	return 0;
}

static int madera_slim_device_down(struct slim_device *slim)
{
	struct snd_soc_component *component;

	component = slim_get_devicedata(slim);
	if (component) {
		dev_info(&slim->dev, "%s handle SLIM DOWN\n", __func__);
		snd_soc_card_change_online_state(component->card, 0);
	}

	return 0;
}

static struct slim_driver madera_slim_audio = {
	.driver = {
		.name = "madera-slim-audio",
		.owner = THIS_MODULE,
	},
	.probe = madera_slim_audio_probe,
	.id_table = madera_slim_id,
	.reset_device = madera_slim_device_reset,
	.device_down = madera_slim_device_down,
};

static int __init madera_slim_audio_init(void)
{
	return slim_driver_register(&madera_slim_audio);
}
module_init(madera_slim_audio_init);

static void __exit madera_slim_audio_exit(void)
{
	slim_driver_unregister(&madera_slim_audio);
}
module_exit(madera_slim_audio_exit);
