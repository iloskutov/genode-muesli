#
# Host test of the hash functions
#   make -C repos/muesli/src/test/hash
#
G         = ../../../../..
CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O1 -g -Wall -Wextra -fno-exceptions -fno-rtti

all: test_hash
	./test_hash

test_hash: test_hash.cc ../../../include/hash/fnv.h
	$(CXX) $(CXXFLAGS) -I../../../include -I$(G)/repos/base/include/spec/arm_64 \
	       -I$(G)/repos/base/include/spec/64bit -I$(G)/repos/base/include -o $@ $<

clean:
	rm -f test_hash

.PHONY: all clean
