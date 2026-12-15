// SPDX-License-Identifier: GPL-2.0-only
/* Diskless QEMU fixture. The two live buffers are ordinary, non-secure guest RAM. */
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>

#define POOL_BASE 0x1a6000000ULL
#define POOL_BYTES (400UL * SZ_1M)

static bool whole;
module_param(whole, bool, 0);

struct lab_buffer {
	struct device *dev;
	dma_addr_t dma;
	void *data;
	size_t bytes;
	u32 tag;
};

static void lab_cycle_detach(void *dev)
{
	of_reserved_mem_device_release(dev);
}

static void return_buffer(void *ctx)
{
	struct lab_buffer *b = ctx;

	dma_free_coherent(b->dev, b->bytes, b->data, b->dma);
	dev_info(b->dev, "CYCLE RETURN bytes=%zu dma=%pad\n", b->bytes, &b->dma);
}

static int borrow(struct device *dev, struct lab_buffer *b, unsigned int mib)
{
	size_t i;

	b->dev = dev;
	b->bytes = mib * SZ_1M;
	b->data = dma_alloc_coherent(dev, b->bytes, &b->dma, GFP_KERNEL);
	if (!b->data)
		return -ENOMEM;
	if (devm_add_action_or_reset(dev, return_buffer, b))
		return -ENOMEM;
	if (b->dma < POOL_BASE || b->dma - POOL_BASE > POOL_BYTES - b->bytes ||
	    !IS_ALIGNED(b->dma, PAGE_SIZE))
		return -ERANGE;
	dev_info(dev, "CYCLE BORROW bytes=%zu dma=%pad\n", b->bytes, &b->dma);
	b->tag = (u32)(b->dma >> PAGE_SHIFT) ^ (mib << 20);
	for (i = 0; i < b->bytes; i += PAGE_SIZE)
		WRITE_ONCE(*(u32 *)((u8 *)b->data + i), b->tag ^ (u32)(i >> PAGE_SHIFT));
	return 0;
}

static int lab_check_data(const struct lab_buffer *b)
{
	size_t i;

	for (i = 0; i < b->bytes; i += PAGE_SIZE)
		if (READ_ONCE(*(u32 *)((u8 *)b->data + i)) != (b->tag ^ (u32)(i >> PAGE_SHIFT)))
			return -EIO;
	return 0;
}

static int lab_cycle_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *pool;
	struct reserved_mem *region;
	struct lab_buffer *first, *second;
	bool reverse;
	int ret;

	if (!of_machine_is_compatible("linux,dummy-virt") ||
	    !of_property_present(dev->of_node, "oppo-lab,virtual-cycle") ||
	    dev->cma_area || PAGE_SIZE != SZ_4K)
		return -ENODEV;
	pool = of_parse_phandle(dev->of_node, "memory-region", 0);
	region = pool ? of_reserved_mem_lookup(pool) : NULL;
	if (!region || !of_device_is_available(pool) ||
	    !of_device_is_compatible(pool, "shared-dma-pool") ||
	    of_property_present(pool, "no-map") || !of_property_present(pool, "reusable") ||
	    !region->priv || region->base != POOL_BASE || region->size != POOL_BYTES) {
		of_node_put(pool);
		dev_info(dev, "CYCLE REJECT pool\n");
		return -ENODEV;
	}
	of_node_put(pool);
	ret = of_reserved_mem_device_init_by_idx(dev, dev->of_node, 0);
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, lab_cycle_detach, dev);
	if (ret)
		return ret;
	if (dev->cma_area != region->priv)
		return -EINVAL;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(64));
	if (ret)
		return ret;
	first = devm_kcalloc(dev, 2, sizeof(*first), GFP_KERNEL);
	if (!first)
		return -ENOMEM;
	if (whole) {
		ret = borrow(dev, first, 400);
		if (ret)
			return ret;
		mb();
		if (first->dma != POOL_BASE || lab_check_data(first))
			return -EIO;
		dev_info(dev, "CYCLE REACQUIRED pages=%zu\n", first->bytes / PAGE_SIZE);
		return 0;
	}
	second = first + 1;
	reverse = of_property_present(dev->of_node, "oppo-lab,reverse");
	ret = borrow(dev, first, reverse ? 80 : 256);
	if (ret)
		return ret;
	if (of_property_present(dev->of_node, "oppo-lab,abort")) {
		dev_info(dev, "CYCLE ABORT after-first\n");
		return -ECANCELED;
	}
	ret = borrow(dev, second, reverse ? 256 : 80);
	if (ret)
		return ret;
	if (first->dma < second->dma + second->bytes && second->dma < first->dma + first->bytes)
		return -ERANGE;
	mb();
	if (lab_check_data(first) || lab_check_data(second))
		return -EIO;
	dev_info(dev, "CYCLE VERIFIED pages=%zu\n", (first->bytes + second->bytes) / PAGE_SIZE);
	return 0;
}

static const struct of_device_id lab_cycle_matches[] = {
	{ .compatible = "oppo-lab,qemu-cma-consumer" },
	{}
};
MODULE_DEVICE_TABLE(of, lab_cycle_matches);

static struct platform_driver lab_cycle_driver = {
	.probe = lab_cycle_probe,
	.driver = { .name = "lab-cma-cycle", .of_match_table = lab_cycle_matches },
};
module_platform_driver(lab_cycle_driver);
MODULE_LICENSE("GPL");
