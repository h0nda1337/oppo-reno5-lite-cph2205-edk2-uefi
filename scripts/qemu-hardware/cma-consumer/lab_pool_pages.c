// SPDX-License-Identifier: GPL-2.0-only
/* QEMU virt module for the two known pools of the pinned Linux 6.12 guest.
 * Read only struct page metadata and allocator lists. No access to PFN data.
 */
#include <linux/bitmap.h>
#include <linux/mm.h>
#include <linux/huge_mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/sizes.h>

#define HIGH_BASE 0x1a6000000ULL
#define HIGH_BYTES (400UL * SZ_1M)
#define LOW_BASE 0xfc000000ULL
#define LOW_BYTES (64UL * SZ_1M)
#define FILE_NAME "virt_cma_pages"

struct pool_snapshot {
	unsigned int free_buddy;
	unsigned int free_pcp;
	unsigned int mapped;
	unsigned int referenced;
};

static struct proc_dir_entry *entry;

/* Only a single online CPU is supported. Match the pinned guest's list
 * indices and check the result against the exact PCP count under its lock. */
static int local_pages(struct per_cpu_pages *pcp, unsigned long start,
		       unsigned long count, unsigned long *bitmap)
{
	unsigned int total = 0;
	unsigned int list;

	for (list = 0; list < NR_PCP_LISTS; ++list) {
		struct page *head;
		unsigned int order = list / MIGRATE_PCPTYPES;
#ifdef CONFIG_TRANSPARENT_HUGEPAGE
		if (list >= NR_LOWORDER_PCP_LISTS)
			order = HPAGE_PMD_ORDER;
#endif
		list_for_each_entry(head, &pcp->lists[list], pcp_list) {
			unsigned long first = page_to_pfn(head);
			unsigned long pages = 1UL << order;
			unsigned long a = max(start, first);
			unsigned long z = min(start + count, first + pages);

			total += pages;
			if (a >= z)
				continue;
			if (find_next_bit(bitmap, z - start, a - start) < z - start)
				return -EINVAL;
			bitmap_set(bitmap, a - start, z - a);
		}
	}
	return total == pcp->count ? 0 : -EINVAL;
}

static int sample_pool(unsigned long start, unsigned long count,
		       unsigned long *bitmap, struct pool_snapshot *s)
{
	struct zone *zone;
	struct per_cpu_pages *pcp;
	unsigned long i, flags;
	int ret = -EINVAL;

	if (num_online_cpus() != 1 || !cpu_online(0) || !pfn_valid(start))
		return -ENODEV;
	zone = page_zone(pfn_to_page(start));
	for (i = start; i < start + count; ++i)
		if (!pfn_valid(i) || page_zone(pfn_to_page(i)) != zone)
			return -EINVAL;
	bitmap_zero(bitmap, count);
	pcp = per_cpu_ptr(zone->per_cpu_pageset, 0);
	/* Same order as draining a local free list. No output or allocation
	 * in the critical section. Drop both locks before reporting. */
	spin_lock_irqsave(&pcp->lock, flags);
	spin_lock(&zone->lock);
	if (local_pages(pcp, start, count, bitmap))
		goto out;
	for (i = 0; i < count; ++i) {
		struct page *page = pfn_to_page(start + i);
		bool local = test_bit(i, bitmap);
		bool buddy = is_free_buddy_page(page);
		int refs = page_count(page);

		if (PageReserved(page) || refs < 0 || (local && buddy) ||
		    ((local || buddy) != (refs == 0)))
			goto out;
		if (local)
			++s->free_pcp;
		else if (buddy)
			++s->free_buddy;
		else if (page_mapped(page))
			++s->mapped;
		else
			++s->referenced;
	}
	ret = 0;
out:
	spin_unlock(&zone->lock);
	spin_unlock_irqrestore(&pcp->lock, flags);
	return ret;
}

static int show_counts(struct seq_file *file, void *unused)
{
	struct pool_snapshot pools[2] = {};
	unsigned long *bitmap = bitmap_zalloc(HIGH_BYTES >> PAGE_SHIFT, GFP_KERNEL);
	int error, i;

	if (!bitmap)
		return -ENOMEM;
	error = sample_pool(LOW_BASE >> PAGE_SHIFT, LOW_BYTES >> PAGE_SHIFT, bitmap, &pools[0]);
	if (!error)
		error = sample_pool(HIGH_BASE >> PAGE_SHIFT, HIGH_BYTES >> PAGE_SHIFT, bitmap, &pools[1]);
	bitmap_free(bitmap);
	if (error)
		return error;
	for (i = 0; i < 2; ++i)
		seq_printf(file, "AREA %d %u %u %u %u\n", i, pools[i].free_buddy, pools[i].free_pcp,
			   pools[i].mapped, pools[i].referenced);
	return 0;
}

static int __init install_probe(void)
{
	struct device_node *node;
	struct reserved_mem *pool;
	const char *model;
	bool ok;

	if (PAGE_SIZE != SZ_4K || !of_machine_is_compatible("linux,dummy-virt") ||
	    of_property_read_string(of_chosen, "oppo-lab,model", &model) ||
	    strcmp(model, "VIRT ONLY 6144"))
		return -ENODEV;
	node = of_find_node_by_path("/reserved-memory/simulated-pool@1a6000000");
	if (!node)
		return -ENODEV;
	pool = of_reserved_mem_lookup(node);
	ok = of_device_is_compatible(node, "shared-dma-pool") && of_device_is_available(node) &&
	     of_property_present(node, "reusable") && !of_property_present(node, "no-map") &&
	     pool && pool->priv && pool->base == HIGH_BASE && pool->size == HIGH_BYTES;
	of_node_put(node);
	if (!ok)
		return -ENODEV;
	entry = proc_create_single(FILE_NAME, 0400, NULL, show_counts);
	return entry ? 0 : -ENOMEM;
}

static void __exit remove_probe(void)
{
	proc_remove(entry);
}

module_init(install_probe);
module_exit(remove_probe);
MODULE_LICENSE("GPL");
