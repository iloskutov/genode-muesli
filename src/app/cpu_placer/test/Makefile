#
# Host tests of the policy "performance" of cpu_placer
#   make -C repos/muesli/src/app/cpu_placer/test
#
CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O2 -g -Wall -Wextra -fno-exceptions -fno-rtti

TESTS := test_noise test_governor

all: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

test_%: test_%.cc ../performance.h ../governor.h
	$(CXX) $(CXXFLAGS) -o $@ $<

clean:
	rm -f $(TESTS)

.PHONY: all clean
