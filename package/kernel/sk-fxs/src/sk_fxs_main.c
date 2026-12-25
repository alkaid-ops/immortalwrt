// SPDX-License-Identifier: GPL-2.0
/*
 * Skyworth SK-D743S (ZX279128S + Si3218x ProSLIC) FXS driver.
 *
 * The ZX279128S TDM engine owns four RX and four TX coherent DMA buffers
 * of 80 rows x 32 bytes (16 timeslots of 16-bit PCM at 8 kHz).  The SLIC
 * is wired to timeslot 0: its transmit and receive words are stored big
 * endian in the TDM buffers, so this driver swaps them to the little
 * endian signed-16 mono frames expected by /dev/en75xx-fxsN.
 *
 * SLIC control uses the board's distributed SSP controller (3-wire
 * register/RAM transport) and the ProSLIC API with the Si3218x preset
 * table extracted from the stock usrline_si.ko.  TDM/PCLK/FSYNC must be
 * running before the ProSLIC is reset and initialized.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fixp-arith.h>
#include <linux/gpio/consumer.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/kfifo.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include "en75xx_voice.h"
#include "en75xx_proslic_fw.h"
#include "si_voice.h"
#include "si_voice_ctrl.h"
#include "proslic.h"
#include "si3218x.h"
#include "si3218x_intf.h"
#include "si3218x_registers.h"

extern proslicPatch si3218xPatchRevALCQC;
extern Si3218x_General_Cfg Si3218x_General_Configuration;

#define SK_TDM_RX_BASE_OFF	0x0
#define SK_TDM_TX_BASE_OFF	0x2880
#define SK_TDM_BUF_STRIDE	0x0a20
#define SK_TDM_BUF_BYTES	0x0a00
#define SK_TDM_BUF_COUNT	4
#define SK_TDM_DMA_SIZE		0x5110
#define SK_TDM_ROWS		80
#define SK_TDM_ROW_BYTES	32
#define SK_TDM_SLOT0_OFF	0
#define SK_TDM_TS_MASK		0xffffffff
#define SK_FRAME_BYTES		EN75XX_VOICE_FRAME_BYTES
#define SK_FRAME_SAMPLES	EN75XX_VOICE_FRAME_SAMPLES
#define SK_FIFO_FRAMES		8
#define SK_FIFO_BYTES		(SK_FIFO_FRAMES * SK_FRAME_BYTES)

/* Legacy bring-up resources (used only when the DTS node is absent). */
#define SK_LEGACY_PINMUX		0x94200004
#define SK_LEGACY_TOPCRM	0x94000000
#define SK_LEGACY_LSP1		0x9a100000
#define SK_LEGACY_SSP		0x9a105000
#define SK_LEGACY_TDM		0x9a106000
#define SK_LEGACY_GPIO0		0x94407000

#define SK_SLIC_CS_MASK		(3u << 22)
#define SK_SLIC_CS_SELECT	0u

#define SK_RAM_WAIT_REG		4
#define SK_RAM_ADDR_HI_REG	5
#define SK_RAM_CW_RD		0x60
#define SK_RAM_CW_WR		0x20
#define SK_RAM_CW_BCAST		0x80
#define SK_RAM_BCAST		0xff
#define SK_RAM_HIGH(addr)	(((addr) >> 3) & 0xe0)
#define SK_RAM_WAIT_TRIES	100

#define SK_TONE_MAX_HZ		3400
#define SK_TONE_TWOPI		256000
#define SK_TONE_AMP_0DBM	46684600
#define SK_RAM_MASK		0x1fffffff

struct sk_fxs {
	struct device *dev;
	bool legacy;
	int irq;

	void __iomem *pinmux;
	void __iomem *lsp1;
	void __iomem *ssp;
	void __iomem *tdm;
	void __iomem *gpio0;
	struct gpio_desc *reset_gpio;
	struct clk *clks[4];

	void *dma_virt;
	dma_addr_t dma_phys;

	struct mutex io_lock;		/* SSP transactions */
	struct mutex linefeed_lock;	/* SLIC linefeed transitions */
	struct mutex tone_lock;		/* SLIC tone setup/start */
	spinlock_t pcm_lock;		/* ring/fifo state, IRQ vs char dev */

	struct kfifo rx_fifo;
	struct kfifo tx_fifo;
	wait_queue_head_t rx_wait;
	wait_queue_head_t tx_wait;
	bool active;
	bool rx_streaming;
	bool tx_streaming;
	u32 rx_idx;
	u32 tx_idx;
	u64 rx_bytes;
	u64 tx_bytes;
	u64 rx_overruns;
	u64 tx_underruns;
	u64 dma_errors;
	atomic_t irq_count;
	u32 last_int_status;

	SiVoiceControlInterfaceType ctrl;
	SiVoiceDeviceType *device;
	SiVoiceChanType_ptr channel;
	SiVoiceChanType_ptr chans[1];
	struct en75xx_proslic_fw fw;
	struct en75xx_pcm pcm;
	struct en75xx_voice_line *voice_line;

	struct delayed_work hook_work;
	struct delayed_work ring_work;
	unsigned int ring_on_ms;
	unsigned int ring_off_ms;
	bool ring_enabled;
	bool ring_phase;
	bool cid_busy;		/* FSK CID in progress; defer ring transitions */
	bool last_hook;
	bool hook_candidate;
	u8 hook_stable_count;
	bool init_done;
	bool irq_requested;
};

static struct platform_device *sk_legacy_pdev;
static bool legacy;
module_param(legacy, bool, 0444);
MODULE_PARM_DESC(legacy, "bind to hard-coded SK-D743S resources (no DTS node)");

static bool digital_loopback;
module_param(digital_loopback, bool, 0444);
MODULE_PARM_DESC(digital_loopback, "enable ProSLIC digital PCM loopback for bring-up tests");


/* The ProSLIC counts its PCM start bit one PCLK after the TDM frame start. */
static int slot_adj;
module_param(slot_adj, int, 0444);
MODULE_PARM_DESC(slot_adj, "additional PCLK bit offset for ProSLIC PCM timeslots");

static const char * const sk_clk_names[] = {
	"lsp1_pclk", "lsp1_aclk", "lsp1_25m", "lsp1_49m",
};

/* ------------------------------------------------------------------ */
/* TDM hardware                                                        */
/* ------------------------------------------------------------------ */

static inline void sk_tdm_rmw_or(struct sk_fxs *s, int off, u32 bits)
{
	u32 v = readl(s->tdm + off);

	writel(v | bits, s->tdm + off);
}

static inline void sk_tdm_rmw_clear(struct sk_fxs *s, int off, u32 bits)
{
	u32 v = readl(s->tdm + off);

	writel(v & ~bits, s->tdm + off);
}

static void sk_tdm_fill_silence(struct sk_fxs *s, unsigned int idx)
{
	u8 *txb = (u8 *)s->dma_virt + SK_TDM_TX_BASE_OFF +
		  idx * SK_TDM_BUF_STRIDE;
	int r;

	for (r = 0; r < SK_TDM_ROWS; r++) {
		txb[r * SK_TDM_ROW_BYTES] = 0;
		txb[r * SK_TDM_ROW_BYTES + 1] = 0;
	}
}

/* Fill the next TX buffer with one 10ms frame of little-endian s16 audio. */
static void sk_tdm_fill_tx(struct sk_fxs *s, unsigned int idx)
{
	u8 *txb = (u8 *)s->dma_virt + SK_TDM_TX_BASE_OFF +
		  idx * SK_TDM_BUF_STRIDE;
	u8 frame[SK_FRAME_BYTES];
	unsigned int len, copied = 0;
	const s16 *samples;
	int r;

	spin_lock(&s->pcm_lock);
	len = kfifo_len(&s->tx_fifo);
	if (len >= SK_FRAME_BYTES) {
		copied = kfifo_out(&s->tx_fifo, frame, SK_FRAME_BYTES);
	} else if (len) {
		copied = kfifo_out(&s->tx_fifo, frame, len & ~1u);
	}
	s->tx_bytes += copied;
	if (copied < SK_FRAME_BYTES) {
		memset(frame + copied, 0, SK_FRAME_BYTES - copied);
		if (s->active && s->tx_streaming)
			s->tx_underruns++;
	}
	spin_unlock(&s->pcm_lock);

	samples = (const s16 *)frame;
	for (r = 0; r < SK_TDM_ROWS; r++) {
		u16 v = (u16)samples[r];

		txb[r * SK_TDM_ROW_BYTES] = v >> 8;
		txb[r * SK_TDM_ROW_BYTES + 1] = v & 0xff;
	}
}

