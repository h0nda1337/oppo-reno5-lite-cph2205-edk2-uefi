// SPDX-License-Identifier: GPL-2.0-only
// Synthetic platform device for the QEMU virt guest. No MMIO or device accesses.
// DMA handles are opaque to the CPU. Use only the DMA API on allocated pages.
#include <linux/dma-mapping.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>
#include <linux/slab.h>

#define CHUNK SZ_128K
#define END_DMA ((u64)0xfc000000)
#define MAX_CHUNKS (SZ_64M / CHUNK)
#define ALLOC_FLAGS (GFP_KERNEL | __GFP_NORETRY | __GFP_NOWARN)
#define ATTR DMA_ATTR_NO_WARN

struct sample {
	struct page *page;
	dma_addr_t handle;
	size_t bytes;
	u32 index;
	u8 pattern;
	bool mapped;
};

static int test_size(u32 *mib)
{
	struct device_node *chosen;
	const char *model;
	int ret = -ENODEV;

	if (!of_device_is_compatible(of_root, "linux,dummy-virt") ||
	    PAGE_SIZE != SZ_4K || num_online_cpus() != 1 ||
	    IS_ENABLED(CONFIG_SWIOTLB_DYNAMIC))
		return ret;
	chosen = of_find_node_by_path("/chosen");
	if (!chosen)
		return ret;
	if (!of_property_read_string(chosen, "oppo-lab,model", &model) &&
	    !strcmp(model, "VIRT ONLY 6144") &&
	    !of_property_read_u32(chosen, "oppo-lab,dma-test-mib", mib) &&
	    is_power_of_2(*mib) && *mib >= 2 && *mib <= 64)
		ret = 0;
	of_node_put(chosen);
	return ret;
}

static int allocate(struct sample *s, unsigned int index, size_t bytes)
{
	phys_addr_t address;

	s->bytes = bytes;
	s->page = alloc_pages(ALLOC_FLAGS, get_order(bytes));
	if (!s->page)
		return -ENOMEM;
	address = page_to_phys(s->page);
	if (address < SZ_4G || address + bytes > 0x1c0000000ULL)
		return -ERANGE;
	s->pattern = 1 + (index % 251);
	memset(page_address(s->page), s->pattern, bytes);
	// Distinguish all 514 possible buffers, including repeated byte fills.
	*(u32 *)page_address(s->page) = index;
	s->index = index;
	return 0;
}

struct accounting {
	unsigned int acquired, busy, released;
};

// The guest loads one instance and runs synchronously in module_init.
static struct accounting counts;

static int acquire(struct device *dev, struct sample *s)
{
	if (s->mapped)
		return -EBUSY;
	s->handle = dma_map_page_attrs(dev, s->page, 0, s->bytes, DMA_BIDIRECTIONAL, ATTR);
	if (dma_mapping_error(dev, s->handle)) {
		counts.busy++;
		return -ENOSPC;
	}
	counts.acquired++;
	s->mapped = true;
	return 0;
}

static int release(struct device *dev, struct sample *s)
{
	if (!s->mapped)
		return -EINVAL;
	dma_unmap_page_attrs(dev, s->handle, s->bytes, DMA_BIDIRECTIONAL, ATTR);
	s->mapped = false;
	counts.released++;
	if (*(u32 *)page_address(s->page) != s->index)
		return -EIO;
	return memchr_inv(page_address(s->page) + sizeof(u32), s->pattern,
			  s->bytes - sizeof(u32)) ? -EIO : 0;
}

static int occupy(struct device *dev, struct sample *samples, unsigned int n,
		  u64 start, struct sample **ordered)
{
	unsigned int i;

	memset(ordered, 0, n * sizeof(*ordered));
	for (i = 0; i < n; i++) {
		struct sample *s = &samples[i];
		unsigned int slot;

		if (acquire(dev, s))
			return -ENOSPC;
		if (s->handle < start || s->handle > END_DMA - CHUNK ||
		    !IS_ALIGNED(s->handle, CHUNK))
			return -ERANGE;
		slot = (s->handle - start) / CHUNK;
		if (slot >= n || ordered[slot])
			return -EIO;
		ordered[slot] = s;
	}
	return 0;
}

