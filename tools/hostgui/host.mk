HOST_CC ?= cc
HOST_BUILD := $(BUILD)/hostgui
HOST_FLAGS := -std=gnu11 -O2 -g -Wall -Wextra -ffreestanding -fno-builtin \
    -Iuser/include -Ikernel/include -include tools/hostgui/names.h -DPRIZMA_HOST -MMD -MP
HOST_APPS := desktop files terminal editor monitor settings sh ps cat echo ls mem uptime
HOST_BINS := $(addprefix $(HOST_BUILD)/bin/,$(HOST_APPS))
HOST_LIB := $(addprefix $(HOST_BUILD)/lib/,syscall.o stdio.o display_proto.o gfx.o font.o brand.o gui.o widgets.o string.o) $(HOST_BUILD)/desktop/render.o

$(HOST_BUILD)/%.o: user/%.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) $(HOST_FLAGS) -c $< -o $@

$(HOST_BUILD)/lib/string.o: kernel/src/lib/string.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) $(HOST_FLAGS) -c $< -o $@

$(HOST_BUILD)/kernel.o: tools/hostgui/kernel.c kernel/include/prizma/abi.h
	@mkdir -p $(dir $@)
	@$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra -Ikernel/include -c $< -o $@

$(HOST_BUILD)/libhost.a: $(HOST_LIB) $(HOST_BUILD)/kernel.o
	@$(AR) rcs $@ $^

$(HOST_BINS): $(HOST_BUILD)/bin/%: $(HOST_BUILD)/bin/%.o $(HOST_BUILD)/libhost.a
	@$(HOST_CC) $^ -o $@

.PHONY: screens
screens: $(HOST_BINS) $(INITRD)
	@python3 tools/hostgui/screens.py $(HOST_BUILD)/bin $(BUILD)/initrd $(BUILD)/screens

-include $(HOST_BINS:%=%.d) $(HOST_LIB:.o=.d)
