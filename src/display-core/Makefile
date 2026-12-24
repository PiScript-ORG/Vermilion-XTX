# SPDX-License-Identifier: MIT
# Builds AMD's unmodified Display Core (Linux 6.8) for user space, plus the harness in src/.
#   make LINUX=/path/to/linux-6.8 [CC=clang] [OUT=build]
# LINUX needs drivers/gpu/drm/amd/{display,include,amdgpu}, drivers/gpu/drm/display and include/ of an unpacked linux-6.8.
LINUX ?= ../linux-6.8
# make's built-in default for CC is cc; override with CC=clang
JOBS ?= 3
OUT ?= build
R := $(CURDIR)
A := $(LINUX)/drivers/gpu/drm/amd
D := $(A)/display
Q ?= @

INC := -I$(R)/shim/include -I$(D)/dc/inc -I$(D)/dc/inc/hw -I$(D)/dc/clk_mgr -I$(D)/dc/hwss -I$(D)/dc/resource -I$(D)/dc/dsc \
  -I$(D)/dc/optc -I$(D)/modules/inc -I$(D)/modules/freesync -I$(D)/modules/color -I$(D)/modules/info_packet -I$(D)/modules/power \
  -I$(D)/dmub/inc -I$(D)/dc -I$(D) -I$(D)/include -I$(A)/include -I$(A)/include/asic_reg -I$(A)/amdgpu \
  -I$(A)/pm/swsmu/inc/pmfw_if -I$(abspath $(OUT))/linux-include
DEF := -DCONFIG_DRM_AMD_DC=1 -DCONFIG_DRM_AMD_DC_FP=1 -DBUILD_FEATURE_TIMING_SYNC=0 -D_GNU_SOURCE -D_DARWIN_C_SOURCE
# The kernel's own code generation switches that matter for the result: no strict aliasing, wrapping signed overflow, SSE2 doubles
# (x86-64 default), no fused multiply-add.
EXTRA ?=
CFLAGS_K := $(EXTRA) -std=gnu11 -O2 -g -fno-strict-aliasing -fno-common -fwrapv -ffp-contract=off -fno-omit-frame-pointer
WARN_K := -Wall -Wno-unused -Wno-missing-braces -Wno-format -Wno-pointer-sign -Wno-enum-conversion -Wno-unknown-warning-option \
  -Wno-tautological-compare -Wno-parentheses-equality -Wno-maybe-uninitialized -Wno-stringop-overflow -Wno-enum-compare
CFLAGS_H := $(CFLAGS_K) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare -Wno-pointer-sign -Wno-packed-not-aligned -Wno-address-of-packed-member

DC_SRC := $(shell cat $(R)/sources.txt)
DC_OBJ := $(patsubst %.c,$(OUT)/dc/%.o,$(DC_SRC))
DSC_OBJ := $(OUT)/drm/drm_dsc_helper.o
CORE := dcx_core dcx_dm dcx_env dcx_regs
SIMC := dcx_fake dcx_sink dcx_vbios dcx_case
objs = $(patsubst %,$(OUT)/src/%.o,$(1))
# every DC file sees the hook header (function name and line of register accesses for the log); dc_helper.c and dmub/ have their own
HOOK = $(if $(filter dc/dc_helper.c,$(1)),-include $(R)/shim/include/dcx_hook_helper.h,$(if $(filter dc/%,$(1)),-include $(R)/shim/include/dcx_hook.h,))

all: $(OUT)/dcoracle $(OUT)/phxdisplay_sim $(OUT)/phxdisplay_mac_sim
lib: $(OUT)/libdc.a

$(OUT)/linux-include/.stamp:
	$(Q)mkdir -p $(OUT)/linux-include/drm/display $(OUT)/linux-include/linux
	$(Q)for h in drm/display/drm_dp.h drm/display/drm_dsc.h drm/display/drm_dsc_helper.h drm/display/drm_hdcp.h \
	  drm/display/drm_hdcp_helper.h drm/amd_asic_type.h linux/hdmi.h; do ln -sf $(LINUX)/include/$$h $(OUT)/linux-include/$$h; done
	$(Q)touch $@

