#
# Host test of the super partition parser
#   make -C repos/muesli/src/server/super_block/test
#
# SHA-256 comes from the port 'hacl' (tool/ports/prepare_port hacl).
#
CXX       ?= g++
CXXFLAGS  ?= -std=c++20 -O1 -g -Wall -Wextra -fno-exceptions -fno-rtti
INC       := -I$(abspath ../../../../include)
HDRS      := $(wildcard ../../../../include/mueslios/*.h)

# HACL*'s C files, built without the sanitizers of the test
CFLAGS ?= -O2

HACL_PORT := $(shell $(abspath ../../../../../../tool/ports/current) hacl)
HACL_DIR  := $(HACL_PORT)/src/lib/hacl
HACL_INC  := -I$(HACL_DIR) -I$(HACL_DIR)/karamel/include -I$(HACL_DIR)/karamel/krmllib/dist/minimal

all: test_lp_metadata
	./test_lp_metadata
	./run.sh

test_lp_metadata: test_lp_metadata.cc $(HDRS) sha2.o
	$(CXX) $(CXXFLAGS) $(INC) -o $@ $< sha2.o

sha2.o: $(HACL_DIR)/Hacl_Hash_SHA2.c
	$(CC) $(CFLAGS) $(HACL_INC) -c -o $@ $<

clean:
	rm -f test_lp_metadata sha2.o

.PHONY: all clean
