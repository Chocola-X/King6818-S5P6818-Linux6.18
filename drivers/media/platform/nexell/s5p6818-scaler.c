// SPDX-License-Identifier: GPL-2.0-or-later
/* Nexell S5P6818 planar image scaler, direct register mode. */
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/reset.h>
#include <linux/workqueue.h>

#include <media/v4l2-device.h>
#include <media/v4l2-fh.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-dma-contig.h>

#include "s5p6818-filter.h"

#define SC_RUN			0x00
#define SC_CFG			0x04
#define SC_FILTER_ENABLE	GENMASK(1, 0)
#define SC_INT			0x08
#define SC_BUSY			BIT(24)
#define SC_ENABLE		BIT(16)
#define SC_CLEAR		BIT(8)
#define SC_PENDING		BIT(0)
#define SC_SRC			0x0c
#define SC_SRC_STRIDE		0x10
#define SC_SRC_SIZE		0x14
#define SC_DST			0x18
#define SC_DST_STRIDE		0x1c
#define SC_DST_SIZE		0x28
#define SC_DX			0x2c
#define SC_DY			0x30
#define SC_SOFT			0x34
#define SC_VERTICAL		0x40
#define SC_HORIZONTAL		0x100
#define SC_BCLK_ALWAYS		GENMASK(1, 0)

struct nx_scaler {
	struct v4l2_device v4l2;
	struct video_device video;
	struct v4l2_m2m_dev *m2m;
	struct mutex lock;	/* V4L2 ioctls and vb2 queues */
	struct mutex hw_lock;	/* Serialize removal against hardware access */
	bool gone;
	void __iomem *regs;
	void __iomem *gate;
	struct clk *clk;
	struct reset_control *rst;
	int irq;
	struct completion done;
};

struct nx_ctx {
	struct v4l2_fh fh;
	struct nx_scaler *sc;
	struct work_struct work;
	struct v4l2_pix_format src;
	struct v4l2_pix_format dst;
	u32 sequence;
};

static struct nx_ctx *nx_ctx(void *fh)
{
	return container_of(fh, struct nx_ctx, fh);
}

static struct v4l2_pix_format *nx_fmt(struct nx_ctx *ctx, enum v4l2_buf_type type)
{
	return V4L2_TYPE_IS_OUTPUT(type) ? &ctx->src : &ctx->dst;
}

static irqreturn_t nx_irq(int irq, void *data)
{
	struct nx_scaler *sc = data;

	if (!(readl(sc->regs + SC_INT) & SC_PENDING))
		return IRQ_NONE;

	writel(SC_CLEAR, sc->regs + SC_INT);
	complete(&sc->done);
	return IRQ_HANDLED;
}

static void nx_filters(struct nx_scaler *sc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(nx_vertical); i++)
		writel_relaxed(nx_vertical[i], sc->regs + SC_VERTICAL + 4 * i);
	for (i = 0; i < ARRAY_SIZE(nx_horizontal); i++)
		writel_relaxed(nx_horizontal[i], sc->regs + SC_HORIZONTAL + 4 * i);
	writel(SC_FILTER_ENABLE, sc->regs + SC_CFG);
	/* Nexell's default horizontal and vertical softening parameters. */
	writel(0x00080010, sc->regs + SC_SOFT);
}

static int nx_plane(struct nx_ctx *ctx, dma_addr_t src, dma_addr_t dst, int shift)
{
	struct nx_scaler *sc = ctx->sc;
	void __iomem *regs = sc->regs;
	u32 sw = ctx->src.width >> shift, sh = ctx->src.height >> shift;
	u32 dw = ctx->dst.width >> shift, dh = ctx->dst.height >> shift;
	u32 val;

	reinit_completion(&sc->done);
	writel(src, regs + SC_SRC);
	writel(sw, regs + SC_SRC_STRIDE);
	writel(((sh - 1) << 16) | (sw - 1), regs + SC_SRC_SIZE);
	writel(dst, regs + SC_DST);
	writel(dw, regs + SC_DST_STRIDE);
	writel(((dh - 1) << 16) | (dw - 1), regs + SC_DST_SIZE);
	writel(((sw - 1) << 16) / (dw - 1), regs + SC_DX);
	writel(((sh - 1) << 16) / (dh - 1), regs + SC_DY);
	writel(SC_ENABLE | SC_CLEAR, regs + SC_INT);
	writel(1, regs + SC_RUN);
	if (!wait_for_completion_timeout(&sc->done, msecs_to_jiffies(250)))
		return -ETIMEDOUT;

	return readl_poll_timeout(regs + SC_INT, val, !(val & SC_BUSY), 1, 1000);
}

