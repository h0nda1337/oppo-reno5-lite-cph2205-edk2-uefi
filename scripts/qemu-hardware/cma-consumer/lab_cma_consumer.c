// SPDX-License-Identifier: GPL-2.0-only
/* Test consumer for the diskless QEMU virt machine, which uses identity DMA. */
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>

static void lab_release_region(void *dev)
{
	of_reserved_mem_device_release(dev);
}

static int lab_cma_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *pool;
	struct reserved_mem *region;
	const size_t bytes = SZ_64K;
	dma_addr_t dma;
	void *memory;
	int ret;

	if (dev->cma_area)
		return -EBUSY;
	ret = of_reserved_mem_device_init_by_idx(dev, dev->of_node, 0);
	if (!of_property_present(dev->of_node, "memory-region") &&
	    ret == -ENODEV && !dev->cma_area) {
		dev_info(dev, "LAB CMA UNBOUND\n");
		return 0;
	}
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, lab_release_region, dev);
	if (ret)
		return ret;

	pool = of_parse_phandle(dev->of_node, "memory-region", 0);
	region = pool ? of_reserved_mem_lookup(pool) : NULL;
	of_node_put(pool);
	if (!region || !dev->cma_area || dev->cma_area != region->priv || region->size < bytes)
		return -ENODEV;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(64));
	if (ret)
		return ret;
	memory = dma_alloc_coherent(dev, bytes, &dma, GFP_KERNEL);
	if (!memory)
		return -ENOMEM;
	if (dma < region->base || dma - region->base > region->size - bytes)
		ret = -ERANGE;
	dma_free_coherent(dev, bytes, memory, dma);
	if (!ret)
		dev_info(dev, "LAB CMA ALLOCATED base=%pa size=%pa dma=%pad bytes=%zu\n",
			 &region->base, &region->size, &dma, bytes);
	return ret;
}

static const struct of_device_id lab_cma_matches[] = {
	{ .compatible = "oppo-lab,qemu-cma-consumer" },
	{}
};
MODULE_DEVICE_TABLE(of, lab_cma_matches);

static struct platform_driver lab_cma_driver = {
	.probe = lab_cma_probe,
	.driver = { .name = "lab-cma-consumer", .of_match_table = lab_cma_matches },
};
module_platform_driver(lab_cma_driver);
MODULE_LICENSE("GPL");
