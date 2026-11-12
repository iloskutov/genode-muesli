TARGET  = tcp_adb
SRC_CC  = main.cc
INC_DIR += $(call select_from_repositories,src/lib/adb_engine)
LIBS    = base libc sandbox vfs hacl
CC_CXX_WARN_STRICT_CONVERSION =
