// SPDX-License-Identifier: GPL-2.0-only
#include <linux/clk.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>

#include "pvr_bxm_mtk.h"

static irqreturn_t pvr_irq_handler(int irq, void *data)
{
	struct pvr_device *pvr = data;

	/*
	 * TODO: read real RGX IRQSTATUS/IRQCLEAR registers.
	 * For now we only acknowledge nothing and report IRQ_NONE to avoid
	 * spinning on an unknown device state.
	 */
	dev_dbg(pvr->dev, "IRQ %d (stub handler)\n", irq);
	return IRQ_NONE;
}

static int pvr_map_resources(struct pvr_device *pvr)
{
	struct platform_device *pdev = pvr->pdev;
	struct resource *res;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	pvr->regs = devm_ioremap_resource(pvr->dev, res);
	if (IS_ERR(pvr->regs))
		return dev_err_probe(pvr->dev, PTR_ERR(pvr->regs),
				     "failed to map GPU registers\n");
	pvr->regs_size = resource_size(res);

	pvr->irq = platform_get_irq(pdev, 0);
	if (pvr->irq < 0)
		return dev_err_probe(pvr->dev, pvr->irq, "failed to get IRQ\n");

	return 0;
}

static int pvr_optional_clocks(struct pvr_device *pvr)
{
	/*
	 * MT6855 vendor stack uses GED/gpufreq/mtk_gpu_hal/gpueb rather than a
	 * simple clk-bulk model exposed directly to this node. Keep optional.
	 */
	pvr->clk_core = devm_clk_get_optional(pvr->dev, "core");
	if (IS_ERR(pvr->clk_core))
		return PTR_ERR(pvr->clk_core);
	pvr->clk_mem = devm_clk_get_optional(pvr->dev, "mem");
	if (IS_ERR(pvr->clk_mem))
		return PTR_ERR(pvr->clk_mem);
	return 0;
}

int pvr_device_init(struct pvr_device *pvr)
{
	int ret;

	mutex_init(&pvr->lock);
	drmm_mutex_init(&pvr->drm, &pvr->lock);

	ret = pvr_map_resources(pvr);
	if (ret)
		return ret;

	ret = pvr_optional_clocks(pvr);
	if (ret)
		dev_warn(pvr->dev, "clock lookup failed (may be MTK-internal): %d\n", ret);

	/*
	 * TODO: real power sequencing for MT6855:
	 *  - power domain / gpueb handshake
	 *  - GED (GPU Extension Device) integration
	 *  - mtk_gpufreq_wrapper OPP/rail control
	 *  - vgpu/vsram regulators if exposed to Linux
	 *  - reset lines
	 *
	 * Do NOT enable runtime PM blindly; it may conflict with vendor power.
	 */

	ret = devm_request_irq(pvr->dev, pvr->irq, pvr_irq_handler, 0,
			       dev_name(pvr->dev), pvr);
	if (ret)
		return dev_err_probe(pvr->dev, ret, "failed to request IRQ\n");

	ret = pvr_fw_load(pvr);
	if (ret) {
		/*
		 * Firmware is required for a real GPU, but keep the DRM node
		 * loadable for inspection on systems where blobs are not present.
		 */
		dev_warn(pvr->dev,
			 "firmware not loaded (%d); GPU will remain non-functional\n",
			 ret);
	}

	ret = pvr_queue_init(pvr);
	if (ret)
		goto err_fw;

	pvr->initialized = true;
	dev_info(pvr->dev, "regs=0x%llx size=0x%llx irq=%d (skeleton)\n",
		 (unsigned long long)res_size(&pvr->pdev->resource[0]),
		 (unsigned long long)pvr->regs_size, pvr->irq);
	return 0;

err_fw:
	pvr_fw_unload(pvr);
	return ret;
}

void pvr_device_fini(struct pvr_device *pvr)
{
	pvr_queue_fini(pvr);
	pvr_fw_unload(pvr);
	pvr->initialized = false;
}
