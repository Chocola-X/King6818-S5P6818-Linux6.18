// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nexell S5P6818 MLC0 RGB0 cursor + video + RGB1 -> DPC0 -> HDMI.
 *
 * Firmware establishes the routing, clocks and progressive RGB pipeline.
 * Scan out contiguous GEM buffers and return to firmware memory on disable.
 */
#include <linux/aperture.h>
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/devm-helpers.h>
#include <linux/dma-mapping.h>
#include <linux/hdmi.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>

#include <sound/hdmi-codec.h>

#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_atomic.h>
#include <drm/drm_debugfs.h>
#include <drm/drm_drv.h>
#include <drm/drm_edid.h>
#include <drm/drm_fb_helper.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_modeset_helper_vtables.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_simple_kms_helper.h>
#include <drm/drm_vblank.h>

#define MLC_CTRL		0x00
#define MLC_TOP_DIRTY		BIT(3)
#define MLC_PRIORITY		GENMASK(9, 8)
#define VID_X			0x74
#define VID_Y			0x78
#define VID_CTRL		0x7c
#define VID_POWER		BIT(15)
#define VID_AWAKE		BIT(14)
#define VID_ENABLE		BIT(5)
#define VID_DIRTY		BIT(4)
#define VID_STRIDE		0x80
#define VID_ADDR		0x8c
#define VID_CB_ADDR		0x90
#define VID_CR_ADDR		0x94
#define VID_CB_STRIDE		0x98
#define VID_CR_STRIDE		0x9c
#define VID_HSCALE		0xa0
#define VID_VSCALE		0xa4
#define VID_FILTER		GENMASK(29, 28)
#define MLC_SIZE		0x04
#define RGB0_X			0x0c
#define RGB0_Y			0x10
#define RGB0_CTRL		0x24
#define RGB0_HSTRIDE		0x28
#define RGB0_VSTRIDE		0x2c
#define RGB0_ALPHA		0x30
#define RGB0_ADDR		0x38
#define RGB_ARGB8888		0x06530000
#define RGB_BLEND		BIT(2)
#define RGB1_X			0x40
#define RGB1_Y			0x44
#define RGB1_CTRL		0x58
#define RGB_ENABLE		BIT(5)
#define RGB_DIRTY		BIT(4)
#define RGB1_HSTRIDE		0x5c
#define RGB1_VSTRIDE		0x60
#define RGB1_ADDR		0x6c

#define DPC_HTOTAL		0xf8
#define DPC_VTOTAL		0x108
#define DPC_CTRL		0x118
#define DPC_ENABLE		BIT(15)
#define DPC_IRQ_PENDING		BIT(10)
#define DPC_IRQ_ENABLE		BIT(11)
#define DPC_EVEN_VTOTAL		0x120
#define DPC_VSSOFFSET		0x138
#define DPC_EVEN_VSSOFFSET	0x140
#define DPC_DATAFLUSH		0x1d4
#define DPC_REGFLUSH		BIT(4)

#define HDMI_HPD		0x0c
#define HDMI_PHY_STATUS		0x20
#define HDMI_CTRL		0x10000
#define HDMI_MODE_SEL		0x10040
#define HDMI_MODE_HDMI		BIT(1)
#define HDMI_MODE_DVI		BIT(0)
#define HDMI_AVI_CON		0x10700
#define HDMI_AVI_HEADER		0x10710
#define HDMI_EVERY_VSYNC	BIT(1)
#define HDMI_ENABLE		BIT(0)
#define HDMI_HBLANK		0x100a0
#define HDMI_V2BLANK		0x100b0
#define HDMI_V1BLANK		0x100b8
#define HDMI_VLINE		0x100c0
#define HDMI_HLINE		0x100c8
#define HDMI_HPOL		0x100e0
#define HDMI_VPOL		0x100e4
#define HDMI_HSYNC_START	0x10120
#define HDMI_HSYNC_END		0x10128
#define HDMI_VSYNC_END		0x10130
#define HDMI_VSYNC_START	0x10138

#define HDMI_ASP		BIT(2)
#define HDMI_ACR_CON		0x10400
#define HDMI_ACR_MEASURED	BIT(2)
#define HDMI_ACR_N		0x10430
#define HDMI_AUI_CON		0x10800
#define HDMI_AUI_HEADER		0x10810

#define AUDIO_CLK_SOURCE	0x04
#define AUDIO_CLK_DIV		GENMASK(12, 5)
#define SPDIF_CLK		0x00
#define SPDIF_OP		0x04
#define SPDIF_CHECK		BIT(0)
#define SPDIF_RUN		BIT(1)
#define SPDIF_STATUS		0x0c
#define SPDIF_BAD_SIGNAL	(BIT(2) | BIT(0))
#define SPDIF_RECOVERED		BIT(1)
#define SPDIF_CFG1		0x10
#define SPDIF_CFG_PCM		(BIT(6) | GENMASK(4, 0))
#define SPDIF_CFG2		0x14
#define SPDIF_USER1		0x20
#define SPDIF_WORD_24		0x0b
#define SPDIF_USER2		0x24
#define SPDIF_USER3		0x28
#define SPDIF_USER4		0x2c
#define MUX_CLK			0x00
#define MUX_CTRL		0x20
#define MUX_ENABLE		BIT(0)
#define MUX_INPUT_ENABLE	BIT(4)
#define MUX_CHANNELS		0x54
#define MUX_CUV			0x58

#define VIC_720P60		4
#define VIC_1080P60		16

static bool fallback_1080p;
module_param(fallback_1080p, bool, 0444);
MODULE_PARM_DESC(fallback_1080p,
		 "Prefer 1080p60 instead of 720p60 only when EDID is unavailable");

struct nx_display {
	struct drm_device drm;
	struct drm_simple_display_pipe pipe;
	struct drm_connector connector;
	struct drm_plane video;
	struct drm_plane cursor;
	spinlock_t irq_lock;
	bool has_irq;
	void __iomem *mlc;
	void __iomem *dpc;
	void __iomem *sync;
	void __iomem *hdmi;
	void __iomem *phy;
	void __iomem *mux;
	void __iomem *spdif;
	void __iomem *audio_clk;
	struct mutex link_lock;
	struct delayed_work audio_work;
	bool audio_locked;
	bool audio_active;
	bool audio_allowed;
	u32 saved_clk;
	u32 firmware_addr;
	u32 boot_vic;
	unsigned int width;
	u32 pixel_clock;
	u8 vic;
	bool can_switch;
};

static inline struct nx_display *to_nx(struct drm_device *drm)
{
	return container_of(drm, struct nx_display, drm);
}

/* CTA progressive timings with documented S5P6818 PHY presets. */
static const struct {
	u8 vic;
	u32 clock;
} nx_modes[] = {
	{ VIC_720P60, 74250 }, { VIC_1080P60, 148500 },
	{ 2, 27000 },	/* 480p59.94 */
	{ 17, 27000 },	/* 576p50 */
	{ 19, 74250 },	/* 720p50 */
	{ 31, 148500 },	/* 1080p50 */
	{ 32, 74250 },	/* 1080p24 */
	{ 33, 74250 },	/* 1080p25 */
	{ 34, 74250 },	/* 1080p30 */
};