static int nx_scale(struct nx_ctx *ctx, dma_addr_t src, dma_addr_t dst)
{
	struct nx_scaler *sc = ctx->sc;
	unsigned int i, shift;
	int ret;

	if (src < dst + ctx->dst.sizeimage && dst < src + ctx->src.sizeimage)
		return -EINVAL;

	ret = clk_prepare_enable(sc->clk);
	if (ret)
		return ret;

	writel(SC_BCLK_ALWAYS, sc->gate);
	ret = reset_control_deassert(sc->rst);
	if (ret)
		goto gate_off;

	writel(SC_CLEAR, sc->regs + SC_INT);
	nx_filters(sc);
	enable_irq(sc->irq);
	for (i = 0; i < 3; i++) {
		shift = i ? 1 : 0;
		ret = nx_plane(ctx, src, dst, shift);
		if (ret)
			break;
		src += (ctx->src.width * ctx->src.height) >> (2 * shift);
		dst += (ctx->dst.width * ctx->dst.height) >> (2 * shift);
	}

	disable_irq(sc->irq);
	writel(0, sc->regs + SC_RUN);
	writel(SC_CLEAR, sc->regs + SC_INT);
	reset_control_assert(sc->rst);
gate_off:
	writel(0, sc->gate);
	clk_disable_unprepare(sc->clk);
	return ret;
}

static void nx_work(struct work_struct *work)
{
	struct nx_ctx *ctx = container_of(work, struct nx_ctx, work);
	struct nx_scaler *sc = ctx->sc;
	struct v4l2_m2m_ctx *m2m = ctx->fh.m2m_ctx;
	struct vb2_v4l2_buffer *src = v4l2_m2m_next_src_buf(m2m);
	struct vb2_v4l2_buffer *dst = v4l2_m2m_next_dst_buf(m2m);
	int ret = -ENODEV;

	mutex_lock(&sc->hw_lock);
	if (!sc->gone)
		ret = nx_scale(ctx, vb2_dma_contig_plane_dma_addr(&src->vb2_buf, 0),
			       vb2_dma_contig_plane_dma_addr(&dst->vb2_buf, 0));
	mutex_unlock(&sc->hw_lock);

	v4l2_m2m_buf_copy_metadata(src, dst, true);
	src->sequence = ctx->sequence;
	dst->sequence = ctx->sequence++;
	dst->field = V4L2_FIELD_NONE;
	vb2_set_plane_payload(&dst->vb2_buf, 0, ret ? 0 : ctx->dst.sizeimage);
	v4l2_m2m_buf_done_and_job_finish(sc->m2m, m2m, ret ? VB2_BUF_STATE_ERROR :
					 VB2_BUF_STATE_DONE);
}

static void nx_run(void *priv)
{
	struct nx_ctx *ctx = priv;

	schedule_work(&ctx->work);
}

static const struct v4l2_m2m_ops nx_ops = {
	.device_run = nx_run,
};

static int nx_setup(struct vb2_queue *q, unsigned int *count, unsigned int *planes,
		    unsigned int sizes[], struct device *devs[])
{
	struct nx_ctx *ctx = vb2_get_drv_priv(q);
	u32 size = nx_fmt(ctx, q->type)->sizeimage;

	if (*planes)
		return *planes == 1 && sizes[0] >= size ? 0 : -EINVAL;

	*planes = 1;
	sizes[0] = size;
	return 0;
}

static int nx_prepare(struct vb2_buffer *vb)
{
	struct nx_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	u32 size = nx_fmt(ctx, vb->type)->sizeimage;

	if (vb2_plane_size(vb, 0) < size ||
	    !IS_ALIGNED(vb2_dma_contig_plane_dma_addr(vb, 0), 8))
		return -EINVAL;
	if (V4L2_TYPE_IS_OUTPUT(vb->type)) {
		struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);

		if (vbuf->field == V4L2_FIELD_ANY)
			vbuf->field = V4L2_FIELD_NONE;
		if (vbuf->field != V4L2_FIELD_NONE || vb2_get_plane_payload(vb, 0) < size)
			return -EINVAL;
	}
	return 0;
}

static void nx_queue(struct vb2_buffer *vb)
{
	struct nx_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);

	v4l2_m2m_buf_queue(ctx->fh.m2m_ctx, to_vb2_v4l2_buffer(vb));
}

static int nx_start(struct vb2_queue *q, unsigned int count)
{
	struct nx_ctx *ctx = vb2_get_drv_priv(q);

	ctx->sequence = 0;
	return 0;
}

