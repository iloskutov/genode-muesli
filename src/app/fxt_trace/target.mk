TARGET = fxt_trace
SRC_CC = main.cc
LIBS   = base vfs

# the context switches of base-hw's kernel (ROM "sched_trace"), where the
# API of its Cpu_control service exists
ifneq ($(call select_from_repositories,include/cpu_control_session/sched_trace.h),)
CC_OPT += -DFXT_TRACE_SCHED
endif
