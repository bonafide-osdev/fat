MODULE_NAME = fat
C_CODE = main.c detect.c table.c fat12.c names.c file.c write.c
ASM_CODE =
CLEAN =
ALL_TARGETS =

LDOPTS = $(STAGING)/lib/libfsdriver.a $(STAGING)/lib/libdevmgr.a
ALL_OBJS = $(STAGING)/lib/libfsdriver.a $(STAGING)/lib/libdevmgr.a

include $(BUILD_HELPERS)/Makefile.user
