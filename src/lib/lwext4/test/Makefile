#
# Host tests of lwext4 (port lwext4)
#
# - power_cut.cc: the write order of the ext4 plug-in, power cuts on a
#   volatile write cache under lwext4
# - csum_seed.c: a volume with metadata_csum_seed whose UUID changed after
#   mkfs, read and written by lwext4, then checked by e2fsck
#
#   make -C repos/muesli/src/lib/lwext4/test [TRIALS=200]
#   make -C repos/muesli/src/lib/lwext4/test csum_seed_test
#
GENODE  := $(realpath ../../../../../..)
LWEXT4  := $(GENODE)/contrib/lwext4-$(shell cat ../../../../ports/lwext4.hash)/src/lib/lwext4
TRIALS  ?= 200
SEED    ?= 1

CC       ?= gcc
CXX      ?= g++
DEFS     := -DCONFIG_USE_DEFAULT_CFG=1 -DCONFIG_DEBUG_PRINTF=0 -DCONFIG_DEBUG_ASSERT=1 \
            -DCONFIG_BLOCK_DEV_CACHE_SIZE=1024
CFLAGS   := -O1 -g -w $(DEFS) -I$(LWEXT4)/include
CXXFLAGS := -std=c++20 -O1 -g -Wall $(DEFS) -I$(LWEXT4)/include -I../../../../include

OBJ := $(patsubst $(LWEXT4)/src/%.c,obj/%.o,$(wildcard $(LWEXT4)/src/*.c))

all: power_cut image csum_seed_test
	./power_cut image none     $(TRIALS) $(SEED) || true
	./power_cut image each     $(TRIALS) $(SEED)
	./power_cut image barriers $(TRIALS) $(SEED)

obj/%.o: $(LWEXT4)/src/%.c
	@mkdir -p obj
	$(CC) $(CFLAGS) -c $< -o $@

power_cut: power_cut.cc ../../../../include/lwext4/write_order.h $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ power_cut.cc $(OBJ)

# the store's format (Chacheli: src/app/chacheli/managed_option.h)
image:
	rm -f $@ && truncate -s 64M $@
	mkfs.ext4 -q -F -L MUESLI -b 4096 -I 256 -O ^metadata_csum \
	          -E nodiscard,lazy_itable_init=0,lazy_journal_init=0 $@

csum_seed: csum_seed.c $(OBJ)
	$(CC) $(CFLAGS) -I$(LWEXT4)/blockdev/linux -o $@ csum_seed.c \
	      $(LWEXT4)/blockdev/linux/file_dev.c $(OBJ)

# a tree of files, the volume made from it, then a new UUID: the seed of
# the metadata checksums stays the one of mkfs
csum_seed_test: csum_seed
	rm -rf seed_tree seed_image && mkdir -p seed_tree/sub
	for i in $$(seq 1 40); do head -c $$((i*997)) /dev/urandom > seed_tree/f$$i.bin; done
	for i in $$(seq 1 200); do echo $$i > seed_tree/sub/s$$i; done
	echo hello > seed_tree/b.txt
	mkfs.ext4 -q -b 4096 -O metadata_csum,metadata_csum_seed,^orphan_file \
	          -d seed_tree seed_image 32M
	tune2fs -U random seed_image > /dev/null
	bytes=$$(cat seed_tree/*.* seed_tree/sub/* | wc -c); \
	./csum_seed seed_image ro | tee seed.out; \
	grep -q " $$bytes bytes" seed.out || { echo "csum_seed: FAIL (bytes)"; exit 1; }
	./csum_seed seed_image rw
	e2fsck -fn seed_image > seed.fsck 2>&1 || { cat seed.fsck; echo "csum_seed: FAIL (e2fsck)"; exit 1; }
	@echo "csum_seed: PASS"

clean:
	rm -rf obj power_cut image image.cut.* image.first-failure.fsck *.out \
	       csum_seed seed_tree seed_image seed.fsck

.PHONY: all clean csum_seed_test
