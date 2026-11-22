#
# Löffeli ('lf'), the command line of MüesliOS: bash runs it in an adb
# shell, it reads /model and /report and edits /model
#
TARGET = loeffeli
SRC_CC = main.cc
LIBS   = base posix hacl
INC_DIR += $(PRG_DIR)

# libc's sys/types.h does not build with -Wconversion
CC_CXX_WARN_STRICT_CONVERSION =
