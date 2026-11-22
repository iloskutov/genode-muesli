#
# Chacheli, the headless manager of MüesliOS: it takes sculpt_manager's
# GUI-free parts by vpath and include path (the child 'prepare' of runtime/);
# local headers come first, they shadow those of sculpt_manager with the same
# name
#
TARGET := chacheli

SCULPT_MANAGER_DIR := $(call select_from_repositories,src/app/sculpt_manager)

SRC_CC  := main.cc runtime/prepare.cc
LIBS    += base vfs
INC_DIR += $(PRG_DIR) $(SCULPT_MANAGER_DIR)

vpath %.cc $(PRG_DIR)
vpath %.cc $(SCULPT_MANAGER_DIR)
