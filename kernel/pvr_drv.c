// SPDX-License-Identifier: GPL-2.0-only
/*
 * DRM driver skeleton for PowerVR BXM-8-256 on MediaTek MT6855.
 *
 * This binds to the DT node compatible "mediatek,rgx" (as seen on cancunf)
 * and provides the minimal DRM device lifecycle. It is intentionally
 * conservative: it does NOT attempt to power up or submit to the GPU without
 * the real platform/power/firmware protocol.
 */

#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>

#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_print.h>

#include "pvr_bxm_mtk.h"
#include "uapi/pvr_drm.h"

static int pvr_drm_open(struct drm_device *drm, struct drm_file *file)
{
	struct pvr_device *pvr = to_pvr_device(drm);

	dev_dbg(pvr->dev, "drm open by %s pid=%d\n", current->comm, current->pid);
	return 0;
}

static void pvr_drm_postclose(struct drm_device *drm, struct drm_file *file)
{
	struct pvr_device *pvr = to_pvr_device(drm);
	dev_dbg(pvr->dev, "drm close by %s pid=%d\n", current->comm, current->pid);
}

static const struct drm_ioctl_desc pvr_ioctls[] = {
	/* Placeholder UAPI; returns -ENOSYS until implemented. */
	DRM_IOCTL_DEF_DRV(PVR_DEV_INFO, drm_noop, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(PVR_GEM_CREATE, pvr_gem_create_ioctl, DRM_RENDER_ALLOW),
};

DEFINE_DRM_GEM_FOPS(pvr_drm_fops);

static const struct drm_driver pvr_drm_driver = {
	.driver_features	= DRIVER_GEM | DRIVER_RENDER | DRIVER_SYNCOBJ,
	.name			= PVR_DRIVER_NAME,
	.desc			= PVR_DRIVER_DESC,
	.date			= PVR_DRIVER_DATE,
	.major			= PVR_DRIVER_MAJOR,
	.minor			= PVR_DRIVER_MINOR,
	.patchlevel		= PVR_DRIVER_PATCH,

	.fops			= &pvr_drm_fops,
	.open			= pvr_drm_open,
	.postclose		= pvr_drm_postclose,

	.ioctls			= pvr_ioctls,
	.num_ioctls		= ARRAY_SIZE(pvr_ioctls),
};

static int pvr_probe(struct platform_device *pdev)
{
	struct pvr_device *pvr;
	struct drm_device *drm;
	int ret;

	pvr = devm_drm_dev_alloc(&pdev->dev, &pvr_drm_driver,
				 struct pvr_device, drm);
	if (IS_ERR(pvr))
		return PTR_ERR(pvr);

	drm = &pvr->drm;
	pvr->pdev = pdev;
	pvr->dev = &pdev->dev;
	platform_set_drvdata(pdev, drm);

	ret = pvr_device_init(pvr);
	if (ret)
		return ret;

	ret = drm_dev_register(drm, 0);
	if (ret) {
		dev_err(&pdev->dev, "drm_dev_register failed: %d\n", ret);
		pvr_device_fini(pvr);
		return ret;
	}

	dev_info(&pdev->dev,
		 "PVR BXM skeleton bound to %pOF (render node only, non-functional)\n",
		 pdev->dev.of_node);
	return 0;
}

static int pvr_remove(struct platform_device *pdev)
{
	struct drm_device *drm = platform_get_drvdata(pdev);
	struct pvr_device *pvr = to_pvr_device(drm);

	drm_dev_unreg(drm);
	pvr_device_fini(pvr);
	return 0;
}

static const struct of_device_id pvr_of_match[] = {
	/* Matches the observed MT6855 node: compatible = "mediatek,rgx" */
	{ .compatible = "mediatek,rgx" },
	/* Future generic names if a mainline binding is agreed upon */
	{ .compatible = "img,bxm-8-256" },
	{ .compatible = "img,powervr-bxm" },
	{}
};
MODULE_DEVICE_TABLE(of, pvr_of_match);

static struct platform_driver pvr_platform_driver = {
	.probe  = pvr_probe,
	.remove = pvr_remove,
	.driver = {
		.name = "pvr-bxm-mtk",
		.of_match_table = pvr_of_match,
		.pm = NULL, /* TODO: add runtime PM once power sequencing is known */
	},
};

module_platform_driver(pvr_platform_driver);

MODULE_AUTHOR("mainlineDroidPvr scaffold");
MODULE_DESCRIPTION("PowerVR BXM-8-256 (MT6855) DRM skeleton - non-functional");
MODULE_LICENSE("Dual MIT/GPL");
MODULE_IMPORT_NS(DMA_BUF);