/* Read one completed RX buffer and queue one 10ms little-endian s16 frame. */
static void sk_tdm_capture_rx(struct sk_fxs *s, unsigned int idx)
{
	const u8 *rxb = (const u8 *)s->dma_virt + SK_TDM_RX_BASE_OFF +
			idx * SK_TDM_BUF_STRIDE;
	u8 frame[SK_FRAME_BYTES];
	s16 *samples = (s16 *)frame;
	int r;

	if (!READ_ONCE(s->active))
		return;

	for (r = 0; r < SK_TDM_ROWS; r++) {
		u16 v = ((u16)rxb[r * SK_TDM_ROW_BYTES] << 8) |
			rxb[r * SK_TDM_ROW_BYTES + 1];

		samples[r] = (s16)v;
	}

	spin_lock(&s->pcm_lock);
	if (kfifo_avail(&s->rx_fifo) >= SK_FRAME_BYTES) {
		kfifo_in(&s->rx_fifo, frame, SK_FRAME_BYTES);
		s->rx_bytes += SK_FRAME_BYTES;
	} else if (!s->rx_streaming) {
		/* Keep the idle FIFO fresh with the newest frames. */
		u8 drop[SK_FRAME_BYTES];

		kfifo_out(&s->rx_fifo, drop, sizeof(drop));
		kfifo_in(&s->rx_fifo, frame, SK_FRAME_BYTES);
	} else {
		s->rx_overruns++;
	}
	spin_unlock(&s->pcm_lock);
	wake_up_interruptible(&s->rx_wait);
}

static void sk_tdm_wait_dma_idle(struct sk_fxs *s, int off)
{
	int i;

	for (i = 0; i < 1000; i++) {
		if (!(readl(s->tdm + off) & 1))
			return;
		udelay(1);
	}
}

static irqreturn_t sk_tdm_irq(int irq, void *data)
{
	struct sk_fxs *s = data;
	u32 st = readl(s->tdm + 0x20);

	if (!st)
		return IRQ_NONE;

	atomic_inc(&s->irq_count);
	s->last_int_status = st;
	writel(st, s->tdm + 0x20);

	if (st & 0x200) {
		unsigned int next;
		u32 *idxp = (u32 *)((u8 *)s->dma_virt + 0x5104);

		spin_lock(&s->pcm_lock);
		next = (READ_ONCE(*idxp) + 1) & 3;
		spin_unlock(&s->pcm_lock);
		sk_tdm_fill_tx(s, next);
		dma_wmb();
		sk_tdm_wait_dma_idle(s, 0x60);
		writel((u32)(s->dma_phys + SK_TDM_TX_BASE_OFF +
			     next * SK_TDM_BUF_STRIDE), s->tdm + 0x58);
		sk_tdm_rmw_or(s, 0x60, 1);
		spin_lock(&s->pcm_lock);
		s->tx_idx = next;
		WRITE_ONCE(*idxp, next);
		spin_unlock(&s->pcm_lock);
		wake_up_interruptible(&s->tx_wait);
	}

	if (st & 0x400) {
		unsigned int done, next;
		u32 *idxp = (u32 *)((u8 *)s->dma_virt + 0x5100);
		u32 *donep = (u32 *)((u8 *)s->dma_virt + 0x5108);

		spin_lock(&s->pcm_lock);
		done = (READ_ONCE(*idxp) - 1) & 3;
		WRITE_ONCE(*donep, done);
		next = (READ_ONCE(*idxp) + 1) & 3;
		spin_unlock(&s->pcm_lock);
		dma_rmb();
		sk_tdm_capture_rx(s, done);
		sk_tdm_wait_dma_idle(s, 0x6c);
		writel((u32)(s->dma_phys + SK_TDM_RX_BASE_OFF +
			     next * SK_TDM_BUF_STRIDE), s->tdm + 0x64);
		sk_tdm_rmw_or(s, 0x6c, 1);
		spin_lock(&s->pcm_lock);
		s->rx_idx = next;
		WRITE_ONCE(*idxp, next);
		spin_unlock(&s->pcm_lock);
	}

	if (st & ~0x600) {
		/* Unexpected status bits are counted as DMA errors. */
		s->dma_errors++;
	}
	return IRQ_HANDLED;
}

static int sk_tdm_hw_setup(struct sk_fxs *s)
{
	void __iomem *T = s->tdm;
	void *dv = s->dma_virt;
	dma_addr_t p = s->dma_phys;
	u32 v;
	int i;

	dev_dbg(s->dev,
		"TDM pre: ver=%08x ctrl=%08x off=%08x txfc=%08x rxfc=%08x inten=%08x intst=%08x proc=%08x\n",
		readl(T + 0x00), readl(T + 0x04), readl(T + 0x08),
		readl(T + 0x0c), readl(T + 0x10), readl(T + 0x1c),
		readl(T + 0x20), readl(T + 0x54));

	if (request_irq(s->irq, sk_tdm_irq, 0, "sk-fxs-tdm", s)) {
		dev_err(s->dev, "request_irq %d failed\n", s->irq);
		return -EINVAL;
	}
	s->irq_requested = true;

	memset(dv, 0, SK_TDM_DMA_SIZE);
	for (i = 0; i < SK_TDM_BUF_COUNT; i++)
		sk_tdm_fill_silence(s, i);
	WRITE_ONCE(*(u32 *)((u8 *)dv + 0x5100), 0);
	WRITE_ONCE(*(u32 *)((u8 *)dv + 0x5104), 0);
	WRITE_ONCE(*(u32 *)((u8 *)dv + 0x5108), 0);

	writel(0, T + 0x54);

	/* LSP1 shared TDM clock toggles from the vendor sequence. */
	v = readl(s->lsp1 + 0x24);
	writel(v & ~0x20u, s->lsp1 + 0x24);
	writel((v & ~0x20u) | 0x20u, s->lsp1 + 0x24);
	writel(v & ~0x10u, s->lsp1 + 0x24);
	writel((v & ~0x10u) | 0x10u, s->lsp1 + 0x24);

	/* Timing/offset: 80 rows x 16 16-bit slots, 8 kHz frame sync. */
	writel(0, T + 0x04);
	sk_tdm_rmw_clear(s, 0x04, (1u << 22) | (1u << 20) | (1u << 19));
	sk_tdm_rmw_or(s, 0x04, (1u << 21) | 0xf80u | 3u);
	writel(0, T + 0x08);
	sk_tdm_rmw_or(s, 0x08, 0x10000);
	sk_tdm_rmw_or(s, 0x08, 1);

	writel(SK_TDM_TS_MASK, T + 0x44);
	writel(0, T + 0x48);
	writel(0, T + 0x4c);
	writel(0, T + 0x50);
	writel(0x1e, T + 0x0c);
	writel(0x1e, T + 0x10);
	/* 0x27f = (0xa00 / 4) - 1: one 10ms frame in 32-bit words. */
	writel(0x27f, T + 0x5c);
	writel(0x27f, T + 0x68);

	/* Prime the two-deep DMA queue: start buffer 0, queue buffer 1. */
	writel((u32)(p + SK_TDM_TX_BASE_OFF), T + 0x58);
	sk_tdm_rmw_or(s, 0x60, 1);
	writel((u32)(p + SK_TDM_RX_BASE_OFF), T + 0x64);
	sk_tdm_rmw_or(s, 0x6c, 1);

	s->tx_idx = 1;
	WRITE_ONCE(*(u32 *)((u8 *)dv + 0x5104), 1);
	writel((u32)(p + SK_TDM_TX_BASE_OFF + SK_TDM_BUF_STRIDE),
	       T + 0x58);
	sk_tdm_rmw_or(s, 0x60, 1);

	s->rx_idx = 1;
	WRITE_ONCE(*(u32 *)((u8 *)dv + 0x5100), 1);
	writel((u32)(p + SK_TDM_RX_BASE_OFF + SK_TDM_BUF_STRIDE),
	       T + 0x64);
	sk_tdm_rmw_or(s, 0x6c, 1);

	writel(0x1fc0, T + 0x1c);
	writel(0xffffffff, T + 0x20);
	writel(0x1fc0, T + 0x1c);
	writel(0xffffffff, T + 0x20);
	sk_tdm_rmw_or(s, 0x54, 7);

	dev_info(s->dev,
		 "TDM ready: ctrl=%08x off=%08x txfc=%08x rxfc=%08x inten=%08x proc=%08x irq=%d\n",
		 readl(T + 0x04), readl(T + 0x08), readl(T + 0x0c),
		 readl(T + 0x10), readl(T + 0x1c), readl(T + 0x54), s->irq);
	return 0;
}

static void sk_tdm_hw_stop(struct sk_fxs *s)
{
	writel(0, s->tdm + 0x54);
	writel(0, s->tdm + 0x1c);
	writel(0xffffffff, s->tdm + 0x20);
	writel(0, s->tdm + 0x60);
	writel(0, s->tdm + 0x6c);
}

/* ------------------------------------------------------------------ */
/* SSP / ProSLIC control                                               */
/* ------------------------------------------------------------------ */

static const u8 sk_chan_addr[32] = {
	0x00, 0x10, 0x08, 0x18, 0x04, 0x14, 0x0c, 0x1c,
	0x02, 0x12, 0x0a, 0x1a, 0x06, 0x16, 0x0e, 0x1e,
	0x01, 0x11, 0x09, 0x19, 0x05, 0x15, 0x0d, 0x1d,
	0x03, 0x13, 0x0b, 0x1b, 0x07, 0x17, 0x0f, 0x1f,
};