static bool nx_supported(struct nx_display *nx, const struct drm_display_mode *m)
{
	u8 vic = drm_match_cea_mode(m);
	int i;

	/* The SD 16:9 variants differ only in their AVI aspect ratio. */
	if (vic == 3 || vic == 18)
		vic--;
	if (!nx->can_switch && vic != nx->vic)
		return false;

	for (i = 0; i < ARRAY_SIZE(nx_modes); i++)
		if (vic == nx_modes[i].vic && m->clock == nx_modes[i].clock)
			return true;

	return false;
}

static enum drm_mode_status nx_mode_valid(struct drm_simple_display_pipe *pipe,
					  const struct drm_display_mode *mode)
{
	return nx_supported(to_nx(pipe->crtc.dev), mode) ? MODE_OK : MODE_BAD;
}

static enum drm_connector_status nx_detect(struct drm_connector *connector, bool force)
{
	struct nx_display *nx = to_nx(connector->dev);
	int idx;
	bool connected;

	if (!drm_dev_enter(&nx->drm, &idx))
		return connector_status_disconnected;

	connected = readl(nx->hdmi + HDMI_HPD) & BIT(0);
	drm_dev_exit(idx);

	return connected ? connector_status_connected : connector_status_disconnected;
}

static int nx_add_fallback(struct drm_connector *connector, u8 vic, bool preferred)
{
	struct drm_display_mode *mode;

	mode = drm_display_mode_from_cea_vic(connector->dev, vic);
	if (!mode)
		return 0;

	if (preferred)
		mode->type |= DRM_MODE_TYPE_PREFERRED;
	drm_mode_probed_add(connector, mode);
	return 1;
}

static int nx_get_modes(struct drm_connector *connector)
{
	struct nx_display *nx = to_nx(connector->dev);
	struct drm_display_mode *mode;
	const struct drm_edid *edid;
	bool missing, prefer_1080p, supported = false;
	struct drm_display_mode *preferred = NULL;
	int count, idx, i;

	if (!drm_dev_enter(connector->dev, &idx))
		return -ENODEV;

	edid = drm_edid_read(connector);
	missing = !edid;
	drm_dev_exit(idx);
	drm_edid_connector_update(connector, edid);
	drm_edid_free(edid);
	count = drm_edid_connector_add_modes(connector);
	list_for_each_entry(mode, &connector->probed_modes, head) {
		if (!nx_supported(nx, mode))
			continue;
		supported = true;
		if (nx->boot_vic && drm_match_cea_mode(mode) == nx->boot_vic)
			preferred = mode;
	}

	/* Only override the sink preference for an advertised, usable mode. */
	if (preferred) {
		list_for_each_entry(mode, &connector->probed_modes, head)
			mode->type &= ~DRM_MODE_TYPE_PREFERRED;
		preferred->type |= DRM_MODE_TYPE_PREFERRED;
	}
	if (supported)
		return count;

	/* Old DTs cannot latch new DPC timings. Keep the live mode only. */
	if (!nx->can_switch)
		return count + nx_add_fallback(connector, nx->width == 1920 ?
					       VIC_1080P60 : VIC_720P60, true);

	/* A readable EDID must not gain an unadvertised 1080p mode. */
	prefer_1080p = missing && (nx->boot_vic ? nx->boot_vic == VIC_1080P60 :
				 fallback_1080p);
	count += nx_add_fallback(connector, VIC_720P60, !prefer_1080p);
	if (missing) {
		count += nx_add_fallback(connector, VIC_1080P60, prefer_1080p);
		for (i = 2; i < ARRAY_SIZE(nx_modes); i++)
			count += nx_add_fallback(connector, nx_modes[i].vic, false);
		drm_dbg_kms(connector->dev, "No EDID, fallback preference %up60\n",
			    prefer_1080p ? 1080 : 720);
	}

	return count;
}

static const struct drm_connector_helper_funcs nx_connector_helper_funcs = {
	.get_modes = nx_get_modes,
};

