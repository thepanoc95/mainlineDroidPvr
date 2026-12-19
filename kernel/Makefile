# Out-of-tree build for the PVR BXM MTK skeleton.
# This is a non-functional bring-up scaffold.

obj-m += pvr_bxm_mtk.o
pvr_bxm_mtk-y := pvr_drv.o pvr_device.o pvr_fw.o pvr_gem.o pvr_mmu.o pvr_queue.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
