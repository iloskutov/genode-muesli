#
# phone_data_import: the data of this phone (NV, CP signature, IMEIs, ...)
# into /data/device (POSIX; host test in test/)
#
TARGET = phone_data_import
SRC_CC = main.cc
LIBS   = posix stdcxx hacl

# libc's sys/types.h does not build with -Wconversion; plain aggregates
CC_CXX_WARN_STRICT_CONVERSION =
CC_CXX_WARN_STRICT            =
