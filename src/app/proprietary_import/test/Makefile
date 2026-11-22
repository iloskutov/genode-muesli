#
# Host test of proprietary_import (the same main.cc as the component) and
# tool/proprietary_bundle
#   make -C repos/muesli/src/app/proprietary_import/test
#
# SHA-256 comes from the port 'hacl' (tool/ports/prepare_port hacl).
#
CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O1 -g -Wall -Wextra -I../../../../include

# HACL*'s C files, built without the sanitizers of the test
CFLAGS ?= -O2

HACL_PORT := $(shell $(abspath ../../../../../../tool/ports/current) hacl)
HACL_DIR  := $(HACL_PORT)/src/lib/hacl
HACL_INC  := -I$(HACL_DIR) -I$(HACL_DIR)/karamel/include -I$(HACL_DIR)/karamel/krmllib/dist/minimal

all: proprietary_import
	./run.sh ./proprietary_import

proprietary_import: ../main.cc ../../../../include/mueslios/sha256.h sha2.o
	$(CXX) $(CXXFLAGS) -o $@ $< sha2.o

sha2.o: $(HACL_DIR)/Hacl_Hash_SHA2.c
	$(CC) $(CFLAGS) $(HACL_INC) -c -o $@ $<

clean:
	rm -f proprietary_import sha2.o

.PHONY: all clean
