TARGET        = fxt_policy
TARGET_POLICY = fxt

# the build rules, policy table and linker script of the os repository
POLICY_DIR := $(dir $(call select_from_repositories,src/trace/policy/policy.inc))

include $(POLICY_DIR)policy.inc

LD_SCRIPT := $(POLICY_DIR)policy.ld

# no calls of memcpy or memset for the byte loops: a policy has no library
CXX_OPT += -fno-tree-loop-distribute-patterns -fno-builtin

# policy.inc compiles without the optimization level of the build, the
# policy runs at every event
CXX_OPT += $(CC_OLEVEL)

vpath table.cc $(POLICY_DIR)