static void sk_slic_cs_set(struct sk_fxs *s, u32 cs)
{
	u32 v = readl(s->lsp1 + 0x14);
	u32 nv = (v & ~SK_SLIC_CS_MASK) | ((cs & 3) << 22);

	if (nv != v)
		writel(nv, s->lsp1 + 0x14);
}

static int sk_ssp_wait_status(struct sk_fxs *s, u32 mask, bool want_set)
{
	int i;

	for (i = 0; i < 5000; i++) {
		u32 st = readl(s->ssp + 0x14);

		if (want_set ? (st & mask) : !(st & mask))
			return 0;
		udelay(1);
	}
	return -ETIMEDOUT;
}

/* Caller holds io_lock. */
static int sk_ssp_xfer_byte_unlocked(struct sk_fxs *s, u8 tx, u8 *rx)
{
	u32 st;

	if (sk_ssp_wait_status(s, 0x8, true))
		return -ETIMEDOUT;
	writel(tx, s->ssp + 0x0c);
	if (sk_ssp_wait_status(s, 0x10, false))
		return -ETIMEDOUT;
	st = readl(s->ssp + 0x0c);
	if (rx)
		*rx = st & 0xff;
	udelay(2);
	return 0;
}

static int sk_reg_write_unlocked(struct sk_fxs *s, u8 channel, u8 reg,
				 u8 data)
{
	u8 cmd;
	u8 rx;

	if (channel == SK_RAM_BCAST)
		cmd = SK_RAM_CW_BCAST | SK_RAM_CW_WR;
	else if (channel < ARRAY_SIZE(sk_chan_addr))
		cmd = SK_RAM_CW_WR | sk_chan_addr[channel];
	else
		return -EINVAL;

	sk_slic_cs_set(s, SK_SLIC_CS_SELECT);
	if (sk_ssp_xfer_byte_unlocked(s, cmd, &rx) ||
	    sk_ssp_xfer_byte_unlocked(s, reg, &rx) ||
	    sk_ssp_xfer_byte_unlocked(s, data, &rx))
		return -EIO;
	return 0;
}

static int sk_reg_read_unlocked(struct sk_fxs *s, u8 channel, u8 reg,
				u8 *val)
{
	u8 cmd;
	u8 rx;
	int ret;

	if (channel >= ARRAY_SIZE(sk_chan_addr))
		return -EINVAL;
	cmd = SK_RAM_CW_RD | sk_chan_addr[channel];
	sk_slic_cs_set(s, SK_SLIC_CS_SELECT);
	ret = sk_ssp_xfer_byte_unlocked(s, cmd, &rx);
	if (!ret)
		ret = sk_ssp_xfer_byte_unlocked(s, reg, &rx);
	if (!ret)
		ret = sk_ssp_xfer_byte_unlocked(s, 0x00, &rx);
	if (ret)
		return -EIO;
	*val = rx;
	return 0;
}

static int sk_reg_write(struct sk_fxs *s, u8 channel, u8 reg, u8 data)
{
	int ret;

	mutex_lock(&s->io_lock);
	ret = sk_reg_write_unlocked(s, channel, reg, data);
	mutex_unlock(&s->io_lock);
	return ret;
}

static int sk_reg_read(struct sk_fxs *s, u8 channel, u8 reg, u8 *val)
{
	int ret;

	mutex_lock(&s->io_lock);
	ret = sk_reg_read_unlocked(s, channel, reg, val);
	mutex_unlock(&s->io_lock);
	return ret;
}

/* ProSLIC API callbacks (channel addressing and error codes). */
static int sk_ctrl_write_reg(void *ctrl, uInt8 channel, uInt8 reg, uInt8 data)
{
	struct sk_fxs *s = ctrl;

	return sk_reg_write(s, channel, reg, data) ? RC_SPI_FAIL : RC_NONE;
}

static uInt8 sk_ctrl_read_reg(void *ctrl, uInt8 channel, uInt8 reg)
{
	struct sk_fxs *s = ctrl;
	u8 val = 0xff;

	if (sk_reg_read(s, channel, reg, &val))
		return 0xff;
	return val;
}

static int sk_ram_wait_unlocked(struct sk_fxs *s, u8 channel)
{
	unsigned int tries = SK_RAM_WAIT_TRIES;

	while (tries--) {
		u8 stat;

		if (sk_reg_read_unlocked(s, channel, SK_RAM_WAIT_REG, &stat))
			return -EIO;
		if (!(stat & 1))
			return 0;
		usleep_range(1000, 2000);
	}
	return -ETIMEDOUT;
}

static int sk_ctrl_write_ram(void *ctrl, uInt8 channel, uInt16 addr,
			     ramData data)
{
	struct sk_fxs *s = ctrl;
	ramData value = data;
	int ret;

	mutex_lock(&s->io_lock);
	ret = sk_ram_wait_unlocked(s, channel);
	if (ret)
		goto out;
	if (sk_reg_write_unlocked(s, channel, SK_RAM_ADDR_HI_REG,
				  SK_RAM_HIGH(addr)) ||
	    sk_reg_write_unlocked(s, channel, 6, (u8)(value << 3)))
		goto ioerr;
	value >>= 5;
	if (sk_reg_write_unlocked(s, channel, 7, value & 0xff))
		goto ioerr;
	value >>= 8;
	if (sk_reg_write_unlocked(s, channel, 8, value & 0xff))
		goto ioerr;
	value >>= 8;
	if (sk_reg_write_unlocked(s, channel, 9, value & 0xff) ||
	    sk_reg_write_unlocked(s, channel, 10, addr & 0xff))
		goto ioerr;
	ret = sk_ram_wait_unlocked(s, channel);
	goto out;

ioerr:
	ret = -EIO;
out:
	mutex_unlock(&s->io_lock);
	return ret ? RC_SPI_FAIL : RC_NONE;
}

static ramData sk_ctrl_read_ram(void *ctrl, uInt8 channel, uInt16 addr)
{
	struct sk_fxs *s = ctrl;
	ramData data = 0;
	u8 d0, d1, d2, d3;
	int ret;

	mutex_lock(&s->io_lock);
	ret = sk_ram_wait_unlocked(s, channel);
	if (ret)
		goto out;
	if (sk_reg_write_unlocked(s, channel, SK_RAM_ADDR_HI_REG,
				  SK_RAM_HIGH(addr)) ||
	    sk_reg_write_unlocked(s, channel, 10, addr & 0xff))
		goto out;
	ret = sk_ram_wait_unlocked(s, channel);
	if (ret)
		goto out;
	if (sk_reg_read_unlocked(s, channel, 6, &d0) ||
	    sk_reg_read_unlocked(s, channel, 7, &d1) ||
	    sk_reg_read_unlocked(s, channel, 8, &d2) ||
	    sk_reg_read_unlocked(s, channel, 9, &d3))
		goto out;
	data = ((ramData)d3 << 24) | ((ramData)d2 << 16) |
	       ((ramData)d1 << 8) | d0;
	data >>= 3;
out:
	mutex_unlock(&s->io_lock);
	return data;
}

static void sk_set_reset_line(struct sk_fxs *s, bool asserted)
{
	if (s->reset_gpio) {
		gpiod_set_value_cansleep(s->reset_gpio, asserted);
		return;
	}
	if (s->gpio0) {
		/* Physical low asserts the SLIC reset. */
		if (asserted)
			writel(1u << 13, s->gpio0 + 0x1c);
		else
			writel(1u << 13, s->gpio0 + 0x18);
	}
}

static int sk_ctrl_reset(void *ctrl, int in_reset)
{
	struct sk_fxs *s = ctrl;

	sk_set_reset_line(s, !!in_reset);
	return RC_NONE;
}

static int sk_ctrl_delay(void *timer, int ms)
{
	if (ms <= 0)
		return RC_NONE;
	if (ms < 20)
		usleep_range(ms * 1000, ms * 1000 + 1000);
	else
		msleep(ms);
	return RC_NONE;
}

static int sk_ctrl_read_hook(struct sk_fxs *s, u8 *hook)
{
	u8 val;
	int ret;

	ret = sk_reg_read(s, 0, PROSLIC_REG_LCRRTP, &val);
	if (ret)
		return ret;
	*hook = (val & 2) ? 1 : 0;
	return 0;
}

/* ------------------------------------------------------------------ */
/* SLIC line operations                                                */
/* ------------------------------------------------------------------ */

