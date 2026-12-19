/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * PVR BXM (PowerVR B-Series BXM-8-256) - MTK platform skeleton
 *
 * This is a CLEAN-ROOM SCAFFOLD for bring-up work. It is NOT functional.
 * Real register layouts, firmware protocol, and power sequencing must be
 * implemented from documented sources / reverse engineering on your own device.
 */
#ifndef __PVR_BXM_MTK_H__
#define __PVR_BXM_MTK_H__

#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/io.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/types.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_gem.h>
#include <drm/drm_mm.h>

#define PVR_DRIVER_NAME "pvr-bxm-mtk"
#define PVR_DRIVER_DESC "PowerVR BXM-8-256 (MTK) skeleton"
#define PVR_DRIVER_DATE "20261219"
#define PVR_DRIVER_MAJOR 0
#define PVR_DRIVER_MINOR 1
#define PVR_DRIVER_PATCH 0

/* TODO: confirm from hardware/firmware. Vendor fw is "rgx.fw"/"rgx.sh". */
#define PVR_FW_NAME "rgx.fw"
#define PVR_FW_META_NAME "rgx.sh" /* vendor secondary/meta loader blob */

/*
 * Register block is mapped from DT reg. Offsets below are PLACEHOLDERS.
 * The real Rogue/BXM register map is not public here and must be derived
 * from a compatible documented source or careful RE.
 */
#define PVR_REG_CORE_ID        0x0000 /* placeholder */
#define PVR_REG_CORE_REVISION  0x0004 /* placeholder */

struct pvr_device {
	struct drm_device drm;
	struct platform_device *pdev;
	struct device *dev;

	void __iomem *regs;
	resource_size_t regs_size;
	int irq;

	/* MTK-specific handles (optional, platform-dependent) */
	struct clk *clk_core;
	struct clk *clk_mem;
	struct regulator *vgpu;
	struct regulator *vsram;
	struct pm_domain *pd;

	const struct firmware *fw;
	const struct firmware *fw_meta;

	struct mutex lock;

	/* very small GEM/mm bookkeeping for the skeleton */
	struct drm_mm mm;
	u64 vram_base;
	u64 vram_size;
	bool fw_loaded;
	bool initialized;
};

struct pvr_gem_object {
	struct drm_gem_object base;
	struct sg_table *sgt;
	void *vaddr;
	size_t size;
	bool kernel;
};

#define to_pvr_device(d) container_of(d, struct pvr_device, drm)
#define to_pvr_gem_object(obj) container_of(obj, struct pvr_gem_object, base)

int pvr_device_init(struct pvr_device *pvr);
void pvr_device_fini(struct pvr_device *pvr);
int pvr_fw_load(struct pvr_device *pvr);
void pvr_fw_unload(struct pvr_device *pvr);

int pvr_gem_create_ioctl(struct drm_device *drm, void *data,
			 struct drm_file *file);
struct drm_gem_object *pvr_gem_create_object(struct drm_device *drm, size_t size);

int pvr_queue_init(struct pvr_device *pvr);
void pvr_queue_fini(struct pvr_device *pvr);

#endif /* __PVR_BXM_MTK_H__ */