static void nx_stop(struct vb2_queue *q)
{
	struct nx_ctx *ctx = vb2_get_drv_priv(q);
	struct vb2_v4l2_buffer *buf;

	for (;;) {
		if (V4L2_TYPE_IS_OUTPUT(q->type))
			buf = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
		else
			buf = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
		if (!buf)
			break;
		v4l2_m2m_buf_done(buf, VB2_BUF_STATE_ERROR);
	}
}

static const struct vb2_ops nx_qops = {
	.queue_setup = nx_setup,
	.buf_prepare = nx_prepare,
	.buf_queue = nx_queue,
	.start_streaming = nx_start,
	.stop_streaming = nx_stop,
};

static int nx_init_queue(struct nx_ctx *ctx, struct vb2_queue *q, enum v4l2_buf_type type)
{
	q->type = type;
	q->io_modes = VB2_MMAP | VB2_DMABUF;
	q->drv_priv = ctx;
	q->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
	q->ops = &nx_qops;
	q->mem_ops = &vb2_dma_contig_memops;
	q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	q->lock = &ctx->sc->lock;
	q->dev = ctx->sc->v4l2.dev;
	return vb2_queue_init(q);
}

static int nx_queues(void *priv, struct vb2_queue *src, struct vb2_queue *dst)
{
	int ret = nx_init_queue(priv, src, V4L2_BUF_TYPE_VIDEO_OUTPUT);

	if (ret)
		return ret;
	return nx_init_queue(priv, dst, V4L2_BUF_TYPE_VIDEO_CAPTURE);
}

static int nx_querycap(struct file *file, void *fh, struct v4l2_capability *cap)
{
	strscpy(cap->driver, "s5p6818-scaler");
	strscpy(cap->card, "S5P6818 Scaler");
	return 0;
}

static int nx_enum_fmt(struct file *file, void *fh, struct v4l2_fmtdesc *f)
{
	if (f->index)
		return -EINVAL;
	f->pixelformat = V4L2_PIX_FMT_YUV420;
	return 0;
}

static void nx_adjust(struct v4l2_pix_format *pix)
{
	/* Each chroma row must also be a multiple of eight bytes. */
	pix->width = ALIGN(clamp(pix->width, 16U, 4096U), 16);
	pix->height = ALIGN(clamp(pix->height, 16U, 4096U), 2);
	pix->pixelformat = V4L2_PIX_FMT_YUV420;
	pix->field = V4L2_FIELD_NONE;
	pix->bytesperline = pix->width;
	pix->sizeimage = pix->width * pix->height * 3 / 2;
	if (!v4l2_is_colorspace_valid(pix->colorspace))
		pix->colorspace = V4L2_COLORSPACE_REC709;
	pix->flags = 0;
}

static void nx_color(struct v4l2_pix_format *dst, const struct v4l2_pix_format *src)
{
	dst->colorspace = src->colorspace;
	dst->ycbcr_enc = src->ycbcr_enc;
	dst->quantization = src->quantization;
	dst->xfer_func = src->xfer_func;
}

static int nx_get_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	f->fmt.pix = *nx_fmt(nx_ctx(file->private_data), f->type);
	return 0;
}

static int nx_try_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	nx_adjust(&f->fmt.pix);
	if (!V4L2_TYPE_IS_OUTPUT(f->type))
		nx_color(&f->fmt.pix, &nx_ctx(file->private_data)->src);
	return 0;
}

static int nx_set_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct nx_ctx *ctx = nx_ctx(file->private_data);

	if (vb2_is_busy(v4l2_m2m_get_vq(ctx->fh.m2m_ctx, f->type)))
		return -EBUSY;
	nx_try_fmt(file, fh, f);
	*nx_fmt(ctx, f->type) = f->fmt.pix;
	nx_color(&ctx->dst, &ctx->src);
	return 0;
}

static const struct v4l2_ioctl_ops nx_ioctls = {
	.vidioc_querycap = nx_querycap,
	.vidioc_enum_fmt_vid_cap = nx_enum_fmt,
	.vidioc_enum_fmt_vid_out = nx_enum_fmt,
	.vidioc_g_fmt_vid_cap = nx_get_fmt,
	.vidioc_g_fmt_vid_out = nx_get_fmt,
	.vidioc_try_fmt_vid_cap = nx_try_fmt,
	.vidioc_try_fmt_vid_out = nx_try_fmt,
	.vidioc_s_fmt_vid_cap = nx_set_fmt,
	.vidioc_s_fmt_vid_out = nx_set_fmt,
	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_create_bufs = v4l2_m2m_ioctl_create_bufs,
	.vidioc_prepare_buf = v4l2_m2m_ioctl_prepare_buf,
	.vidioc_qbuf = v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_expbuf = v4l2_m2m_ioctl_expbuf,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
};