static int sk_linefeed_raw(struct sk_fxs *s, u8 lf)
{
	u8 state, irq, irqen1 = Si3218x_General_Configuration.irqen1;
	int ret;

	mutex_lock(&s->linefeed_lock);
	if (lf == LF_RINGING) {
		if (sk_reg_read(s, 0, PROSLIC_REG_LINEFEED, &state)) {
			ret = -EIO;
			goto out;
		}
		if ((state & 0xf) == LF_RINGING) {
			ret = 0;
			goto out;
		}
		if (irqen1 & 0x80) {
			if (sk_reg_read(s, 0, PROSLIC_REG_IRQEN1, &irq)) {
				ret = -EIO;
				goto out;
			}
			if (sk_reg_write(s, 0, PROSLIC_REG_IRQEN1,
					 irq & ~0x80)) {
				ret = -EIO;
				goto out;
			}
		}
		ret = sk_reg_write(s, 0, PROSLIC_REG_LINEFEED, lf) ?
		      -EIO : 0;
		goto out;
	}

	/* Outside ringing, match ProSLIC_SetLinefeedStatus()' sequence. */
	{
		u8 autord;
		int err;

		if (sk_reg_read(s, 0, PROSLIC_REG_AUTORD, &autord)) {
			ret = -EIO;
			goto out;
		}
		if (sk_reg_write(s, 0, PROSLIC_REG_AUTORD,
				 autord & 0xfb)) {
			ret = -EIO;
			goto out;
		}
		if (sk_reg_read(s, 0, PROSLIC_REG_LINEFEED, &state)) {
			ret = -EIO;
			goto restore_autord;
		}
		if ((state & 0xf0) == (LF_RINGING << 4) &&
		    (state & 0xf) != LF_RINGING) {
			ret = -EAGAIN;
		} else {
			ret = sk_reg_write(s, 0, PROSLIC_REG_LINEFEED, lf) ?
			      -EIO : 0;
		}
restore_autord:
		err = sk_reg_write(s, 0, PROSLIC_REG_AUTORD, autord);
		if (!ret && err)
			ret = -EIO;
		if (ret != -EAGAIN && (irqen1 & 0x80)) {
			err = sk_reg_write(s, 0, PROSLIC_REG_IRQEN1, irqen1);
			if (!ret && err)
				ret = -EIO;
		}
		if (err && !ret)
			ret = -EIO;
	}
out:
	mutex_unlock(&s->linefeed_lock);
	return ret;
}

static int sk_get_hook(void *priv)
{
	struct sk_fxs *s = priv;
	u8 hook;
	int ret;

	ret = sk_ctrl_read_hook(s, &hook);
	return ret ? ret : hook;
}

static int sk_set_linefeed(void *priv, enum en75xx_voice_linefeed state)
{
	struct sk_fxs *s = priv;
	u8 lf;

	switch (state) {
	case EN75XX_VOICE_LINEFEED_OPEN:
		lf = LF_OPEN;
		break;
	case EN75XX_VOICE_LINEFEED_STANDBY:
		lf = LF_FWD_OHT;
		break;
	case EN75XX_VOICE_LINEFEED_ACTIVE:
		lf = LF_FWD_ACTIVE;
		break;
	case EN75XX_VOICE_LINEFEED_REVERSE:
		lf = LF_REV_ACTIVE;
		break;
	case EN75XX_VOICE_LINEFEED_REVERSE_STANDBY:
		lf = LF_REV_OHT;
		break;
	default:
		return -EINVAL;
	}
	return sk_linefeed_raw(s, lf);
}

static void sk_ring_work(struct work_struct *work)
{
	struct sk_fxs *s = container_of(to_delayed_work(work),
					struct sk_fxs, ring_work);
	bool next_phase;
	unsigned int delay;
	int ret;

	if (!READ_ONCE(s->ring_enabled))
		return;

	if (READ_ONCE(s->cid_busy)) {
		mod_delayed_work(system_wq, &s->ring_work,
				 msecs_to_jiffies(10));
		return;
	}

	next_phase = !s->ring_phase;
	if (next_phase) {
		ret = sk_linefeed_raw(s, LF_RINGING);
		delay = s->ring_on_ms;
	} else {
		ret = sk_linefeed_raw(s, LF_FWD_ACTIVE);
		delay = s->ring_off_ms;
	}
	if (ret) {
		dev_warn_ratelimited(s->dev,
				     "ring cadence transition failed: %d\n",
				     ret);
		delay = 20;
	} else {
		s->ring_phase = next_phase;
	}
	mod_delayed_work(system_wq, &s->ring_work,
			 max_t(unsigned long, 1, msecs_to_jiffies(delay)));
}

static int sk_ring(void *priv, bool enable, unsigned int on_ms,
		   unsigned int off_ms)
{
	struct sk_fxs *s = priv;
	int ret;

	WRITE_ONCE(s->ring_enabled, false);
	cancel_delayed_work_sync(&s->ring_work);
	if (!enable) {
		ret = sk_linefeed_raw(s, LF_FWD_ACTIVE);
		if (ret)
			return ret;
		s->ring_phase = false;
		return 0;
	}

	s->ring_on_ms = on_ms ? on_ms : 1000;
	s->ring_off_ms = off_ms ? off_ms : 4000;
	ret = sk_linefeed_raw(s, LF_RINGING);
	if (ret)
		return ret;
	s->ring_phase = true;
	WRITE_ONCE(s->ring_enabled, true);
	mod_delayed_work(system_wq, &s->ring_work,
			 msecs_to_jiffies(s->ring_on_ms));
	return 0;
}

static u32 sk_osc_freq(unsigned int hz)
{
	s32 c = fixp_cos32_rad(hz * 32, SK_TONE_TWOPI);

	return (u32)(DIV_ROUND_CLOSEST(c / 16, 65536) * 65536) & SK_RAM_MASK;
}

static u32 sk_db_to_gain(int level_dbm)
{
	static const u32 per_10db[5] = {
		0x40000000, 0x143d1362, 0x06666666, 0x02061b8a, 0x00a3d70a,
	};
	static const u32 per_1db[10] = {
		0x40000000, 0x390a4160, 0x32d64618, 0x2d4efbd6, 0x28619aea,
		0x23fd6678, 0x2013739e, 0x1c9676c7, 0x197a967f, 0x16b54338,
	};
	unsigned int n = -clamp(level_dbm, -49, 0);

	return (u32)(((u64)per_10db[n / 10] * per_1db[n % 10]) >> 30);
}

static u32 sk_osc_amp(unsigned int hz, int level_dbm)
{
	u32 sin_half = fixp_sin32_rad(hz * 16, SK_TONE_TWOPI);
	u32 cos_half = fixp_cos32_rad(hz * 16, SK_TONE_TWOPI);
	u64 amp;

	amp = ((u64)SK_TONE_AMP_0DBM * sk_db_to_gain(level_dbm)) >> 30;
	amp *= sin_half;
	do_div(amp, cos_half);
	return (DIV_ROUND_CLOSEST((u32)amp, 4096) * 4096) & SK_RAM_MASK;
}

static u16 sk_tone_ticks(unsigned int ms)
{
	return min_t(unsigned int, ms, 8191) * 8;
}

static void sk_osc_setup(Oscillator_Cfg *osc, unsigned int hz, int level_dbm,
			 u16 on, u16 off)
{
	osc->freq = sk_osc_freq(hz);
	osc->amp = sk_osc_amp(hz, level_dbm);
	osc->phas = 0;
	osc->talo = on & 0xff;
	osc->tahi = on >> 8;
	osc->tilo = off & 0xff;
	osc->tihi = off >> 8;
}

static int sk_set_tone(void *priv, const struct en75xx_voice_tone *tone)
{
	struct sk_fxs *s = priv;
	ProSLIC_Tone_Cfg cfg = {};
	u16 on, off;
	int ret = 0;

	if (tone->freq1_hz > SK_TONE_MAX_HZ ||
	    tone->freq2_hz > SK_TONE_MAX_HZ ||
	    tone->level_dbm > 0 || tone->level_dbm < -49 ||
	    tone->on_ms > 8191 || tone->off_ms > 8191 || tone->reserved)
		return -EINVAL;

	mutex_lock(&s->tone_lock);
	if (ProSLIC_ToneGenStop(s->channel) != RC_NONE) {
		ret = -EIO;
		goto out;
	}
	if (!tone->freq1_hz && !tone->freq2_hz)
		goto out;

	on = sk_tone_ticks(tone->on_ms);
	off = sk_tone_ticks(tone->off_ms);
	if (tone->freq1_hz) {
		sk_osc_setup(&cfg.osc1, tone->freq1_hz, tone->level_dbm,
			     on, off);
		/* 0x22: route oscillator to the line only, not PCM TX. */
		cfg.omode |= 0x02;
	}
	if (tone->freq2_hz) {
		sk_osc_setup(&cfg.osc2, tone->freq2_hz, tone->level_dbm,
			     on, off);
		cfg.omode |= 0x20;
	}
	if (ProSLIC_ToneGenSetupPtr(s->channel, &cfg) != RC_NONE ||
	    ProSLIC_ToneGenStart(s->channel, on != 0) != RC_NONE)
		ret = -EIO;
out:
	mutex_unlock(&s->tone_lock);
	return ret;
}

static int sk_get_faults(void *priv, u32 *faults)
{
	struct sk_fxs *s = priv;
	int error = 0;

	SiVoice_getErrorFlag(s->channel, &error);
	*faults = error;
	return 0;
}