static const struct drm_connector_funcs nx_connector_funcs = {
	.reset = drm_atomic_helper_connector_reset,
	.detect = nx_detect,
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

/* S5P6818 HDMI PHY requires two consecutive writes to latch each byte. */
static void nx_phy_write(struct nx_display *nx, unsigned int reg, u8 val)
{
	writel(val, nx->phy + reg);
	writel(val, nx->phy + reg);
}

static int nx_set_phy(struct nx_display *nx, u32 clock)
{
	/* Nexell 74.25, 148.5 and 27 MHz PHY presets, registers 0x04..0x78. */
	static const u8 presets[][30] = {
		{
			0xd1, 0x1f, 0x10, 0x40, 0x40, 0xf8, 0xc8, 0x81,
			0xe8, 0xba, 0xd8, 0x45, 0xa0, 0xac, 0x80, 0x0a,
			0x80, 0x09, 0x84, 0x05, 0x22, 0x24, 0x86, 0x54,
			0xa5, 0x24, 0x01, 0x00, 0x00, 0x01,
		}, {
			0xd1, 0x1f, 0x00, 0x40, 0x40, 0xf8, 0xc8, 0x81,
			0xe8, 0xba, 0xd8, 0x45, 0xa0, 0xac, 0x80, 0x0a,
			0x80, 0x09, 0x84, 0x05, 0x22, 0x24, 0x86, 0x54,
			0x4b, 0x25, 0x03, 0x00, 0x00, 0x01,
		}, {
			0xd1, 0x22, 0x51, 0x40, 0x08, 0xfc, 0xe0, 0x98,
			0xe8, 0xcb, 0xd8, 0x45, 0xa0, 0xac, 0x80, 0x06,
			0x80, 0x09, 0x84, 0x05, 0x22, 0x24, 0x86, 0x54,
			0xe4, 0x24, 0x00, 0x00, 0x00, 0x01,
		},
	};
	const u8 *preset;
	u32 val;
	int i;

	switch (clock) {
	case 74250:
		preset = presets[0];
		break;
	case 148500:
		preset = presets[1];
		break;
	case 27000:
		preset = presets[2];
		break;
	default:
		return -EINVAL;
	}

	nx_phy_write(nx, 0x7c, 0);
	nx_phy_write(nx, 0x04, 0);
	nx_phy_write(nx, 0x24, BIT(7));
	for (i = 0; i < ARRAY_SIZE(presets[0]); i++)
		nx_phy_write(nx, 4 + 4 * i, preset[i]);

	nx_phy_write(nx, 0x7c, BIT(7));
	return readl_poll_timeout(nx->hdmi + HDMI_PHY_STATUS, val, val & BIT(0),
				  1000, 500000);
}

static void nx_hdmi_pair(struct nx_display *nx, unsigned int reg, u16 val)
{
	writel(val & 0xff, nx->hdmi + reg);
	writel(val >> 8, nx->hdmi + reg + 4);
}

static void nx_dpc_axis(void __iomem *base, u32 total, u32 pulse, u32 start, u32 size)
{
	writel(total - 1, base);
	writel(pulse - 1, base + 4);
	writel(start - 1, base + 8);
	writel(start + size - 1, base + 12);
}

static void nx_set_timings(struct nx_display *nx, const struct drm_display_mode *m)
{
	u32 hs = m->htotal - m->hsync_start;
	u32 vs = m->vtotal - m->vsync_start;
	u32 hw = m->hsync_end - m->hsync_start;
	u32 vw = m->vsync_end - m->vsync_start;
	u32 w = m->hdisplay, h = m->vdisplay;
	u32 size = ((h - 1) << 16) | (w - 1);

	nx_dpc_axis(nx->dpc + DPC_HTOTAL, m->htotal, hw, hs, w);
	nx_dpc_axis(nx->dpc + DPC_VTOTAL, m->vtotal, vw, vs, h);
	nx_dpc_axis(nx->dpc + DPC_EVEN_VTOTAL, m->vtotal, vw, vs, h);
	writel(m->htotal - 1, nx->dpc + DPC_VSSOFFSET);
	writel(m->htotal - 1, nx->dpc + DPC_EVEN_VSSOFFSET);

	nx_hdmi_pair(nx, HDMI_HBLANK, m->htotal - w);
	nx_hdmi_pair(nx, HDMI_V1BLANK, m->vtotal - h);
	nx_hdmi_pair(nx, HDMI_V2BLANK, m->vtotal);
	nx_hdmi_pair(nx, HDMI_VLINE, m->vtotal);
	nx_hdmi_pair(nx, HDMI_HLINE, m->htotal);
	/* The link counts HSYNC from pixel two. Match the BSP polarity. */
	nx_hdmi_pair(nx, HDMI_HSYNC_START, m->hsync_start - w - 2);
	nx_hdmi_pair(nx, HDMI_HSYNC_END, m->hsync_end - w - 2);
	nx_hdmi_pair(nx, HDMI_VSYNC_START, m->vsync_start - h);
	nx_hdmi_pair(nx, HDMI_VSYNC_END, m->vsync_end - h);
	writel(!!(m->flags & DRM_MODE_FLAG_NHSYNC), nx->hdmi + HDMI_HPOL);
	writel(!!(m->flags & DRM_MODE_FLAG_NVSYNC), nx->hdmi + HDMI_VPOL);

	writel(vs + h - 1, nx->sync);
	writel(hs, nx->sync + 4);
	writel(hs + w, nx->sync + 8);
	writel(((hs + 2) << 16) | (hs + 1), nx->sync + 12);

	writel(size, nx->mlc + MLC_SIZE);
	writel(w - 1, nx->mlc + RGB1_X);
	writel(h - 1, nx->mlc + RGB1_Y);
	writel(w * 4, nx->mlc + RGB1_VSTRIDE);
	writel(readl(nx->mlc + RGB1_CTRL) | RGB_DIRTY, nx->mlc + RGB1_CTRL);
	writel(readl(nx->mlc + MLC_CTRL) | MLC_TOP_DIRTY, nx->mlc + MLC_CTRL);
	nx->width = w;
	nx->vic = drm_match_cea_mode(m);
	nx->pixel_clock = m->clock;
}

static void nx_set_avi(struct nx_display *nx, const struct drm_display_mode *mode)
{
	struct drm_connector *connector = &nx->connector;
	struct hdmi_avi_infoframe frame;
	u8 buf[HDMI_INFOFRAME_SIZE(AVI)];
	int len, i;

	nx->audio_allowed = !connector->edid_blob_ptr || connector->display_info.has_audio;
	writel(0, nx->hdmi + HDMI_AVI_CON);
	if (!connector->display_info.is_hdmi && connector->edid_blob_ptr) {
		nx->audio_allowed = false;
		writel(HDMI_MODE_DVI, nx->hdmi + HDMI_MODE_SEL);
		return;
	}

	writel(HDMI_MODE_HDMI, nx->hdmi + HDMI_MODE_SEL);
	if (drm_hdmi_avi_infoframe_from_display_mode(&frame, connector, mode))
		return;

	len = hdmi_avi_infoframe_pack(&frame, buf, sizeof(buf));
	if (len < 0)
		return;

	for (i = 0; i < len; i++)
		writel(buf[i], nx->hdmi + HDMI_AVI_HEADER + 4 * i);
	writel(HDMI_EVERY_VSYNC, nx->hdmi + HDMI_AVI_CON);
}

/* The HDMI receiver samples the biphase stream using display CLKGEN0. */
static void nx_audio_enable(struct nx_display *nx, bool on)
{
	u32 ctrl = readl(nx->hdmi + HDMI_CTRL);

	if (!nx->spdif)
		return;

	if (on && nx->audio_locked && nx->audio_allowed) {
		writel(SPDIF_CHECK | SPDIF_RUN, nx->spdif + SPDIF_OP);
		writel(HDMI_EVERY_VSYNC, nx->hdmi + HDMI_AUI_CON);
		writel(HDMI_ACR_MEASURED, nx->hdmi + HDMI_ACR_CON);
		writel(ctrl | HDMI_ASP, nx->hdmi + HDMI_CTRL);
	} else {
		writel(ctrl & ~HDMI_ASP, nx->hdmi + HDMI_CTRL);
		writel(0, nx->hdmi + HDMI_AUI_CON);
		writel(0, nx->hdmi + HDMI_ACR_CON);
		if (nx->audio_active)
			writel(SPDIF_CHECK, nx->spdif + SPDIF_OP);
	}
}

/*
 * ALSA prepare can precede the start of DMA by an arbitrary interval.
 * The receiver needs a complete channel status block before it can
 * forward PCM to the HDMI packetizer (S5P6818 manual 39.5.1.4.2).
 */
static void nx_audio_lock_work(struct work_struct *work)
{
	struct nx_display *nx = container_of(to_delayed_work(work), struct nx_display,
					     audio_work);
	u32 status;

	mutex_lock(&nx->link_lock);
	if (!nx->audio_active || nx->audio_locked)
		goto out;

	status = readl(nx->spdif + SPDIF_STATUS);
	if (status & SPDIF_RECOVERED) {
		/*
		 * Signal and preamble errors are undefined before the first
		 * block. If latched, require a fresh clean block before use.
		 * Leave all errors after enabling the packetizer observable.
		 */
		if (!(status & SPDIF_BAD_SIGNAL)) {
			nx->audio_locked = true;
			nx_audio_enable(nx, readl(nx->hdmi + HDMI_CTRL) & HDMI_ENABLE);
			goto out;
		}

		writel(SPDIF_BAD_SIGNAL | SPDIF_RECOVERED, nx->spdif + SPDIF_STATUS);
	}

	schedule_delayed_work(&nx->audio_work, msecs_to_jiffies(10));
out:
	mutex_unlock(&nx->link_lock);
}

static int nx_audio_prepare(struct device *dev, void *data,
			    struct hdmi_codec_daifmt *fmt, struct hdmi_codec_params *params)
{
	struct nx_display *nx = data;
	u8 buf[HDMI_INFOFRAME_SIZE(AUDIO)];
	int len, i;

	if (fmt->fmt != HDMI_SPDIF || params->sample_rate != 48000 ||
	    params->sample_width != 16 || params->channels != 2)
		return -EINVAL;

	len = hdmi_audio_infoframe_pack(&params->cea, buf, sizeof(buf));
	if (len < 0)
		return len;

	mutex_lock(&nx->link_lock);
	if (!nx->audio_allowed || !(readl(nx->hdmi + HDMI_HPD) & BIT(0))) {
		mutex_unlock(&nx->link_lock);
		return -ENODEV;
	}

	nx_audio_enable(nx, false);
	if (!nx->audio_active)
		nx->saved_clk = readl(nx->audio_clk + AUDIO_CLK_SOURCE);
	/* PLL0 / 26 is ten times the IEC 60958 bit rate (PLL0 / 65 / 4). */
	writel(FIELD_PREP(AUDIO_CLK_DIV, 25), nx->audio_clk + AUDIO_CLK_SOURCE);
	writel(0, nx->spdif + SPDIF_OP);
	writel(0, nx->spdif + SPDIF_CLK);
	writel(1, nx->mux + MUX_CLK);
	/* Two-sample filter, manual PCM framing, UVCP, 32-bit alignment. */
	writel(SPDIF_CFG_PCM, nx->spdif + SPDIF_CFG1);
	writel(0, nx->spdif + SPDIF_CFG2);
	writel(SPDIF_WORD_24, nx->spdif + SPDIF_USER1);
	writel(0, nx->spdif + SPDIF_USER2);
	writel(0, nx->spdif + SPDIF_USER3);
	writel(0, nx->spdif + SPDIF_USER4);
	writel(MUX_ENABLE | MUX_INPUT_ENABLE, nx->mux + MUX_CTRL);
	writel(0xff, nx->mux + MUX_CHANNELS);
	writel(3, nx->mux + MUX_CUV);
	writel(1, nx->spdif + SPDIF_CLK);
	writel(SPDIF_CHECK, nx->spdif + SPDIF_OP);

	/* HDMI 48 kHz clock regeneration, N = 6144 and automatic CTS. */
	nx_hdmi_pair(nx, HDMI_ACR_N, 6144);
	writel(0, nx->hdmi + HDMI_ACR_N + 8);
	for (i = 0; i < len; i++)
		writel(buf[i], nx->hdmi + HDMI_AUI_HEADER + 4 * i);

	nx->audio_active = true;
	nx->audio_locked = false;
	mod_delayed_work(system_wq, &nx->audio_work, msecs_to_jiffies(5));
	mutex_unlock(&nx->link_lock);
	return 0;
}

static void nx_audio_shutdown(struct device *dev, void *data)
{
	struct nx_display *nx = data;

	mutex_lock(&nx->link_lock);
	if (nx->audio_active) {
		nx_audio_enable(nx, false);
		writel(0, nx->spdif + SPDIF_OP);
		writel(0, nx->spdif + SPDIF_CLK);
		writel(0, nx->mux + MUX_CTRL);
		writel(0, nx->mux + MUX_CLK);
		writel(nx->saved_clk, nx->audio_clk + AUDIO_CLK_SOURCE);
		nx->audio_active = false;
		nx->audio_locked = false;
	}
	mutex_unlock(&nx->link_lock);
	cancel_delayed_work_sync(&nx->audio_work);
}

static const struct hdmi_codec_ops nx_audio_ops = {
	.prepare = nx_audio_prepare,
	.audio_shutdown = nx_audio_shutdown,
};

static void nx_unregister_codec(void *data)
{
	platform_device_unregister(data);
}

static int nx_register_codec(struct platform_device *pdev, struct nx_display *nx)
{
	struct hdmi_codec_pdata codec = {
		.ops = &nx_audio_ops,
		.spdif = 1,
		.no_spdif_capture = 1,
		.data = nx,
	};
	struct device *dev = &pdev->dev;
	struct platform_device *child;
	int ret;

	if (!IS_ENABLED(CONFIG_SND_SOC_HDMI_CODEC) ||
	    !device_property_present(dev, "#sound-dai-cells"))
		return 0;

	nx->mux = devm_platform_ioremap_resource_byname(pdev, "audio-mux");
	if (IS_ERR(nx->mux))
		return PTR_ERR(nx->mux);
	nx->audio_clk = devm_platform_ioremap_resource_byname(pdev, "audio-clk");
	if (IS_ERR(nx->audio_clk))
		return PTR_ERR(nx->audio_clk);
	nx->spdif = devm_platform_ioremap_resource_byname(pdev, "spdif-in");
	if (IS_ERR(nx->spdif))
		return PTR_ERR(nx->spdif);

	ret = devm_delayed_work_autocancel(dev, &nx->audio_work, nx_audio_lock_work);
	if (ret)
		return ret;

	child = platform_device_register_data(dev, HDMI_CODEC_DRV_NAME,
					      PLATFORM_DEVID_AUTO, &codec, sizeof(codec));
	if (IS_ERR(child))
		return PTR_ERR(child);

	return devm_add_action_or_reset(dev, nx_unregister_codec, child);
}

static void nx_link_enable(struct nx_display *nx, bool enable)
{
	u32 ctrl = readl(nx->hdmi + HDMI_CTRL);

	writel(enable ? ctrl | HDMI_ENABLE : ctrl & ~HDMI_ENABLE, nx->hdmi + HDMI_CTRL);
	nx_audio_enable(nx, enable);
}

/* RGB1 applies address and stride together at the next vertical blank. */
static void nx_scanout(struct nx_display *nx, struct drm_plane_state *state, bool wait)
{
	u32 addr = nx->firmware_addr, pitch = nx->width * 4;
	u32 ctrl;

	if (state && state->fb) {
		addr = drm_fb_dma_get_gem_addr(state->fb, state, 0);
		pitch = state->fb->pitches[0];
	}

	writel(pitch, nx->mlc + RGB1_VSTRIDE);
	writel(addr, nx->mlc + RGB1_ADDR);
	ctrl = readl(nx->mlc + RGB1_CTRL);
	writel(ctrl | RGB_DIRTY, nx->mlc + RGB1_CTRL);
	if (!wait)
		return;

	/* Keep the old GEM object pinned until the hardware has switched. */
	if (readl_poll_timeout(nx->mlc + RGB1_CTRL, ctrl, !(ctrl & RGB_DIRTY),
			       500, 100000))
		drm_err_ratelimited(&nx->drm, "RGB1 latch timeout\n");
}

static int nx_video_show(struct seq_file *m, void *unused)
{
	struct drm_debugfs_entry *entry = m->private;
	struct nx_display *nx = to_nx(entry->dev);
	int idx;

	if (!drm_dev_enter(entry->dev, &idx))
		return -ENODEV;

	seq_printf(m, "control %08x priority %u\n",
		   readl(nx->mlc + VID_CTRL),
		   (u32)FIELD_GET(MLC_PRIORITY, readl(nx->mlc + MLC_CTRL)));
	seq_printf(m, "window %08x %08x scale %08x %08x\n",
		   readl(nx->mlc + VID_X), readl(nx->mlc + VID_Y),
		   readl(nx->mlc + VID_HSCALE), readl(nx->mlc + VID_VSCALE));
	seq_printf(m, "strides %u %u %u\n", readl(nx->mlc + VID_STRIDE),
		   readl(nx->mlc + VID_CB_STRIDE), readl(nx->mlc + VID_CR_STRIDE));
	drm_dev_exit(idx);

	return 0;
}

static int nx_video_check(struct drm_plane *plane, struct drm_atomic_state *atomic)
{
	struct drm_plane_state *s = drm_atomic_get_new_plane_state(atomic, plane);
	struct drm_crtc_state *crtc;
	unsigned int i;
	int ret;

	if (!s->crtc) {
		s->visible = false;
		return 0;
	}

	crtc = drm_atomic_get_new_crtc_state(atomic, s->crtc);
	ret = drm_atomic_helper_check_plane_state(s, crtc, 1 << 14, 4 << 16,
						 true, false);
	if (ret || !s->visible)
		return ret;

	/* Do not round a clipped source into a neighbouring chroma sample. */
	if ((s->src.x1 | s->src.y1 | s->src.x2 | s->src.y2) & 0x1ffff)
		return -EINVAL;
	if (s->src_x != s->src.x1 || s->src_y != s->src.y1 ||
	    s->src_w != drm_rect_width(&s->src) ||
	    s->src_h != drm_rect_height(&s->src) ||
	    s->crtc_w < 2 || s->crtc_h < 2)
		return -EINVAL;

	for (i = 0; i < 3; i++) {
		dma_addr_t addr = drm_fb_dma_get_gem_addr(s->fb, s, i);

		if (!IS_ALIGNED(addr, 8) || !IS_ALIGNED(s->fb->pitches[i], 8))
			return -EINVAL;
	}

	return 0;
}

static u32 nx_video_ratio(u32 src, u32 dst, bool vertical)
{
	u32 ratio;

	if (src == dst)
		return 1 << 11;

	/* The interpolator samples both endpoints when enlarging. */
	if (dst > src) {
		src--;
		dst--;
		ratio = (src << 11) / dst;
		/* Keep the last vertical tap inside the line buffer. */
		if (vertical && ratio * dst == src << 11)
			ratio--;
	} else {
		ratio = (src << 11) / dst;
	}

	return VID_FILTER | ratio;
}

static bool nx_video_latch(struct nx_display *nx, u32 ctrl)
{
	u32 val;

	writel(ctrl | VID_DIRTY, nx->mlc + VID_CTRL);
	if (!readl_poll_timeout(nx->mlc + VID_CTRL, val, !(val & VID_DIRTY),
				500, 100000))
		return true;

	drm_err_ratelimited(&nx->drm, "video layer latch timeout\n");
	return false;
}

static void nx_video_stop(struct nx_display *nx)
{
	u32 ctrl = readl(nx->mlc + VID_CTRL);

	if (!(ctrl & VID_ENABLE))
		return;

	/* Stop the fetch before putting the line buffer to sleep. */
	if (!nx_video_latch(nx, ctrl & ~VID_ENABLE))
		return;
	writel(1 << 11, nx->mlc + VID_HSCALE);
	writel(1 << 11, nx->mlc + VID_VSCALE);
	nx_video_latch(nx, 0);
}

static void nx_video_priority(struct nx_display *nx, bool cursor)
{
	u32 ctrl = readl(nx->mlc + MLC_CTRL);

	/* Place video below the cursor but above the RGB1 desktop. */
	if (FIELD_GET(MLC_PRIORITY, ctrl) != cursor)
		writel((ctrl & ~MLC_PRIORITY) | FIELD_PREP(MLC_PRIORITY, cursor) |
		       MLC_TOP_DIRTY, nx->mlc + MLC_CTRL);
}

static void nx_video_scanout(struct nx_display *nx, struct drm_plane_state *s)
{
	struct drm_framebuffer *fb;
	u32 ctrl;

	if (!s || !s->fb || !s->visible) {
		nx_video_stop(nx);
		return;
	}

	fb = s->fb;
	nx_video_priority(nx, nx->cursor.state->visible);

	writel((s->dst.x1 << 16) | (s->dst.x2 - 1), nx->mlc + VID_X);
	writel((s->dst.y1 << 16) | (s->dst.y2 - 1), nx->mlc + VID_Y);
	writel(nx_video_ratio(s->src_w >> 16, s->crtc_w, false), nx->mlc + VID_HSCALE);
	writel(nx_video_ratio(s->src_h >> 16, s->crtc_h, true), nx->mlc + VID_VSCALE);
	writel(fb->pitches[0], nx->mlc + VID_STRIDE);
	writel(fb->pitches[1], nx->mlc + VID_CB_STRIDE);
	writel(fb->pitches[2], nx->mlc + VID_CR_STRIDE);
	writel(drm_fb_dma_get_gem_addr(fb, s, 0), nx->mlc + VID_ADDR);
	writel(drm_fb_dma_get_gem_addr(fb, s, 1), nx->mlc + VID_CB_ADDR);
	writel(drm_fb_dma_get_gem_addr(fb, s, 2), nx->mlc + VID_CR_ADDR);

	/* FORMAT = 0 selects separate Y, Cb and Cr planes with 4:2:0 sampling. */
	ctrl = VID_POWER | VID_AWAKE | VID_ENABLE;
	if (nx->has_irq)
		writel(ctrl | VID_DIRTY, nx->mlc + VID_CTRL);
	else
		nx_video_latch(nx, ctrl);
}

static void nx_video_update(struct drm_plane *plane, struct drm_atomic_state *atomic)
{
	struct nx_display *nx = to_nx(plane->dev);
	struct drm_crtc_state *crtc;
	int idx;

	crtc = drm_atomic_get_new_crtc_state(atomic, &nx->pipe.crtc);
	/* Modesets program all layers after the DPC clock has settled. */
	if (!crtc || !crtc->active || drm_atomic_crtc_needs_modeset(crtc))
		return;
	if (atomic->legacy_cursor_update)
		return;
	if (!drm_dev_enter(plane->dev, &idx))
		return;
	nx_video_scanout(nx, drm_atomic_get_new_plane_state(atomic, plane));
	drm_dev_exit(idx);
}

static const struct drm_plane_helper_funcs nx_video_helpers = {
	.atomic_check = nx_video_check,
	.atomic_update = nx_video_update,
	.atomic_disable = nx_video_update,
};

static const struct drm_plane_funcs nx_plane_funcs = {
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
	.reset = drm_atomic_helper_plane_reset,
	.atomic_duplicate_state = drm_atomic_helper_plane_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_plane_destroy_state,
};

/* RGB0 is the top RGB layer. Hardware latches its own position at VSYNC. */
static int nx_cursor_check(struct drm_plane *plane, struct drm_atomic_state *atomic)
{
	struct drm_plane_state *s = drm_atomic_get_new_plane_state(atomic, plane);

	if (!s->crtc) {
		s->visible = false;
		return 0;
	}
	if (s->crtc_w > 64 || s->crtc_h > 64 ||
	    ((s->fb->offsets[0] | s->fb->pitches[0]) & 3) ||
	    ((s->src_x | s->src_y) & 0xffff))
		return -EINVAL;

	return drm_atomic_helper_check_plane_state(s,
			drm_atomic_get_new_crtc_state(atomic, s->crtc),
			DRM_PLANE_NO_SCALING, DRM_PLANE_NO_SCALING, true, false);
}

static void nx_cursor_scanout(struct nx_display *nx, struct drm_plane_state *s,
			      bool wait)
{
	u32 ctrl;

	if (s && s->visible) {
		writel((s->dst.x1 << 16) | (s->dst.x2 - 1), nx->mlc + RGB0_X);
		writel((s->dst.y1 << 16) | (s->dst.y2 - 1), nx->mlc + RGB0_Y);
		writel(4, nx->mlc + RGB0_HSTRIDE);
		writel(s->fb->pitches[0], nx->mlc + RGB0_VSTRIDE);
		writel(0xf0000000, nx->mlc + RGB0_ALPHA);
		writel(drm_fb_dma_get_gem_addr(s->fb, s, 0), nx->mlc + RGB0_ADDR);
		ctrl = RGB_ARGB8888 | RGB_ENABLE | RGB_BLEND;
	} else {
		ctrl = readl(nx->mlc + RGB0_CTRL);
		if (!(ctrl & RGB_ENABLE))
			return;
		ctrl &= ~RGB_ENABLE;
	}
	writel(ctrl | RGB_DIRTY, nx->mlc + RGB0_CTRL);
	if (wait && readl_poll_timeout(nx->mlc + RGB0_CTRL, ctrl,
				       !(ctrl & RGB_DIRTY), 100, 100000))
		drm_err_ratelimited(&nx->drm, "cursor latch timeout\n");
}

static void nx_cursor_update(struct drm_plane *plane, struct drm_atomic_state *atomic)
{
	struct nx_display *nx = to_nx(plane->dev);
	struct drm_plane_state *s = drm_atomic_get_new_plane_state(atomic, plane);
	struct drm_plane_state *old = drm_atomic_get_old_plane_state(atomic, plane);
	struct drm_crtc_state *crtc = drm_atomic_get_new_crtc_state(atomic, &nx->pipe.crtc);
	int idx;

	if (!crtc || !crtc->active || drm_atomic_crtc_needs_modeset(crtc))
		return;
	if (old->fb == s->fb && old->visible == s->visible &&
	    drm_rect_equals(&old->dst, &s->dst) && drm_rect_equals(&old->src, &s->src))
		return;
	if (!drm_dev_enter(plane->dev, &idx))
		return;
	if (nx->video.state->visible && old->visible != s->visible)
		nx_video_priority(nx, s->visible);
	/* Legacy moves don't wait for vblank. Only wait when retiring a BO. */
	nx_cursor_scanout(nx, s, old->visible &&
			  (!s->visible || old->fb->obj[0] != s->fb->obj[0]));
	drm_dev_exit(idx);
}

static const struct drm_plane_helper_funcs nx_cursor_helpers = {
	.atomic_check = nx_cursor_check,
	.atomic_update = nx_cursor_update,
	.atomic_disable = nx_cursor_update,
};

/* DPCCTRL0[10] is write-one-to-clear. Serialize it with enable changes. */
static void nx_set_vblank(struct nx_display *nx, bool on)
{
	unsigned long flags;
	u32 ctrl;

	spin_lock_irqsave(&nx->irq_lock, flags);
	ctrl = readl(nx->dpc + DPC_CTRL) | DPC_IRQ_PENDING;
	writel(on ? ctrl | DPC_IRQ_ENABLE : ctrl & ~DPC_IRQ_ENABLE,
	       nx->dpc + DPC_CTRL);
	spin_unlock_irqrestore(&nx->irq_lock, flags);
}

static int nx_enable_vblank(struct drm_simple_display_pipe *pipe)
{
	nx_set_vblank(to_nx(pipe->crtc.dev), true);
	return 0;
}

static void nx_disable_vblank(struct drm_simple_display_pipe *pipe)
{
	nx_set_vblank(to_nx(pipe->crtc.dev), false);
}

static irqreturn_t nx_irq(int irq, void *data)
{
	struct nx_display *nx = data;
	u32 ctrl;

	spin_lock(&nx->irq_lock);
	ctrl = readl(nx->dpc + DPC_CTRL);
	if (!(ctrl & DPC_IRQ_PENDING)) {
		spin_unlock(&nx->irq_lock);
		return IRQ_NONE;
	}
	writel(ctrl, nx->dpc + DPC_CTRL);
	spin_unlock(&nx->irq_lock);
	drm_crtc_handle_vblank(&nx->pipe.crtc);
	return IRQ_HANDLED;
}

static void nx_commit_tail(struct drm_atomic_state *atomic)
{
	struct drm_device *drm = atomic->dev;
	struct nx_display *nx = to_nx(drm);
	struct drm_crtc_state *s;
	struct drm_crtc *crtc;
	u32 ctrl;
	int i, idx;

	drm_atomic_helper_commit_modeset_disables(drm, atomic);
	drm_atomic_helper_commit_planes(drm, atomic, 0);
	drm_atomic_helper_commit_modeset_enables(drm, atomic);

	/*
	 * MLC has separate per-plane latches. An IRQ may already be pending
	 * when the last dirty bit is written. Wait once for the whole commit,
	 * then check the latches before reporting completion and retiring BOs.
	 * The helper skips legacy cursor moves, which must not stall Xorg.
	 */
	drm_atomic_helper_wait_for_vblanks(drm, atomic);
	for_each_new_crtc_in_state(atomic, crtc, s, i) {
		if (!s->event)
			continue;
		if (s->active && drm_dev_enter(drm, &idx)) {
			if (readl_poll_timeout(nx->mlc + RGB1_CTRL, ctrl,
					       !(ctrl & RGB_DIRTY), 100, 100000) ||
			    readl_poll_timeout(nx->mlc + VID_CTRL, ctrl,
					       !(ctrl & VID_DIRTY), 100, 100000))
				drm_err_ratelimited(drm, "MLC flip latch timeout\n");
			drm_dev_exit(idx);
		}
		spin_lock_irq(&drm->event_lock);
		drm_crtc_send_vblank_event(crtc, s->event);
		s->event = NULL;
		spin_unlock_irq(&drm->event_lock);
	}
	drm_atomic_helper_commit_hw_done(atomic);
	drm_atomic_helper_cleanup_planes(drm, atomic);
}

static const struct drm_mode_config_helper_funcs nx_mode_helpers = {
	.atomic_commit_tail = nx_commit_tail,
};

static void nx_enable(struct drm_simple_display_pipe *pipe,
		      struct drm_crtc_state *crtc_state, struct drm_plane_state *plane_state)
{
	struct nx_display *nx = to_nx(pipe->crtc.dev);
	const struct drm_display_mode *m = &crtc_state->adjusted_mode;
	u32 ctrl;
	int idx;

	if (!drm_dev_enter(&nx->drm, &idx))
		return;

	mutex_lock(&nx->link_lock);
	if (nx->vic != drm_match_cea_mode(m) ||
	    !(readl(nx->hdmi + HDMI_PHY_STATUS) & BIT(0))) {
		nx_link_enable(nx, false);
		ctrl = readl(nx->dpc + DPC_CTRL) & ~DPC_IRQ_PENDING;
		writel(ctrl & ~DPC_ENABLE, nx->dpc + DPC_CTRL);
		if (!nx_set_phy(nx, m->clock)) {
			nx_set_timings(nx, m);
			/* DPC0 reads back shadow values until explicitly latched. */
			if (nx->can_switch)
				writel(DPC_REGFLUSH, nx->dpc + DPC_DATAFLUSH);
		} else {
			drm_err(&nx->drm, "PHY timeout, restoring previous clock\n");
			if (nx_set_phy(nx, nx->pixel_clock)) {
				drm_err(&nx->drm, "PHY recovery failed\n");
				goto out;
			}
		}
		ctrl = readl(nx->dpc + DPC_CTRL) & ~DPC_IRQ_PENDING;
		writel(ctrl | DPC_ENABLE, nx->dpc + DPC_CTRL);
	}
	/* A recovered old timing must not fetch a smaller new framebuffer. */
	if (nx->vic != drm_match_cea_mode(m))
		goto out;
	nx_set_avi(nx, m);
	nx_scanout(nx, plane_state, true);
	nx_cursor_scanout(nx, nx->cursor.state, false);
	nx_video_scanout(nx, nx->video.state);
	nx_link_enable(nx, true);
out:
	if (nx->has_irq)
		drm_crtc_vblank_on(&pipe->crtc);
	mutex_unlock(&nx->link_lock);
	drm_dev_exit(idx);
}

static void nx_disable(struct drm_simple_display_pipe *pipe)
{
	struct nx_display *nx = to_nx(pipe->crtc.dev);
	int idx;

	if (nx->has_irq)
		drm_crtc_vblank_off(&pipe->crtc);
	if (!drm_dev_enter(pipe->crtc.dev, &idx))
		return;
	mutex_lock(&nx->link_lock);
	nx_link_enable(nx, false);
	nx_video_stop(nx);
	nx_cursor_scanout(nx, NULL, true);
	nx_scanout(nx, NULL, true);
	mutex_unlock(&nx->link_lock);
	drm_dev_exit(idx);
}

static int nx_check(struct drm_simple_display_pipe *pipe, struct drm_plane_state *state,
		    struct drm_crtc_state *crtc)
{
	/* RGB1 addresses whole, word-aligned XRGB pixels. */
	if ((state->fb->offsets[0] | state->fb->pitches[0]) & 3)
		return -EINVAL;

	if ((state->src.x1 | state->src.x2 | state->src.y1 | state->src.y2) & 0xffff)
		return -EINVAL;

	return 0;
}

static void nx_update(struct drm_simple_display_pipe *pipe, struct drm_plane_state *old)
{
	struct drm_plane_state *state = pipe->plane.state;
	struct nx_display *nx = to_nx(pipe->crtc.dev);
	int idx;

	if (!state->visible || drm_atomic_crtc_needs_modeset(pipe->crtc.state))
		return;

	/* Cursor moves and video-only updates also include the primary plane. */
	if (old->visible && old->fb == state->fb &&
	    drm_rect_equals(&old->src, &state->src))
		return;

	if (!drm_dev_enter(&nx->drm, &idx))
		return;

	nx_scanout(nx, state, !nx->has_irq);
	drm_dev_exit(idx);
}

static const struct drm_simple_display_pipe_funcs nx_pipe_funcs = {
	.mode_valid = nx_mode_valid,
	.enable = nx_enable,
	.disable = nx_disable,
	.check = nx_check,
	.update = nx_update,
	.enable_vblank = nx_enable_vblank,
	.disable_vblank = nx_disable_vblank,
};

static const struct drm_mode_config_funcs nx_mode_funcs = {
	.fb_create = drm_gem_fb_create,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

#ifdef CONFIG_DRM_FBDEV_EMULATION
static int nx_fbdev_probe(struct drm_fb_helper *helper,
			  struct drm_fb_helper_surface_size *sizes)
{
	/*
	 * The fbdev client uses the original backing store dimensions to
	 * filter modes on hotplug. Leave the visible console size intact,
	 * but allow a 1080p sink to replace a 720p sink without rebooting.
	 */
	sizes->surface_width = helper->dev->mode_config.max_width;
	sizes->surface_height = helper->dev->mode_config.max_height;

	return drm_fbdev_dma_driver_fbdev_probe(helper, sizes);
}
#endif

DEFINE_DRM_GEM_DMA_FOPS(nx_fops);

static const struct drm_driver nx_driver = {
	.driver_features = DRIVER_GEM | DRIVER_MODESET | DRIVER_ATOMIC,
	.fops = &nx_fops,
	DRM_GEM_DMA_DRIVER_OPS,
#ifdef CONFIG_DRM_FBDEV_EMULATION
	.fbdev_probe = nx_fbdev_probe,
#endif
	.name = "s5p6818",
	.desc = "Nexell S5P6818 HDMI",
	.major = 1,
};

static void nx_put_ddc(void *data)
{
	i2c_put_adapter(data);
}

static int nx_probe(struct platform_device *pdev)
{
	static const u32 cursor_formats[] = { DRM_FORMAT_ARGB8888 };
	static const u32 video_formats[] = { DRM_FORMAT_YUV420 };
	static const u32 formats[] = { DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888 };
	struct device *dev = &pdev->dev;
	struct drm_connector *connector;
	struct device_node *node;
	struct nx_display *nx;
	struct i2c_adapter *ddc;
	struct clk_bulk_data *clks;
	struct drm_device *drm;
	struct resource res, *dpc;
	int ret;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	nx = devm_drm_dev_alloc(dev, &nx_driver, struct nx_display, drm);
	if (IS_ERR(nx))
		return PTR_ERR(nx);
	drm = &nx->drm;
	connector = &nx->connector;
	platform_set_drvdata(pdev, nx);
	of_property_read_u32(of_chosen, "king,hdmi-vic", &nx->boot_vic);
	if (nx->boot_vic != VIC_720P60 && nx->boot_vic != VIC_1080P60)
		nx->boot_vic = 0;

	node = of_parse_phandle(dev->of_node, "ddc-i2c-bus", 0);
	if (!node)
		return -EINVAL;
	ddc = of_get_i2c_adapter_by_node(node);
	of_node_put(node);
	if (!ddc)
		return -EPROBE_DEFER;
	ret = devm_add_action_or_reset(dev, nx_put_ddc, ddc);
	if (ret)
		return ret;

	ret = devm_clk_bulk_get_all_enabled(dev, &clks);
	if (ret < 0)
		return dev_err_probe(dev, ret, "display clocks\n");

	nx->mlc = devm_platform_ioremap_resource_byname(pdev, "mlc");
	if (IS_ERR(nx->mlc))
		return PTR_ERR(nx->mlc);
	dpc = platform_get_resource_byname(pdev, IORESOURCE_MEM, "dpc");
	nx->dpc = devm_ioremap_resource(dev, dpc);
	if (IS_ERR(nx->dpc))
		return PTR_ERR(nx->dpc);
	/* Older device trees end before the primary DPC flush register. */
	nx->can_switch = resource_size(dpc) >= DPC_DATAFLUSH + sizeof(u32);
	nx->sync = devm_platform_ioremap_resource_byname(pdev, "sync");
	if (IS_ERR(nx->sync))
		return PTR_ERR(nx->sync);
	nx->hdmi = devm_platform_ioremap_resource_byname(pdev, "hdmi");
	if (IS_ERR(nx->hdmi))
		return PTR_ERR(nx->hdmi);
	nx->phy = devm_platform_ioremap_resource_byname(pdev, "phy");
	if (IS_ERR(nx->phy))
		return PTR_ERR(nx->phy);

	ret = of_reserved_mem_region_to_resource(dev->of_node, 0, &res);
	if (ret)
		return ret;
	if (resource_size(&res) < 1920 * 1080 * 4 ||
	    readl(nx->mlc + RGB1_ADDR) != res.start ||
	    readl(nx->mlc + RGB1_HSTRIDE) != 4 ||
	    !(readl(nx->mlc + RGB1_CTRL) & RGB_ENABLE) ||
	    !(readl(nx->dpc + DPC_CTRL) & DPC_ENABLE) ||
	    !(readl(nx->hdmi + HDMI_PHY_STATUS) & BIT(0)))
		return dev_err_probe(dev, -ENODEV, "no live firmware HDMI pipeline\n");

	nx->width = readl(nx->mlc + RGB1_X) + 1;
	if ((nx->width != 1280 && nx->width != 1920 && nx->width != 720) ||
	    readl(nx->mlc + RGB1_VSTRIDE) != nx->width * 4 ||
	    (readl(nx->mlc + RGB1_CTRL) >> 16) != 0x0653)
		return -EINVAL;

	/* A rebind can inherit a different refresh rate at the same width. */
	if (!nx->can_switch)
		nx->vic = nx->width == 1920 ? VIC_1080P60 : VIC_720P60;
	if (nx->width == 720)
		nx->pixel_clock = 27000;
	else if (nx->width == 1920 && !(readl(nx->phy + 0x0c) & BIT(4)))
		nx->pixel_clock = 148500;
	else
		nx->pixel_clock = 74250;

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	drm->mode_config.funcs = &nx_mode_funcs;
	drm->mode_config.max_width = 1920;
	/* H.264 capture pads a 1080-line picture to whole macroblocks. */
	drm->mode_config.max_height = 1088;
	drm->mode_config.preferred_depth = 24;

	ret = drm_connector_init_with_ddc(drm, connector, &nx_connector_funcs,
					  DRM_MODE_CONNECTOR_HDMIA, ddc);
	if (ret)
		return ret;
	drm_connector_helper_add(connector, &nx_connector_helper_funcs);
	connector->polled = DRM_CONNECTOR_POLL_CONNECT | DRM_CONNECTOR_POLL_DISCONNECT;

	ret = drm_simple_display_pipe_init(drm, &nx->pipe, &nx_pipe_funcs, formats,
					   ARRAY_SIZE(formats), NULL, connector);
	if (ret)
		return ret;
	ret = drm_universal_plane_init(drm, &nx->video, drm_crtc_mask(&nx->pipe.crtc),
				       &nx_plane_funcs, video_formats, ARRAY_SIZE(video_formats),
				       NULL, DRM_PLANE_TYPE_OVERLAY, "MLC video");
	if (ret)
		return ret;
	drm_plane_helper_add(&nx->video, &nx_video_helpers);
	ret = drm_universal_plane_init(drm, &nx->cursor, drm_crtc_mask(&nx->pipe.crtc),
				       &nx_plane_funcs, cursor_formats, ARRAY_SIZE(cursor_formats),
				       NULL, DRM_PLANE_TYPE_CURSOR, "MLC RGB0");
	if (ret)
		return ret;
	drm_plane_helper_add(&nx->cursor, &nx_cursor_helpers);
	nx->pipe.crtc.cursor = &nx->cursor;
	drm->mode_config.cursor_width = 64;
	drm->mode_config.cursor_height = 64;
	drm_mode_config_reset(drm);

	/* Older DTs use the synchronous latch polling path. */
	if (of_property_present(dev->of_node, "interrupts")) {
		int irq = platform_get_irq(pdev, 0);

		if (irq < 0)
			return irq;
		spin_lock_init(&nx->irq_lock);
		nx_set_vblank(nx, false);
		ret = drm_vblank_init(drm, 1);
		if (ret)
			return ret;
		drm_crtc_vblank_reset(&nx->pipe.crtc);
		ret = devm_request_irq(dev, irq, nx_irq, 0, "s5p6818-dpc0", nx);
		if (ret)
			return dev_err_probe(dev, ret, "DPC0 vblank IRQ\n");
		nx->has_irq = true;
		drm->mode_config.helper_private = &nx_mode_helpers;
	}

	nx->firmware_addr = res.start;
	ret = aperture_remove_conflicting_devices(res.start, resource_size(&res),
						  nx_driver.name);
	if (ret)
		return ret;

	mutex_init(&nx->link_lock);
	ret = nx_register_codec(pdev, nx);
	if (ret)
		return dev_err_probe(dev, ret, "HDMI audio codec\n");

	drm_debugfs_add_file(drm, "mlc_video", nx_video_show, NULL);
	drm_kms_helper_poll_init(drm);
	ret = drm_dev_register(drm, 0);
	if (ret) {
		drm_kms_helper_poll_fini(drm);
		return ret;
	}

	drm_client_setup_with_fourcc(drm, DRM_FORMAT_XRGB8888);
	return 0;
}

static void nx_remove(struct platform_device *pdev)
{
	struct nx_display *nx = platform_get_drvdata(pdev);

	drm_kms_helper_poll_fini(&nx->drm);
	drm_dev_unplug(&nx->drm);
	drm_atomic_helper_shutdown(&nx->drm);
	/* Unplug prevents the normal disable callback entering the device. */
	nx_video_stop(nx);
	nx_cursor_scanout(nx, NULL, true);
	nx_scanout(nx, NULL, true);
}

static void nx_shutdown(struct platform_device *pdev)
{
	struct nx_display *nx = platform_get_drvdata(pdev);

	drm_atomic_helper_shutdown(&nx->drm);
}

static const struct of_device_id nx_of_match[] = {
	{ .compatible = "nexell,s5p6818-hdmi-display" },
	{ }
};
MODULE_DEVICE_TABLE(of, nx_of_match);

static struct platform_driver nx_platform_driver = {
	.probe = nx_probe,
	.remove = nx_remove,
	.shutdown = nx_shutdown,
	.driver = {
		.name = "s5p6818-display",
		.of_match_table = nx_of_match,
	},
};
module_platform_driver(nx_platform_driver);

MODULE_DESCRIPTION("Nexell S5P6818 HDMI display");
MODULE_LICENSE("GPL");
