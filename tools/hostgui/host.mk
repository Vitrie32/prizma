HOST_CC ?= cc
HOST_BUILD := $(BUILD)/hostgui
HOST_FLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -ffreestanding -fno-builtin \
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

# Ufuk runs on the host with the real engine; the network side is the real libnet with TLS left out,
# so only file paths ("Sistem:/...") load. The objects are linked before libhost.a, which they need.
HOST_UFUK_OBJ := $(addprefix $(HOST_BUILD)/ufuk/,$(addsuffix .o,dom html css layout paint page image webfont)) \
    $(HOST_BUILD)/lib/net.o $(HOST_BUILD)/tlsstub.o
HOST_UFUK := $(HOST_BUILD)/bin/ufuk

$(HOST_BUILD)/tlsstub.o: tools/hostgui/tlsstub.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra -c $< -o $@

$(HOST_UFUK): $(HOST_BUILD)/bin/ufuk.o $(HOST_UFUK_OBJ) $(HOST_BUILD)/libhost.a
	@$(HOST_CC) $^ -o $@

# Engine test tool: renders one page to a PPM, or fuzzes the parser, CSS, layout and painting.
HOST_UFUKHOST_FLAGS := -std=gnu11 -Wall -Wextra -DPRIZMA_HOST -idirafter user/include -idirafter kernel/include
$(HOST_BUILD)/bin/ufukhost: tools/hostgui/ufukhost.c $(HOST_UFUK_OBJ) $(HOST_BUILD)/libhost.a
	@$(HOST_CC) $(HOST_UFUKHOST_FLAGS) -O2 -g $< $(filter-out %.c,$^) -o $@

# The same tool built with AddressSanitizer and UBSan; `make ufuk-fuzz` runs it over the pages in
# tools/hostgui/pages and the test pages (UFUK_FUZZ_ROUNDS mutations per page, UFUK_FUZZ_SEED).
HOST_ASAN := $(BUILD)/hostgui-asan
HOST_ASAN_FLAGS := $(filter-out -O2,$(HOST_FLAGS)) -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
HOST_ASAN_OBJ := $(addprefix $(HOST_ASAN)/,$(patsubst $(HOST_BUILD)/%,%,$(HOST_UFUK_OBJ) $(HOST_BUILD)/lib/syscall.o \
    $(HOST_BUILD)/lib/gfx.o $(HOST_BUILD)/lib/font.o $(HOST_BUILD)/lib/string.o))
UFUK_FUZZ_ROUNDS ?= 120
UFUK_FUZZ_SEED ?= 1
UFUK_FUZZ_PAGES := $(wildcard tools/hostgui/pages/*.html) $(wildcard user/root/etc/ufuk-test/*.html)

$(HOST_ASAN)/%.o: user/%.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) $(HOST_ASAN_FLAGS) -c $< -o $@
$(HOST_ASAN)/lib/string.o: kernel/src/lib/string.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) $(HOST_ASAN_FLAGS) -c $< -o $@
$(HOST_ASAN)/tlsstub.o: tools/hostgui/tlsstub.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) -std=gnu11 -O1 -g -fsanitize=address,undefined -c $< -o $@
$(HOST_ASAN)/ufukhost: tools/hostgui/ufukhost.c $(HOST_ASAN_OBJ) $(HOST_BUILD)/kernel.o
	@$(HOST_CC) $(HOST_UFUKHOST_FLAGS) -O1 -g -fsanitize=address,undefined $< $(filter-out %.c,$^) -o $@

.PHONY: ufuk-fuzz
ufuk-fuzz: $(HOST_ASAN)/ufukhost $(INITRD)
	@mkdir -p $(BUILD)/ufuk-fuzz
	@cd $(BUILD)/ufuk-fuzz && PZ_HOST_ROOT=$(CURDIR)/$(BUILD)/initrd $(CURDIR)/$< fuzz $(UFUK_FUZZ_SEED) $(UFUK_FUZZ_ROUNDS) \
		$(addprefix $(CURDIR)/,$(UFUK_FUZZ_PAGES))

.PHONY: screens
screens: $(HOST_BINS) $(HOST_UFUK) $(INITRD)
	@python3 tools/hostgui/screens.py $(HOST_BUILD)/bin $(BUILD)/initrd $(BUILD)/screens

-include $(HOST_BINS:%=%.d) $(HOST_LIB:.o=.d) $(HOST_UFUK_OBJ:.o=.d) $(HOST_BUILD)/bin/ufuk.d