/* ------------------------------------------------------------------ */
/* FSK Caller ID (Type 1, on-hook)                                     */
/* ------------------------------------------------------------------ */

/* Stock Si3218x preset: Bell 202 (Telcordia GR-30 / China). */
static ProSLIC_FSK_Cfg sk_cid_fsk_bell202 = {
	.fsk = { 0x2232000, 0x77C2000 },
	.fskamp = { 0x3C0000, 0x200000 },
	.fskfreq = { 0x6B60000, 0x79C0000 },
	.eightBit = 0,
	.fskdepth = 0,
};

/* ETSI EN 300 659-1 / BT SIN 227: ITU-T V.23 (1300/2100 Hz). */
static ProSLIC_FSK_Cfg sk_cid_fsk_v23 = {
	.fsk = { 0x26E4000, 0x694C000 },
	.fskamp = { 0x14C000, 0xCA000 },
	.fskfreq = { 0x6D20000, 0x78B0000 },
	.eightBit = 0,
	.fskdepth = 0,
};

static size_t sk_cid_build_mdmf(const struct en75xx_voice_cid *cid,
				u8 *msg, size_t max)
{
	u8 params[96];
	size_t plen = 0, nlen, namelen;
	char dt[9];
	unsigned int i;
	unsigned int sum;

	nlen = strnlen(cid->number, sizeof(cid->number));
	namelen = strnlen(cid->name, sizeof(cid->name));
	if (nlen > 20)
		nlen = 20;
	if (namelen > 30)
		namelen = 30;

	scnprintf(dt, sizeof(dt), "%02u%02u%02u%02u",
		  cid->month, cid->day, cid->hour, cid->minute);
	params[plen++] = 0x01;
	params[plen++] = 0x08;
	for (i = 0; i < 8; i++)
		params[plen++] = dt[i];

	if (!nlen) {
		params[plen++] = 0x04;
		params[plen++] = 0x01;
		params[plen++] = 'O';
	} else {
		params[plen++] = 0x02;
		params[plen++] = nlen;
		memcpy(params + plen, cid->number, nlen);
		plen += nlen;
	}

	if (!namelen) {
		params[plen++] = 0x08;
		params[plen++] = 0x01;
		params[plen++] = 'O';
	} else {
		params[plen++] = 0x07;
		params[plen++] = namelen;
		memcpy(params + plen, cid->name, namelen);
		plen += namelen;
	}

	if (plen > 255 || 3 + plen > max)
		return 0;

	msg[0] = 0x80;
	msg[1] = (u8)plen;
	memcpy(msg + 2, params, plen);
	sum = 0x80 + plen;
	for (i = 0; i < plen; i++)
		sum += params[i];
	msg[2 + plen] = (u8)(256 - (sum & 0xff));
	return 3 + plen;
}

static size_t sk_cid_build_sdmf(const struct en75xx_voice_cid *cid,
				u8 *msg, size_t max)
{
	char dt[9];
	size_t nlen, dlen, i;
	unsigned int sum;

	nlen = strnlen(cid->number, sizeof(cid->number));
	if (nlen > 20)
		nlen = 20;
	scnprintf(dt, sizeof(dt), "%02u%02u%02u%02u",
		  cid->month, cid->day, cid->hour, cid->minute);
	dlen = 8 + (nlen ? nlen : 1);
	if (dlen > 255 || 3 + dlen > max)
		return 0;

	msg[0] = 0x04;
	msg[1] = (u8)dlen;
	memcpy(msg + 2, dt, 8);
	if (nlen)
		memcpy(msg + 10, cid->number, nlen);
	else
		msg[10] = 'O';
	sum = 0x04 + dlen;
	for (i = 0; i < dlen; i++)
		sum += msg[2 + i];
	msg[2 + dlen] = (u8)(256 - (sum & 0xff));
	return 3 + dlen;
}

static void sk_cid_push_bit(u8 *out, size_t *bitpos, unsigned int bit)
{
	size_t byte = *bitpos >> 3;
	u8 mask = 1u << (*bitpos & 7);

	if (bit)
		out[byte] |= mask;
	else
		out[byte] &= ~mask;
	(*bitpos)++;
}

static void sk_cid_push_async(u8 *out, size_t *bitpos, u8 byte)
{
	int i;

	sk_cid_push_bit(out, bitpos, 0);	/* start */
	for (i = 0; i < 8; i++)
		sk_cid_push_bit(out, bitpos, (byte >> i) & 1);
	sk_cid_push_bit(out, bitpos, 1);	/* stop */
}

static size_t sk_cid_build_stream(const u8 *msg, size_t mlen,
				  const struct en75xx_voice_cid *cid,
				  u8 *out, size_t outsz)
{
	size_t bits = 0;
	size_t nbits = cid->seizure_bits + cid->mark_bits +
		       mlen * 10 + cid->tail_mark_bits;
	unsigned int i;

	if ((nbits + 7) / 8 > outsz)
		return 0;
	memset(out, 0, outsz);

	for (i = 0; i < cid->seizure_bits; i++)
		sk_cid_push_bit(out, &bits, i & 1);
	for (i = 0; i < cid->mark_bits; i++)
		sk_cid_push_bit(out, &bits, 1);
	for (i = 0; i < mlen; i++)
		sk_cid_push_async(out, &bits, msg[i]);
	for (i = 0; i < cid->tail_mark_bits; i++)
		sk_cid_push_bit(out, &bits, 1);
	while (bits & 7)
		sk_cid_push_bit(out, &bits, 1);
	return bits >> 3;
}

static int sk_fsk_wait_buffer(struct sk_fxs *s)
{
	unsigned long deadline = jiffies + msecs_to_jiffies(1500);

	for (;;) {
		u8 avail = 0;
		int ret;

		ret = ProSLIC_CheckCIDBuffer(s->channel, &avail);
		if (ret != RC_NONE)
			return -EIO;
		if (avail)
			return 0;
		if (time_after(jiffies, deadline))
			return -ETIMEDOUT;
		usleep_range(500, 1000);
	}
}

static int sk_fsk_send_stream(struct sk_fxs *s, const u8 *data, size_t len,
			      bool ignore_hook)
{
	size_t sent, chunk;
	u8 avail;
	int ret;

	if (!len)
		return -EINVAL;

	ProSLIC_CheckCIDBuffer(s->channel, &avail);

	chunk = min_t(size_t, len, 8);
	if (ProSLIC_SendCID(s->channel, (uInt8 *)data, chunk) != RC_NONE)
		return -EIO;
	sent = chunk;

	while (sent < len) {
		ret = sk_fsk_wait_buffer(s);
		if (ret)
			return ret;
		if (!ignore_hook) {
			ret = sk_get_hook(s);
			if (ret)
				return ret < 0 ? ret : -EBUSY;
		}
		chunk = min_t(size_t, len - sent, 7);
		if (ProSLIC_SendCID(s->channel, (uInt8 *)(data + sent),
				    chunk) != RC_NONE)
			return -EIO;
		sent += chunk;
	}

	ret = sk_fsk_wait_buffer(s);
	if (ret)
		return ret;
	usleep_range(10000, 12000);
	return 0;
}