static int run(struct device *dev, struct sample *samples, unsigned int n,
	       struct sample **ordered)
{
	struct sample *extra = &samples[n];
	struct sample *pair = &samples[n + 1];
	u64 start = END_DMA - (u64)n * CHUNK;
	unsigned int i;
	int ret;

	for (i = 0; i < n + 2; i++) {
		ret = allocate(&samples[i], i, i == n + 1 ? 2 * CHUNK : CHUNK);
		if (ret)
			return ret;
	}
	// A 64-bit device can address the original high page directly.
	if (dma_set_mask_and_coherent(dev, DMA_BIT_MASK(64)) ||
	    acquire(dev, extra) || extra->handle != page_to_phys(extra->page) ||
	    release(dev, extra))
		return -EIO;
	if (dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32)) ||
	    dma_max_mapping_size(dev) != 2 * CHUNK)
		return -ERANGE;
	ret = occupy(dev, samples, n, start, ordered);
	if (ret)
		return ret;
	if (acquire(dev, extra) != -ENOSPC)
		return -EIO;
	pr_info("RAMLAB full %u rejected %u\n", n, counts.busy);
	// Leave every other half-segment free. No segment can fit 256 KiB.
	for (i = 0; i < n; i += 2)
		if (release(dev, ordered[i]))
			return -EIO;
	if (acquire(dev, pair) != -ENOSPC)
		return -EIO;
	pr_info("RAMLAB gaps %u rejected %u\n", n / 2, counts.busy);
	// Free the other half of the first segment. Only this pair fits.
	if (release(dev, ordered[1]) || acquire(dev, pair) ||
	    pair->handle != start || release(dev, pair))
		return -EIO;
	pr_info("RAMLAB pair %u mapped %u\n", n / 2 + 1, counts.acquired);
	for (i = 3; i < n; i += 2)
		if (release(dev, ordered[i]))
			return -EIO;
	ret = occupy(dev, samples, n, start, ordered);
	if (ret)
		return ret;
	if (acquire(dev, extra) != -ENOSPC)
		return -EIO;
	for (i = n; i > 0; i--)
		if (release(dev, &samples[i - 1]))
			return -EIO;
	return 0;
}

static int __init lab_init(void)
{
	const struct platform_device_info info = {
		.name = "virt-ram-dma",
		.id = PLATFORM_DEVID_NONE,
		.dma_mask = DMA_BIT_MASK(64),
	};
	struct platform_device *pdev;
	struct sample *samples, **ordered;
	unsigned int i, n;
	u32 mib = 0;
	int ret = test_size(&mib);

	if (ret)
		return ret;
	n = mib * (SZ_1M / CHUNK);
	if (n < 2 || n > MAX_CHUNKS)
		return -EINVAL;
	pdev = platform_device_register_full(&info);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	samples = kcalloc(n + 2, sizeof(*samples), GFP_KERNEL);
	ordered = kcalloc(n, sizeof(*ordered), GFP_KERNEL);
	ret = -ENOMEM;
	if (samples && ordered)
		ret = run(&pdev->dev, samples, n, ordered);
	for (i = 0; samples && i < n + 2; i++) {
		struct sample *s = &samples[i];

		if (s->mapped) {
			release(&pdev->dev, s);
			ret = -EIO;
		}
		if (s->page)
			__free_pages(s->page, get_order(s->bytes));
	}
	kfree(ordered);
	kfree(samples);
	platform_device_unregister(pdev);
	pr_info("RAMLAB maps %u unmaps %u rejected %u\n",
		counts.acquired, counts.released, counts.busy);
	pr_info("RAMLAB result %d chunks %u\n", ret, n);
	return ret;
}

static void __exit lab_exit(void)
{
}

module_init(lab_init);
module_exit(lab_exit);
MODULE_DESCRIPTION("Guest-only RAM and SWIOTLB accounting on QEMU virt");
MODULE_LICENSE("GPL");