$(OUT)/dc/%.o: $(D)/%.c $(OUT)/linux-include/.stamp shim/include/dcx_kernel.h shim/include/dcx_hook.h shim/include/dcx_hook_helper.h
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS_K) $(WARN_K) $(DEF) $(INC) $(call HOOK,$*.c) -MMD -MP -c $< -o $@

$(DSC_OBJ): $(LINUX)/drivers/gpu/drm/display/drm_dsc_helper.c $(OUT)/linux-include/.stamp
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS_K) $(WARN_K) $(DEF) $(INC) -MMD -MP -c $< -o $@

$(OUT)/gen/dcx_regnames.inc: tools/gen_regs.py
	$(Q)python3 -I tools/gen_regs.py $(LINUX) $(OUT)/gen

$(OUT)/src/%.o: %.c $(OUT)/linux-include/.stamp $(OUT)/gen/dcx_regnames.inc
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS_H) $(DEF) $(INC) -I$(abspath $(OUT))/gen -I. -MMD -MP -c $< -o $@

$(OUT)/libdc.a: $(DC_OBJ) $(DSC_OBJ)
	$(Q)rm -f $@; ar rcs $@ $^

# the harness: AMD's code on the simulated card, every register access logged
$(OUT)/dcoracle: $(call objs,dcx_main $(CORE) $(SIMC)) $(OUT)/libdc.a
	$(Q)$(CC) -g -o $@ $^ -lm

# the program for real monitors, on the simulated card and through the boot kext's own code
$(OUT)/src/phxdisplay_sim.o: phxdisplay.c $(OUT)/linux-include/.stamp $(OUT)/gen/dcx_regnames.inc
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS_H) $(DEF) $(INC) -I$(abspath $(OUT))/gen -I. -DPHXDISPLAY_SIM -MMD -MP -c $< -o $@
$(OUT)/src/sim_glue.o: test/sim_glue.c $(OUT)/linux-include/.stamp $(OUT)/gen/dcx_regnames.inc
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS_H) $(DEF) $(INC) -I$(abspath $(OUT))/gen -I. -MMD -MP -c $< -o $@
$(OUT)/src/card_sim.o: test/card_sim.cpp $(OUT)/linux-include/.stamp $(OUT)/gen/dcx_regnames.inc
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CXX) -std=c++20 -O1 -g -Wall -Wextra -I../vermilion-boot -MMD -MP -c $< -o $@
$(OUT)/phxdisplay_sim: $(call objs,phxdisplay_sim sim_glue card_sim card $(CORE) $(SIMC)) $(OUT)/libdc.a
	$(Q)$(CXX) -g -o $@ $^ -lm

# the same with the macOS side (card_iokit.c) in between, on stand-ins for IOKit
$(OUT)/src/card_iokit_sim.o: card_iokit.c $(OUT)/linux-include/.stamp $(OUT)/gen/dcx_regnames.inc
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CC) -std=gnu11 -O1 -g -Wall -Wextra -Itest/mac -MMD -MP -c $< -o $@
$(OUT)/src/card_sim_iokit.o: test/card_sim.cpp $(OUT)/linux-include/.stamp $(OUT)/gen/dcx_regnames.inc
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CXX) -std=c++20 -O1 -g -Wall -Wextra -DSIM_IOKIT -Itest/mac -I../vermilion-boot -MMD -MP -c $< -o $@
$(OUT)/phxdisplay_mac_sim: $(call objs,phxdisplay_sim sim_glue card_sim_iokit card_iokit_sim card $(CORE) $(SIMC)) $(OUT)/libdc.a
	$(Q)$(CXX) -g -o $@ $^ -lm

# the program itself (macOS)
$(OUT)/phxdisplay: $(call objs,phxdisplay card card_iokit $(CORE)) $(OUT)/libdc.a
	$(Q)$(CC) -o $@ $^ -framework IOKit -framework CoreFoundation

clean:
	rm -rf $(OUT)
-include $(DC_OBJ:.o=.d) $(DSC_OBJ:.o=.d) $(wildcard $(OUT)/src/*.d)
.PHONY: all lib clean