static int sk_send_cid(void *priv, const struct en75xx_voice_cid *cid)
{
	struct sk_fxs *s = priv;
	u8 msg[96], stream[320];
	size_t mlen, slen;
	u8 omode, irqen1, avail, lfstate;
	u8 target_lf;
	ProSLIC_FSK_Cfg *fsk;
	int hook, ret;

	if (sk_reg_read(s, 0, PROSLIC_REG_LINEFEED, &lfstate))
		return -EIO;
	if ((lfstate & 0xf) == LF_RINGING)
		return -EBUSY;
	if (!(cid->flags & EN75XX_VOICE_CID_F_IGNORE_HOOK)) {
		hook = sk_get_hook(s);
		if (hook < 0)
			return hook;
		if (hook)
			return -EBUSY;
	}

	if (cid->format == EN75XX_VOICE_CID_FMT_SDMF)
		mlen = sk_cid_build_sdmf(cid, msg, sizeof(msg));
	else
		mlen = sk_cid_build_mdmf(cid, msg, sizeof(msg));
	if (!mlen)
		return -EINVAL;
	slen = sk_cid_build_stream(msg, mlen, cid, stream, sizeof(stream));
	if (!slen)
		return -EINVAL;
	fsk = cid->modulation == EN75XX_VOICE_CID_MOD_V23 ?
	      &sk_cid_fsk_v23 : &sk_cid_fsk_bell202;
	target_lf = cid->linefeed == EN75XX_VOICE_LINEFEED_REVERSE_STANDBY ?
		    LF_REV_OHT : LF_FWD_OHT;

	mutex_lock(&s->tone_lock);
	WRITE_ONCE(s->cid_busy, true);
	ret = sk_linefeed_raw(s, target_lf);
	if (ret)
		goto out;
	if (!(cid->flags & EN75XX_VOICE_CID_F_IGNORE_HOOK)) {
		hook = sk_get_hook(s);
		if (hook) {
			ret = hook < 0 ? hook : -EBUSY;
			goto out;
		}
	}

	if (ProSLIC_FSKSetupPtr(s->channel, fsk) != RC_NONE) {
		ret = -EIO;
		goto out;
	}
	if (sk_reg_read(s, 0, PROSLIC_REG_OMODE, &omode)) {
		ret = -EIO;
		goto out;
	}
	/* Raw 8-bit mode: the bit stream carries its own start/stop bits. */
	omode |= 0x80;
	if (sk_reg_write(s, 0, PROSLIC_REG_OMODE, omode)) {
		ret = -EIO;
		goto out;
	}
	/* The FSK-buffer status bit is only latched while its IRQEN1 mask is
	 * set on this part; enable it for the duration of the transfer. */
	if (sk_reg_read(s, 0, PROSLIC_REG_IRQEN1, &irqen1)) {
		ret = -EIO;
		goto out_restore;
	}
	if (sk_reg_write(s, 0, PROSLIC_REG_IRQEN1, irqen1 | 0x40)) {
		ret = -EIO;
		goto out_restore;
	}

	if (ProSLIC_EnableCID(s->channel) != RC_NONE) {
		ret = -EIO;
		goto out_restore;
	}
	ret = sk_fsk_send_stream(s, stream, slen,
				 cid->flags & EN75XX_VOICE_CID_F_IGNORE_HOOK);
	if (ProSLIC_DisableCID(s->channel) != RC_NONE && !ret)
		ret = -EIO;

out_restore:
	ProSLIC_CheckCIDBuffer(s->channel, &avail);
	if (sk_reg_write(s, 0, PROSLIC_REG_IRQEN1, irqen1) && !ret)
		ret = -EIO;
out:
	WRITE_ONCE(s->cid_busy, false);
	mutex_unlock(&s->tone_lock);
	return ret;
}

static const struct en75xx_voice_slic_ops sk_slic_ops = {
	.get_hook = sk_get_hook,
	.ring = sk_ring,
	.set_linefeed = sk_set_linefeed,
	.get_faults = sk_get_faults,
	.set_tone = sk_set_tone,
	.send_cid = sk_send_cid,
};

static void sk_hook_work(struct work_struct *work)
{
	struct sk_fxs *s = container_of(to_delayed_work(work),
					struct sk_fxs, hook_work);
	int hook = sk_get_hook(s);

	if (hook >= 0) {
		hook = !!hook;
		if (hook == s->last_hook) {
			s->hook_candidate = hook;
			s->hook_stable_count = 0;
		} else if (hook == s->hook_candidate) {
			if (++s->hook_stable_count >= 3) {
				s->last_hook = hook;
				s->hook_stable_count = 0;
				en75xx_voice_hook_changed(s->voice_line, hook);
			}
		} else {
			s->hook_candidate = hook;
			s->hook_stable_count = 1;
		}
	}
	mod_delayed_work(system_wq, &s->hook_work, msecs_to_jiffies(20));
}

/* ------------------------------------------------------------------ */
/* PCM character device line operations                                */
/* ------------------------------------------------------------------ */

static int sk_line_start(struct en75xx_pcm *pcm, unsigned int channel)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);
	unsigned long flags;

	if (channel != 0)
		return -EINVAL;
	spin_lock_irqsave(&s->pcm_lock, flags);
	kfifo_reset(&s->rx_fifo);
	kfifo_reset(&s->tx_fifo);
	s->rx_streaming = false;
	s->tx_streaming = false;
	s->active = true;
	spin_unlock_irqrestore(&s->pcm_lock, flags);
	wake_up_interruptible(&s->rx_wait);
	wake_up_interruptible(&s->tx_wait);
	return 0;
}

static void sk_line_stop(struct en75xx_pcm *pcm, unsigned int channel)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);
	unsigned long flags;

	if (channel != 0)
		return;
	spin_lock_irqsave(&s->pcm_lock, flags);
	s->active = false;
	kfifo_reset(&s->rx_fifo);
	kfifo_reset(&s->tx_fifo);
	spin_unlock_irqrestore(&s->pcm_lock, flags);
	wake_up_interruptible(&s->rx_wait);
	wake_up_interruptible(&s->tx_wait);
}

static ssize_t sk_line_read(struct en75xx_pcm *pcm, unsigned int channel,
			    void *buf, size_t count, bool nonblock)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);
	unsigned long flags;
	unsigned int copied;
	int ret;

	if (channel != 0)
		return -EINVAL;
	if (nonblock && !kfifo_len(&s->rx_fifo))
		return -EAGAIN;
	if (!nonblock) {
		ret = wait_event_interruptible(s->rx_wait,
			kfifo_len(&s->rx_fifo) || !s->active);
		if (ret)
			return ret;
	}
	spin_lock_irqsave(&s->pcm_lock, flags);
	copied = kfifo_out(&s->rx_fifo, buf, count);
	if (copied)
		s->rx_streaming = true;
	spin_unlock_irqrestore(&s->pcm_lock, flags);
	return copied;
}

static ssize_t sk_line_write(struct en75xx_pcm *pcm, unsigned int channel,
			     const void *buf, size_t count, bool nonblock)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);
	unsigned long flags;
	unsigned int copied;
	int ret;

	if (channel != 0)
		return -EINVAL;
	if (nonblock && !kfifo_avail(&s->tx_fifo))
		return -EAGAIN;
	if (!nonblock) {
		ret = wait_event_interruptible(s->tx_wait,
			kfifo_avail(&s->tx_fifo) || !s->active);
		if (ret)
			return ret;
	}
	spin_lock_irqsave(&s->pcm_lock, flags);
	copied = kfifo_in(&s->tx_fifo, buf, count);
	if (copied)
		s->tx_streaming = true;
	spin_unlock_irqrestore(&s->pcm_lock, flags);
	return copied;
}

static void sk_line_flush(struct en75xx_pcm *pcm, unsigned int channel)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);
	unsigned long flags;

	if (channel != 0)
		return;
	spin_lock_irqsave(&s->pcm_lock, flags);
	kfifo_reset(&s->rx_fifo);
	kfifo_reset(&s->tx_fifo);
	s->rx_streaming = false;
	s->tx_streaming = false;
	spin_unlock_irqrestore(&s->pcm_lock, flags);
}

static void sk_line_get_stats(struct en75xx_pcm *pcm, unsigned int channel,
			      struct en75xx_voice_stats *stats)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);
	unsigned long flags;

	if (channel != 0)
		return;
	spin_lock_irqsave(&s->pcm_lock, flags);
	stats->rx_bytes = s->rx_bytes;
	stats->tx_bytes = s->tx_bytes;
	stats->rx_overruns = s->rx_overruns;
	stats->tx_underruns = s->tx_underruns;
	stats->dma_errors = s->dma_errors;
	spin_unlock_irqrestore(&s->pcm_lock, flags);
}

static int sk_line_set_format(struct en75xx_pcm *pcm, unsigned int channel,
			      enum en75xx_pcm_codec codec, bool tx_msb)
{
	return codec == EN75XX_PCM_CODEC_LINEAR16 ? 0 : -EINVAL;
}

static void sk_line_poll_wait(struct en75xx_pcm *pcm, unsigned int channel,
			      struct file *file, struct poll_table_struct *wait)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);

	poll_wait(file, &s->rx_wait, wait);
	poll_wait(file, &s->tx_wait, wait);
}

static unsigned int sk_line_rx_avail(struct en75xx_pcm *pcm,
				     unsigned int channel)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);

	return kfifo_len(&s->rx_fifo);
}

static unsigned int sk_line_tx_space(struct en75xx_pcm *pcm,
				     unsigned int channel)
{
	struct sk_fxs *s = container_of(pcm, struct sk_fxs, pcm);

	return kfifo_avail(&s->tx_fifo);
}

static void sk_line_set_alc(struct en75xx_pcm *pcm, unsigned int channel,
			    bool enable)
{
}

static const struct en75xx_pcm_line_ops sk_line_ops = {
	.start = sk_line_start,
	.stop = sk_line_stop,
	.read = sk_line_read,
	.write = sk_line_write,
	.flush = sk_line_flush,
	.get_stats = sk_line_get_stats,
	.set_format = sk_line_set_format,
	.poll_wait = sk_line_poll_wait,
	.rx_avail = sk_line_rx_avail,
	.set_alc = sk_line_set_alc,
	.tx_space = sk_line_tx_space,
};

/* ------------------------------------------------------------------ */
/* Hardware setup / ProSLIC init                                       */
/* ------------------------------------------------------------------ */

