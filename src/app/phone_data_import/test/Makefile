#
# Host test of phone_data_import (the same main.cc as the component)
#   make -C repos/muesli/src/app/phone_data_import/test
#
# MD5 and SHA-256 come from the port 'hacl' (tool/ports/prepare_port hacl), the device
# tree of the test is compiled with dtc.
#

BUILD ?= /tmp/phone_data_test.$(USER)

CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
            -I../../../../include

# HACL*'s C files, built without the sanitizers of the test
CFLAGS ?= -O2

HACL_PORT := $(shell $(abspath ../../../../../../tool/ports/current) hacl)
HACL_DIR  := $(HACL_PORT)/src/lib/hacl
HACL_INC  := -I$(HACL_DIR) -I$(HACL_DIR)/karamel/include -I$(HACL_DIR)/karamel/krmllib/dist/minimal

all: $(BUILD)/phone_data_import
	./run.sh $(BUILD)/phone_data_import $(BUILD)

$(BUILD)/phone_data_import: ../main.cc ../../../../include/mueslios/sha256.h $(BUILD)/md5.o $(BUILD)/sha2.o
	$(CXX) $(CXXFLAGS) -o $@ $< $(BUILD)/md5.o $(BUILD)/sha2.o

$(BUILD)/md5.o: $(HACL_DIR)/Hacl_Hash_MD5.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(HACL_INC) -c -o $@ $<

$(BUILD)/sha2.o: $(HACL_DIR)/Hacl_Hash_SHA2.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(HACL_INC) -c -o $@ $<

.PHONY: all
