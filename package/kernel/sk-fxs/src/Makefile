obj-m += sk-fxs.o

PROSLIC := proslic
sk-fxs-objs := sk_fxs_main.o en75xx_voice_core.o en75xx_proslic_fw.o \
	$(PROSLIC)/src/proslic.o \
	$(PROSLIC)/src/si_voice.o \
	$(PROSLIC)/src/si_voice_version.o \
	$(PROSLIC)/src/si3218x_intf.o \
	$(PROSLIC)/custom/si3218x_LCCB_constants.o

ccflags-y += -I$(src) -I$(src)/include -I$(src)/$(PROSLIC)/inc \
	-I$(src)/$(PROSLIC)/custom
ccflags-y += -DSI3218X -DPROSLIC_LINUX_KERNEL
ccflags-y += -Wno-unused-but-set-variable -Wno-missing-prototypes
