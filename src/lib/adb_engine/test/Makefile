#
# Host tests of the adb protocol and of the log follow rule
#   make -C repos/muesli/src/lib/adb_engine/test
#
# The key check uses HACL*: its C files of the port 'hacl' (prepare it with
# 'tool/ports/prepare_port hacl') are built for the host and linked.
#
CC       ?= gcc
CXX      ?= g++
CFLAGS   ?= -std=gnu11 -O1 -g
CXXFLAGS ?= -std=c++20 -O1 -g -Wall -Wextra -fno-exceptions -fno-rtti

HACL_PORT := $(shell $(abspath ../../../../../../tool/ports/current) hacl)
HACL_DIR  := $(HACL_PORT)/src/lib/hacl
HACL_INC  := -I$(HACL_DIR) -I$(HACL_DIR)/karamel/include -I$(HACL_DIR)/karamel/krmllib/dist/minimal
HACL_OBJ  := hacl_Hacl_Hash_MD5.o hacl_Hacl_Bignum.o hacl_Hacl_Bignum32.o

INC   := -I$(abspath ../../../../include) -I$(abspath ../../../../../pixel/include)
HDRS  := $(wildcard ../../../../include/usb_gadget/*.h ../../../../include/adb/*.h \
                    ../../../../include/mueslios/*.h)
TESTS := test_adb test_adb_auth test_adb_sync test_adb_framer test_adb_service test_adb_shell_v2 \
         test_log_follow

all: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

test_%: test_%.cc $(HDRS) $(HACL_OBJ)
	$(CXX) $(CXXFLAGS) $(INC) -o $@ $< $(HACL_OBJ)

hacl_%.o: $(HACL_DIR)/%.c
	$(CC) $(CFLAGS) $(HACL_INC) -c -o $@ $<

clean:
	rm -f $(TESTS) $(HACL_OBJ)

.PHONY: all clean
