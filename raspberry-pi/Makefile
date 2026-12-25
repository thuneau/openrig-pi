CIRCLEHOME ?= ../../../work/circle04
ENGINE     = engine
ENGINE_OUT = engine/build
CAPTURE   ?=
ENGINE_CC  = $(CC)
ENGINE_AR  = $(AR)
OBJS = main.o kernel.o vendor/monocypher.o vendor/monocypher-ed25519.o
ifneq ($(RIG_WIFI),)
OBJS += wifi/firmware.o
LIBS	+= $(CIRCLEHOME)/addon/wlan/hostap/wpa_supplicant/libwpa_supplicant.a $(CIRCLEHOME)/addon/wlan/libwlan.a
endif
LIBS	+= $(ENGINE_OUT)/librigengine.a $(CIRCLEHOME)/addon/fatfs/libfatfs.a $(CIRCLEHOME)/addon/SDCard/libsdcard.a \
	   $(CIRCLEHOME)/lib/net/libnet.a \
	   $(CIRCLEHOME)/lib/sched/libsched.a \
	   $(CIRCLEHOME)/lib/sound/libsound.a \
	   $(CIRCLEHOME)/lib/usb/libusb.a \
	   $(CIRCLEHOME)/lib/input/libinput.a \
	   $(CIRCLEHOME)/lib/fs/libfs.a \
	   $(CIRCLEHOME)/lib/libcircle.a

ifneq ($(RIG_PUBLIC),)
DEFINE	+= -DRIG_PUBLIC
endif

include $(CIRCLEHOME)/Rules.mk
include engine/engine.mk

-include $(DEPS)
