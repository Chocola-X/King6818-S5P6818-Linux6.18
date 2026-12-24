// SPDX-License-Identifier: GPL-2.0-or-later
/* Nexell S5P6818 CODA960 power island and asynchronous AXI bridges. */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/reset.h>

#include "coda.h"

#define NX_NISOLATE	0x00
#define NX_NPRECHARGE	0x04
#define NX_NPOWERUP	0x08
#define NX_VPU		BIT(1)
#define NX_CLKENB	GENMASK(3, 0)
#define NX_AXI_EXPANDER	0x038

#define NX_SW_RESET	0x024
#define NX_SW_STATUS	0x034
#define NX_BPU_VCE	GENMASK(6, 3)

struct coda_s5p6818 {
	struct reset_control_bulk_data resets[3];
	struct regmap *pmu, *req, *ack;
	void __iomem *clkenb;
};

static int nx_sw_reset(struct coda_dev *dev, u32 mask)
{
	u32 status;
	int ret;

	/* Retain GDI mappings and BIT program memory across recovery. */
	coda_write(dev, 0, CODA9_GDI_BUS_CTRL);
	coda_write(dev, mask, NX_SW_RESET);
	ret = readl_poll_timeout(dev->regs_base + NX_SW_STATUS, status,
				 !status, 10, 100000);
	coda_write(dev, 0, NX_SW_RESET);
	return ret;
}

int coda_s5p6818_reset_vce(struct coda_dev *dev)
{
	return nx_sw_reset(dev, GENMASK(6, 5));
}

int coda_s5p6818_soft_reset(struct coda_dev *dev)
{
	int ret = nx_sw_reset(dev, NX_BPU_VCE);

	if (!ret)
		coda_write(dev, BIT(0), NX_AXI_EXPANDER);
	return ret;
}

int coda_s5p6818_reset(struct coda_dev *dev)
{
	struct coda_s5p6818 *nx = dev->nx;
	unsigned int val, i;
	int ret;

	/* Assert core, AXI, APB. Release in the opposite order. */
	ret = reset_control_bulk_assert(ARRAY_SIZE(nx->resets), nx->resets);
	if (ret)
		return ret;
	ret = regmap_clear_bits(nx->pmu, NX_NPRECHARGE, NX_VPU);
	if (ret)
		return ret;
	ret = regmap_clear_bits(nx->pmu, NX_NPOWERUP, NX_VPU);
	if (ret)
		return ret;
	ret = regmap_set_bits(nx->pmu, NX_NISOLATE, NX_VPU);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	writel(NX_CLKENB, nx->clkenb);
	for (i = 0; i < 2; i++) {
		ret = regmap_set_bits(nx->req, 0, BIT(3 + i));
		if (ret)
			return ret;
		ret = regmap_read_poll_timeout(nx->ack, 0, val, val & BIT(14 + 2 * i),
					       10, 10000);
		if (ret)
			return dev_err_probe(dev->dev, ret, "AXI%u not ready\n", i);
	}

	ret = reset_control_bulk_deassert(ARRAY_SIZE(nx->resets), nx->resets);
	if (ret)
		return ret;
	coda_write(dev, 0x11, CODA9_GDI_BUS_CTRL);
	ret = readl_poll_timeout(dev->regs_base + CODA9_GDI_BUS_STATUS,
				 val, val == 0x77, 10, 100000);
	if (ret) {
		coda_write(dev, 0, CODA9_GDI_BUS_CTRL);
		return ret;
	}
	ret = nx_sw_reset(dev, GENMASK(8, 5));
	if (ret)
		return ret;
	coda_write(dev, BIT(0), NX_AXI_EXPANDER);
	return 0;
}

int coda_s5p6818_copy(struct coda_ctx *ctx, struct vb2_v4l2_buffer *dst)
{
	struct coda_aux_buf *src = &ctx->internal_frames[ctx->display_idx].buf;
	struct coda_q_data *q = &ctx->q_data[V4L2_M2M_DST];
	size_t size = q->sizeimage;
	void *vaddr = vb2_plane_vaddr(&dst->vb2_buf, 0);

	/* Only expose the picture, never the trailing motion vectors. */
	if (size > ALIGN(q->rect.width, 16) * ALIGN(q->rect.height, 16) * 3 / 2)
		return -EINVAL;
	if (!vaddr || !size || size > src->size || size > vb2_plane_size(&dst->vb2_buf, 0))
		return -EINVAL;
	dma_sync_single_for_cpu(ctx->dev->dev, src->paddr, size, DMA_BIDIRECTIONAL);
	memcpy(vaddr, src->vaddr, size);
	dma_sync_single_for_device(ctx->dev->dev, src->paddr, size, DMA_BIDIRECTIONAL);
	return 0;
}

int coda_s5p6818_probe(struct coda_dev *dev)
{
	struct platform_device *pdev = to_platform_device(dev->dev);
	struct device_node *np = dev->dev->of_node;
	struct coda_s5p6818 *nx;

	nx = devm_kzalloc(dev->dev, sizeof(*nx), GFP_KERNEL);
	if (!nx)
		return -ENOMEM;
	dev->nx = nx;
	nx->pmu = syscon_regmap_lookup_by_phandle(np, "nexell,pmu");
	if (IS_ERR(nx->pmu))
		return PTR_ERR(nx->pmu);
	nx->req = syscon_regmap_lookup_by_phandle(np, "nexell,async-req");
	if (IS_ERR(nx->req))
		return PTR_ERR(nx->req);
	nx->ack = syscon_regmap_lookup_by_phandle(np, "nexell,async-ack");
	if (IS_ERR(nx->ack))
		return PTR_ERR(nx->ack);

	nx->clkenb = devm_platform_ioremap_resource_byname(pdev, "clkenb");
	if (IS_ERR(nx->clkenb))
		return PTR_ERR(nx->clkenb);

	nx->resets[0].id = "core";
	nx->resets[1].id = "axi";
	nx->resets[2].id = "apb";

	return devm_reset_control_bulk_get_exclusive(dev->dev, ARRAY_SIZE(nx->resets), nx->resets);
}

MODULE_FIRMWARE("nexell/s5p6818-coda960.bin");
