// SPDX-License-Identifier: GPL-2.0-only
/* Only expose the four public identification words, never the fuse controls. */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/nvmem-provider.h>
#include <linux/platform_device.h>

static int nx_ecid_read(void *priv, unsigned int offset, void *buf, size_t len)
{
	void __iomem *base = priv;
	__le32 *words = buf;

	if (!IS_ALIGNED(offset | len, 4))
		return -EINVAL;
	while (len) {
		*words++ = cpu_to_le32(readl(base + offset));
		offset += 4;
		len -= 4;
	}
	return 0;
}

static int nx_ecid_probe(struct platform_device *pdev)
{
	struct nvmem_config config = {
		.dev = &pdev->dev,
		.name = "s5p6818-ecid",
		.id = NVMEM_DEVID_NONE,
		.type = NVMEM_TYPE_OTP,
		.read_only = true,
		.root_only = true,
		.size = 16,
		.stride = 4,
		.word_size = 4,
		.reg_read = nx_ecid_read,
	};

	config.priv = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(config.priv))
		return PTR_ERR(config.priv);
	return PTR_ERR_OR_ZERO(devm_nvmem_register(&pdev->dev, &config));
}

static const struct of_device_id nx_ecid_match[] = {
	{ .compatible = "nexell,s5p6818-ecid" },
	{}
};
MODULE_DEVICE_TABLE(of, nx_ecid_match);

static struct platform_driver nx_ecid_driver = {
	.probe = nx_ecid_probe,
	.driver = { .name = "s5p6818-ecid", .of_match_table = nx_ecid_match },
};
module_platform_driver(nx_ecid_driver);

MODULE_DESCRIPTION("Nexell S5P6818 chip identification");
MODULE_LICENSE("GPL");
