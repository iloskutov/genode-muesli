#
# proprietary_import: one-time copy of the phone's proprietary files into
# /data/proprietary (POSIX; host test in test/)
#
TARGET = proprietary_import
SRC_CC = main.cc
LIBS   = posix stdcxx hacl

# libc's sys/types.h does not build with -Wconversion; plain aggregates
CC_CXX_WARN_STRICT_CONVERSION =
CC_CXX_WARN_STRICT            =