static int nx_open(struct file *file)
{
	struct nx_scaler *sc = video_drvdata(file);
	struct nx_ctx *ctx;
	int ret;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;
	ctx->sc = sc;
	ctx->src.width = 640;
	ctx->src.height = 480;
	nx_adjust(&ctx->src);
	ctx->dst = ctx->src;
	INIT_WORK(&ctx->work, nx_work);
	v4l2_fh_init(&ctx->fh, &sc->video);
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(sc->m2m, ctx, nx_queues);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		v4l2_fh_exit(&ctx->fh);
		kfree(ctx);
		return ret;
	}
	v4l2_fh_add(&ctx->fh, file);
	return 0;
}

static int nx_close(struct file *file)
{
	struct nx_ctx *ctx = nx_ctx(file->private_data);

	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
	cancel_work_sync(&ctx->work);
	v4l2_fh_del(&ctx->fh, file);
	v4l2_fh_exit(&ctx->fh);
	kfree(ctx);
	return 0;
}

static const struct v4l2_file_operations nx_fops = {
	.owner = THIS_MODULE,
	.open = nx_open,
	.release = nx_close,
	.unlocked_ioctl = video_ioctl2,
	.poll = v4l2_m2m_fop_poll,
	.mmap = v4l2_m2m_fop_mmap,
};

static void nx_release(struct video_device *video)
{
	struct nx_scaler *sc = video_get_drvdata(video);

	v4l2_m2m_release(sc->m2m);
	v4l2_device_unregister(&sc->v4l2);
	kfree(sc);
}

static int nx_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct nx_scaler *sc;
	int ret;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	sc = kzalloc(sizeof(*sc), GFP_KERNEL);
	if (!sc)
		return -ENOMEM;

	mutex_init(&sc->lock);
	mutex_init(&sc->hw_lock);
	init_completion(&sc->done);
	sc->regs = devm_platform_ioremap_resource_byname(pdev, "scaler");
	sc->gate = devm_platform_ioremap_resource_byname(pdev, "clkenb");
	sc->clk = devm_clk_get(dev, NULL);
	sc->rst = devm_reset_control_get_exclusive(dev, NULL);
	sc->irq = platform_get_irq(pdev, 0);
	ret = PTR_ERR_OR_ZERO(sc->regs) ?: PTR_ERR_OR_ZERO(sc->gate) ?:
	      PTR_ERR_OR_ZERO(sc->clk) ?: PTR_ERR_OR_ZERO(sc->rst);
	if (!ret && sc->irq < 0)
		ret = sc->irq;
	if (ret)
		goto free_sc;

	ret = devm_request_irq(dev, sc->irq, nx_irq, IRQF_NO_AUTOEN, dev_name(dev), sc);
	if (ret)
		goto free_sc;

	ret = v4l2_device_register(dev, &sc->v4l2);
	if (ret)
		goto free_sc;
	sc->m2m = v4l2_m2m_init(&nx_ops);
	if (IS_ERR(sc->m2m)) {
		ret = PTR_ERR(sc->m2m);
		v4l2_device_unregister(&sc->v4l2);
		goto free_sc;
	}

	strscpy(sc->video.name, "s5p6818-scaler");
	sc->video.fops = &nx_fops;
	sc->video.ioctl_ops = &nx_ioctls;
	sc->video.v4l2_dev = &sc->v4l2;
	sc->video.release = nx_release;
	sc->video.vfl_dir = VFL_DIR_M2M;
	sc->video.device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
	sc->video.lock = &sc->lock;
	video_set_drvdata(&sc->video, sc);
	platform_set_drvdata(pdev, sc);
	/* Leave video0..3 available for the four CODA endpoints. */
	ret = video_register_device(&sc->video, VFL_TYPE_VIDEO, 4);
	if (ret)
		nx_release(&sc->video);
	return ret;

free_sc:
	kfree(sc);
	return dev_err_probe(dev, ret, "scaler initialization failed\n");
}

static void nx_remove(struct platform_device *pdev)
{
	struct nx_scaler *sc = platform_get_drvdata(pdev);

	mutex_lock(&sc->hw_lock);
	sc->gone = true;
	mutex_unlock(&sc->hw_lock);
	video_unregister_device(&sc->video);
}

static const struct of_device_id nx_match[] = {
	{ .compatible = "nexell,s5p6818-scaler" },
	{ }
};
MODULE_DEVICE_TABLE(of, nx_match);

static struct platform_driver nx_driver = {
	.probe = nx_probe,
	.remove = nx_remove,
	.driver = {
		.name = "s5p6818-scaler",
		.of_match_table = nx_match,
	},
};
module_platform_driver(nx_driver);

MODULE_DESCRIPTION("Nexell S5P6818 V4L2 memory-to-memory scaler");
MODULE_LICENSE("GPL");