static int sk_hw_init(struct sk_fxs *s)
{
	u32 v;
	int i;

	/* Route the SLIC SSP pins to mode 2 (stock 0x00effd75 -> 0x00e5dd75). */
	v = readl(s->pinmux + 4);
	writel((v & ~0x000f3000u) | 0x00051000u, s->pinmux + 4);

	/* LSP1 CRPM: SSP clock/control + TDM/PCLK setup. */
	writel(0x009028db, s->lsp1 + 0x14);
	writel(0x13, s->lsp1 + 0x1c);
	writel(0x20080b, s->lsp1 + 0x20);
	writel(0xb83f, s->lsp1 + 0x24);

	/* Distributed SSP controller, 8-bit 3-wire mode. */
	writel(0, s->ssp + 0x04);
	writel(0x72, s->ssp + 0x08);
	writel(0x330, s->ssp + 0x10);
	writel(0, s->ssp + 0x18);
	writel(0xff, s->ssp + 0x1c);
	writel(readl(s->ssp + 0x20) | 0x0f, s->ssp + 0x20);
	writel(2, s->ssp + 0x04);
	for (i = 0; i < 1000; i++) {
		if (!(readl(s->ssp + 0x14) & 0x3e0))
			break;
		readl(s->ssp + 0x0c);
		udelay(10);
	}
	sk_slic_cs_set(s, SK_SLIC_CS_SELECT);
	return 0;
}

static void sk_control_init(struct sk_fxs *s)
{
	SiVoice_setControlInterfaceCtrlObj(&s->ctrl, s);
	SiVoice_setControlInterfaceReset(&s->ctrl, sk_ctrl_reset);
	SiVoice_setControlInterfaceWriteRegister(&s->ctrl, sk_ctrl_write_reg);
	SiVoice_setControlInterfaceReadRegister(&s->ctrl, sk_ctrl_read_reg);
	SiVoice_setControlInterfaceWriteRAM(&s->ctrl, sk_ctrl_write_ram);
	SiVoice_setControlInterfaceReadRAM(&s->ctrl, sk_ctrl_read_ram);
	SiVoice_setControlInterfaceTimerObj(&s->ctrl, NULL);
	SiVoice_setControlInterfaceDelay(&s->ctrl, sk_ctrl_delay);
	SiVoice_setControlInterfaceTimeElapsed(&s->ctrl, NULL);
	SiVoice_setControlInterfaceGetTime(&s->ctrl, NULL);
	SiVoice_setControlInterfaceSemaphore(&s->ctrl, NULL);
}

static int sk_slic_api_init(struct sk_fxs *s)
{
	u8 reg0, reg3;
	ramData vbat;
	int ret;

	sk_control_init(s);
	ret = SiVoice_createDevice(&s->device);
	if (ret != RC_NONE)
		return -ENOMEM;
	ret = SiVoice_createChannel(&s->channel);
	if (ret != RC_NONE) {
		SiVoice_destroyDevices(&s->device);
		s->device = NULL;
		return -ENOMEM;
	}
	ret = SiVoice_SWInitChan(s->channel, 0, SI3218X_TYPE, s->device,
				 &s->ctrl);
	if (ret != RC_NONE) {
		SiVoice_destroyChannels(&s->channel);
		SiVoice_destroyDevices(&s->device);
		s->device = NULL;
		return -EIO;
	}
	s->chans[0] = s->channel;

	ret = en75xx_proslic_fw_load(s->dev, "si3218x", 'A', "lcqc", &s->fw);
	if (ret)
		goto err_api;
	en75xx_proslic_fw_to_patch(&s->fw, &RevAPatch);
	en75xx_proslic_fw_to_patch(&s->fw, &si3218xPatchRevALCQC);

	SiVoice_Reset(s->channel);	/* pulses reset low/high, 250ms each */
	sk_reg_read(s, 0, PROSLIC_REG_ID, &reg0);
	sk_reg_read(s, 0, PROSLIC_REG_MSTRSTAT, &reg3);
	dev_info(s->dev, "pre-init ID=%02x MSTRSTAT=%02x\n", reg0, reg3);

	s->init_done = true;
	ret = ProSLIC_Init(s->chans, 1);
	dev_info(s->dev,
		 "ProSLIC_Init ret=%d error=%d enable=%d chipType=%d chipRev=%d\n",
		 ret, s->channel->error, s->channel->channelEnable,
		 s->device->chipType, s->device->chipRev);
	if (ret != RC_NONE) {
		ret = -EIO;
		goto err_api;
	}
	vbat = sk_ctrl_read_ram(s, 0, PROSLIC_RAM_MADC_VBAT);
	dev_info(s->dev, "VBAT raw=%08x (~%u mV)\n", vbat,
		 (unsigned int)((vbat / SCALE_V_MADC) * 1000 / 1000));

	/*
	 * Presets match the stock firmware defaults:
	 *   DC feed 0 (48V/20mA), ring 2 (70Vpk), PCM preset 2 (16-bit
	 *   linear 8kHz), impedance 2 (600R), gain rx=-8dB tx=0dB.
	 * The ProSLIC timeslot counter is offset by one PCLK from the TDM
	 * frame start (verified by loopback on this board).
	 */
	if (ProSLIC_DCFeedSetup(s->channel, 0) != RC_NONE ||
	    ProSLIC_RingSetup(s->channel, 2) != RC_NONE ||
	    ProSLIC_PCMSetup(s->channel, 2) != RC_NONE ||
	    ProSLIC_PCMTimeSlotSetup(s->channel, 1 + slot_adj,
				     1 + slot_adj) != RC_NONE ||
	    ProSLIC_ZsynthSetup(s->channel, 2) != RC_NONE ||
	    ProSLIC_AudioGainSetup(s->channel, -8, 0, 2) != RC_NONE) {
		dev_err(s->dev, "ProSLIC preset setup failed\n");
		ret = -EIO;
		goto err_api;
	}
	if (digital_loopback) {
		ret = ProSLIC_SetLoopbackMode(s->channel,
					      PROSLIC_LOOPBACK_DIG);
		if (ret != RC_NONE) {
			dev_err(s->dev, "digital loopback setup failed: %d\n",
				ret);
			ret = -EIO;
			goto err_api;
		}
	}
	if (ProSLIC_SetLinefeedStatus(s->channel, LF_FWD_ACTIVE) != RC_NONE ||
	    ProSLIC_PCMStart(s->channel) != RC_NONE) {
		dev_err(s->dev, "ProSLIC final setup failed\n");
		ret = -EIO;
		goto err_api;
	}
	{
		u8 mode, txlo, txhi, rxlo, rxhi;

		sk_reg_read(s, 0, PROSLIC_REG_PCMMODE, &mode);
		sk_reg_read(s, 0, PROSLIC_REG_PCMTXLO, &txlo);
		sk_reg_read(s, 0, PROSLIC_REG_PCMTXHI, &txhi);
		sk_reg_read(s, 0, PROSLIC_REG_PCMRXLO, &rxlo);
		sk_reg_read(s, 0, PROSLIC_REG_PCMRXHI, &rxhi);
		dev_info(s->dev,
			 "PCM: mode=%02x txslot=%02x/%02x rxslot=%02x/%02x\n",
			 mode, txlo, txhi, rxlo, rxhi);
	}
	dev_info(s->dev, "Si3218x ProSLIC initialized\n");
	return 0;

err_api:
	if (s->init_done) {
		ProSLIC_PCMStop(s->channel);
		ProSLIC_SetLinefeedStatus(s->channel, LF_OPEN);
		sk_set_reset_line(s, true);
		s->init_done = false;
	}
	en75xx_proslic_fw_free(&s->fw);
	SiVoice_destroyChannels(&s->channel);
	SiVoice_destroyDevices(&s->device);
	s->device = NULL;
	return ret;
}

static void sk_slic_api_free(struct sk_fxs *s)
{
	if (s->init_done) {
		ProSLIC_PCMStop(s->channel);
		ProSLIC_PowerDownConverter(s->channel);
		ProSLIC_SetLinefeedStatus(s->channel, LF_OPEN);
		sk_set_reset_line(s, true);
		s->init_done = false;
	}
	en75xx_proslic_fw_free(&s->fw);
	if (s->channel)
		SiVoice_destroyChannels(&s->channel);
	if (s->device)
		SiVoice_destroyDevices(&s->device);
	s->device = NULL;
}

/* ------------------------------------------------------------------ */
/* Probe / remove                                                      */
/* ------------------------------------------------------------------ */

static void __iomem *sk_map_reg(struct platform_device *pdev,
				const char *name)
{
	struct resource *res;

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, name);
	if (!res)
		return NULL;
	return devm_ioremap(&pdev->dev, res->start, resource_size(res));
}

