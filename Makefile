MODULE_NAME = graphics-engine
C_CODE = main.c screen.c seat.c desktop.c rect.c session.c reader.c windows.c evdev.c login.c lock.c logout.c share.c
ASM_CODE =
CLEAN =
ALL_TARGETS =

LDOPTS = $(STAGING)/lib/libauth.a $(STAGING)/lib/libdraw.a
ALL_OBJS = $(STAGING)/lib/libauth.a $(STAGING)/lib/libdraw.a

include $(BUILD_HELPERS)/Makefile.user
