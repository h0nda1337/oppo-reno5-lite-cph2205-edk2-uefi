// SPDX-License-Identifier: GPL-2.0-only
/* Observe an already bound platform device. No DMA, mapping or driver attachment. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/of_platform.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>

static int __init observe_owner(void)
{
	struct device_node *node, *pool;
	struct platform_device *pdev;
	struct reserved_mem *region;
	const struct of_device_id *match;
	const char *path, *compatible;

	if (of_machine_is_compatible("mediatek,MT6779")) {
		path = "/ssmr";
		compatible = "mediatek,trusted_mem";
	} else if (of_machine_is_compatible("linux,dummy-virt")) {
		path = "/cma-binding-probe";
		compatible = "oppo-lab,qemu-cma-consumer";
	} else {
		return -ENODEV;
	}
	node = of_find_node_by_path(path);
	if (!node || !of_device_is_available(node) || !of_device_is_compatible(node, compatible)) {
		of_node_put(node);
		return -ENODEV;
	}
	pdev = of_find_device_by_node(node);
	of_node_put(node);
	if (!pdev)
		return -ENODEV;

	device_lock(&pdev->dev);
	match = pdev->dev.driver ? of_match_device(pdev->dev.driver->of_match_table, &pdev->dev) : NULL;
	if (!match || strcmp(match->compatible, compatible)) {
		pr_info("RAM OWNER NO DRIVER\n");
		goto out;
	}
	pool = of_parse_phandle(pdev->dev.of_node, "memory-region", 0);
	region = NULL;
	if (pool && of_device_is_available(pool) && of_device_is_compatible(pool, "shared-dma-pool") &&
	    of_find_property(pool, "reusable", NULL) && !of_find_property(pool, "no-map", NULL))
		region = of_reserved_mem_lookup(pool);
	of_node_put(pool);
	/* The Linux shared-dma-pool CMA backend stores the area in rmem->priv
	 * and assigns that same area to the device on successful attachment. */
	if (region && region->size && region->priv && pdev->dev.cma_area == region->priv)
		pr_info("RAM OWNER BOUND base=%pa size=%pa driver=%s\n",
			&region->base, &region->size, pdev->dev.driver->name);
	else
		pr_info("RAM OWNER NO MATCH\n");
out:
	device_unlock(&pdev->dev);
	put_device(&pdev->dev);
	return 0;
}

module_init(observe_owner);

static void __exit forget_observation(void) {}
module_exit(forget_observation);
MODULE_LICENSE("GPL");