static int sk_get_resources(struct platform_device *pdev, struct sk_fxs *s)
{
	struct device *dev = &pdev->dev;
	int i, ret;

	s->pinmux = sk_map_reg(pdev, "pinmux");
	s->lsp1 = sk_map_reg(pdev, "lsp1");
	s->ssp = sk_map_reg(pdev, "ssp");
	s->tdm = sk_map_reg(pdev, "tdm");
	if (!s->pinmux || !s->lsp1 || !s->ssp || !s->tdm)
		return dev_err_probe(dev, -ENODEV,
				     "missing pinmux/lsp1/ssp/tdm resources\n");

	s->irq = platform_get_irq(pdev, 0);
	if (s->irq < 0)
		return dev_err_probe(dev, s->irq, "missing TDM interrupt\n");

	s->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(s->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(s->reset_gpio),
				     "cannot get reset GPIO\n");

	for (i = 0; i < ARRAY_SIZE(s->clks); i++) {
		s->clks[i] = devm_clk_get(dev, sk_clk_names[i]);
		if (IS_ERR(s->clks[i])) {
			ret = PTR_ERR(s->clks[i]);
			return dev_err_probe(dev, ret, "missing clock %s\n",
					     sk_clk_names[i]);
		}
	}
	for (i = 0; i < ARRAY_SIZE(s->clks); i++) {
		ret = clk_prepare_enable(s->clks[i]);
		if (ret) {
			while (--i >= 0)
				clk_disable_unprepare(s->clks[i]);
			return dev_err_probe(dev, ret,
					     "cannot enable LSP1 clocks\n");
		}
	}
	return 0;
}

static int sk_legacy_resources(struct platform_device *pdev, struct sk_fxs *s)
{
	struct device *dev = &pdev->dev;
	struct device_node *np;

	s->pinmux = devm_ioremap(dev, SK_LEGACY_PINMUX & ~0xfff, 0x10);
	s->lsp1 = devm_ioremap(dev, SK_LEGACY_LSP1, 0x100);
	s->ssp = devm_ioremap(dev, SK_LEGACY_SSP, 0x100);
	s->tdm = devm_ioremap(dev, SK_LEGACY_TDM, 0x100);
	s->gpio0 = devm_ioremap(dev, SK_LEGACY_GPIO0, 0x40);
	if (!s->pinmux || !s->lsp1 || !s->ssp || !s->tdm || !s->gpio0)
		return -ENOMEM;

	np = of_find_compatible_node(NULL, NULL, "zte,ZX279127-tdm");
	if (np) {
		s->irq = irq_of_parse_and_map(np, 0);
		of_node_put(np);
	}
	if (s->irq <= 0)
		return -EINVAL;

	{
		void __iomem *topcrm = devm_ioremap(dev, SK_LEGACY_TOPCRM, 0x100);

		if (!topcrm)
			return -ENOMEM;
		/* Enable the TDM 25/49MHz work clock gates. */
		writel(readl(topcrm + 0x14) | (1u << 4) | (1u << 6),
		       topcrm + 0x14);
	}
	/* Physical GPIO13 output high deasserted (initial state). */
	writel(1u << 13, s->gpio0 + 0x18);
	writel(readl(s->gpio0 + 0x00) | (1u << 13), s->gpio0 + 0x00);
	return 0;
}

static int sk_fxs_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sk_fxs *s;
	int ret;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->dev = dev;
	s->legacy = !pdev->dev.of_node;
	platform_set_drvdata(pdev, s);

	spin_lock_init(&s->pcm_lock);
	mutex_init(&s->io_lock);
	mutex_init(&s->linefeed_lock);
	mutex_init(&s->tone_lock);
	init_waitqueue_head(&s->rx_wait);
	init_waitqueue_head(&s->tx_wait);
	atomic_set(&s->irq_count, 0);
	INIT_DELAYED_WORK(&s->hook_work, sk_hook_work);
	INIT_DELAYED_WORK(&s->ring_work, sk_ring_work);

	ret = kfifo_alloc(&s->rx_fifo, SK_FIFO_BYTES, GFP_KERNEL);
	if (ret)
		return ret;
	ret = kfifo_alloc(&s->tx_fifo, SK_FIFO_BYTES, GFP_KERNEL);
	if (ret)
		goto err_rx_fifo;

	if (s->legacy) {
		ret = sk_legacy_resources(pdev, s);
		if (ret)
			goto err_fifos;
	} else {
		ret = sk_get_resources(pdev, s);
		if (ret)
			goto err_fifos;
	}

	if (!pdev->dev.dma_mask)
		pdev->dev.dma_mask = &pdev->dev.coherent_dma_mask;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret) {
		dev_err(dev, "failed to set DMA mask: %d\n", ret);
		goto err_clks;
	}

	s->dma_virt = dma_alloc_coherent(dev, SK_TDM_DMA_SIZE,
					 &s->dma_phys, GFP_KERNEL);
	if (!s->dma_virt) {
		ret = -ENOMEM;
		goto err_clks;
	}
	dev_dbg(dev, "TDM DMA virt=%px phys=%pad\n", s->dma_virt, &s->dma_phys);

	ret = sk_hw_init(s);
	if (ret)
		goto err_dma;

	ret = sk_tdm_hw_setup(s);
	if (ret)
		goto err_dma;

	/* Hard reset before talking to the ProSLIC, then let the API reset it. */
	sk_set_reset_line(s, true);
	msleep(300);
	sk_set_reset_line(s, false);
	msleep(300);

	ret = sk_slic_api_init(s);
	if (ret)
		goto err_tdm;

	s->pcm.dev = dev;
	s->pcm.line_ops = &sk_line_ops;
	s->voice_line = en75xx_voice_register_line(dev, &s->pcm, 0, 0,
						   "Si3218x", &sk_slic_ops, s);
	if (IS_ERR(s->voice_line)) {
		ret = PTR_ERR(s->voice_line);
		goto err_slic;
	}

	/* Let the active linefeed settle before recording the initial hook. */
	msleep(1500);
	{
		int hook = sk_get_hook(s);

		if (hook >= 0) {
			s->last_hook = !!hook;
			s->hook_candidate = s->last_hook;
		}
	}
	mod_delayed_work(system_wq, &s->hook_work, msecs_to_jiffies(20));
	dev_info(dev, "SK-D743S FXS ready: /dev/en75xx-fxs0, TDM irq %d\n",
		 s->irq);
	return 0;

err_slic:
	sk_slic_api_free(s);
err_tdm:
	sk_tdm_hw_stop(s);
	if (s->irq_requested) {
		free_irq(s->irq, s);
		s->irq_requested = false;
	}
err_dma:
	if (s->dma_virt)
		dma_free_coherent(dev, SK_TDM_DMA_SIZE, s->dma_virt,
				  s->dma_phys);
err_clks:
	for (int i = ARRAY_SIZE(s->clks) - 1; i >= 0; i--)
		if (s->clks[i])
			clk_disable_unprepare(s->clks[i]);
err_fifos:
	kfifo_free(&s->tx_fifo);
err_rx_fifo:
	kfifo_free(&s->rx_fifo);
	return ret;
}

static void sk_fxs_remove(struct platform_device *pdev)
{
	struct sk_fxs *s = platform_get_drvdata(pdev);
	int i;

	cancel_delayed_work_sync(&s->hook_work);
	WRITE_ONCE(s->ring_enabled, false);
	cancel_delayed_work_sync(&s->ring_work);
	if (s->voice_line)
		en75xx_voice_unregister_line(s->voice_line);
	sk_slic_api_free(s);
	sk_tdm_hw_stop(s);
	if (s->irq_requested) {
		free_irq(s->irq, s);
		s->irq_requested = false;
	}
	if (s->dma_virt)
		dma_free_coherent(&pdev->dev, SK_TDM_DMA_SIZE, s->dma_virt,
				  s->dma_phys);
	kfifo_free(&s->tx_fifo);
	kfifo_free(&s->rx_fifo);
	for (i = ARRAY_SIZE(s->clks) - 1; i >= 0; i--)
		if (s->clks[i])
			clk_disable_unprepare(s->clks[i]);
}

static const struct of_device_id sk_fxs_of_match[] = {
	{ .compatible = "skyworth,sk-d743s-fxs" },
	{ }
};
MODULE_DEVICE_TABLE(of, sk_fxs_of_match);

static struct platform_driver sk_fxs_driver = {
	.probe = sk_fxs_probe,
	.remove = sk_fxs_remove,
	.driver = {
		.name = "sk-fxs",
		.of_match_table = sk_fxs_of_match,
	},
};

static int __init sk_fxs_init(void)
{
	int ret;

	ret = platform_driver_register(&sk_fxs_driver);
	if (ret)
		return ret;
	if (legacy) {
		sk_legacy_pdev = platform_device_register_simple("sk-fxs", -1,
								 NULL, 0);
		if (IS_ERR(sk_legacy_pdev)) {
			ret = PTR_ERR(sk_legacy_pdev);
			sk_legacy_pdev = NULL;
			platform_driver_unregister(&sk_fxs_driver);
			return ret;
		}
	}
	return 0;
}

static void __exit sk_fxs_exit(void)
{
	if (sk_legacy_pdev)
		platform_device_unregister(sk_legacy_pdev);
	platform_driver_unregister(&sk_fxs_driver);
}

module_init(sk_fxs_init);
module_exit(sk_fxs_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Skyworth SK-D743S ZX279128S TDM + Si3218x FXS driver");
MODULE_FIRMWARE("sk-fxs/si3218x_a_lcqc.fw");
