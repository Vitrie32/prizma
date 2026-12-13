HOST_CC ?= cc
HOST_BUILD := $(BUILD)/hostgui
HOST_FLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -ffreestanding -fno-builtin \
    -Iuser/include -Ikernel/include -include tools/hostgui/names.h -DPRIZMA_HOST -MMD -MP
HOST_APPS := desktop files terminal editor monitor settings sh ps cat echo ls mem uptime
HOST_BINS := $(addprefix $(HOST_BUILD)/bin/,$(HOST_APPS))
HOST_LIB := $(addprefix $(HOST_BUILD)/lib/,syscall.o stdio.o display_proto.o gfx.o font.o brand.o gui.o widgets.o string.o) $(HOST_BUILD)/desktop/render.o $(HOST_BUILD)/desktop/pack.o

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
#
# Page scripting: QuickJS and the two files that use it are built with the host headers and libc (they
# see no Prizma names); jsio.c, which talks to the operating system, goes through the usual host flags.
HOST_QJS_DIR := user/third_party/quickjs
HOST_QJS_DEFS := -DCONFIG_VERSION='"$(shell cat $(HOST_QJS_DIR)/VERSION)"'
HOST_QJS_OBJ := $(addprefix $(HOST_BUILD)/quickjs/,quickjs.o libregexp.o libunicode.o cutils.o dtoa.o)
HOST_JS_FLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -DPRIZMA_HOST -idirafter user/include -idirafter kernel/include \
    -isystem $(HOST_QJS_DIR) $(HOST_QJS_DEFS) -MMD -MP
HOST_UFUK_OBJ := $(addprefix $(HOST_BUILD)/ufuk/,$(addsuffix .o,dom html css layout paint page image svg webfont js jsnative jsio)) \
    $(HOST_QJS_OBJ) $(HOST_BUILD)/lib/net.o $(HOST_BUILD)/tlsstub.o
HOST_UFUK := $(HOST_BUILD)/bin/ufuk

$(HOST_BUILD)/tlsstub.o: tools/hostgui/tlsstub.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) -std=gnu11 -O2 -g -Wall -Wextra -c $< -o $@

$(HOST_BUILD)/quickjs/%.o: $(HOST_QJS_DIR)/%.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) -O2 -w -D_GNU_SOURCE -funsigned-char -fwrapv -DCONFIG_NO_ATOMICS $(HOST_QJS_DEFS) -I$(HOST_QJS_DIR) -c $< -o $@
$(HOST_BUILD)/ufuk/js.o $(HOST_BUILD)/ufuk/jsnative.o: $(HOST_BUILD)/ufuk/%.o: user/ufuk/%.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) $(HOST_JS_FLAGS) -c $< -o $@

$(HOST_UFUK): $(HOST_BUILD)/bin/ufuk.o $(HOST_UFUK_OBJ) $(HOST_BUILD)/libhost.a
	@$(HOST_CC) $^ -o $@ -lm

$(HOST_BUILD)/lib/net.o: private HOST_FLAGS += -Dnet_fetch=real_net_fetch -Dnet_post=real_net_post

# Engine test tool: renders one page to a PPM, or fuzzes the parser, CSS, layout and painting.
HOST_UFUKHOST_FLAGS := -std=gnu11 -Wall -Wextra -DPRIZMA_HOST -idirafter user/include -idirafter kernel/include
$(HOST_BUILD)/bin/ufukhost: tools/hostgui/ufukhost.c $(HOST_UFUK_OBJ) $(HOST_BUILD)/libhost.a
	@$(HOST_CC) $(HOST_UFUKHOST_FLAGS) -O2 -g $< $(filter-out %.c,$^) -o $@ -lm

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
$(HOST_ASAN)/quickjs/%.o: $(HOST_QJS_DIR)/%.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) -O1 -g -w -D_GNU_SOURCE -funsigned-char -fwrapv -DCONFIG_NO_ATOMICS $(HOST_QJS_DEFS) -I$(HOST_QJS_DIR) -fsanitize=address,undefined -c $< -o $@
$(HOST_ASAN)/ufuk/js.o $(HOST_ASAN)/ufuk/jsnative.o: $(HOST_ASAN)/ufuk/%.o: user/ufuk/%.c tools/hostgui/host.mk
	@mkdir -p $(dir $@)
	@$(HOST_CC) $(filter-out -O2,$(HOST_JS_FLAGS)) -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -c $< -o $@
$(HOST_ASAN)/lib/net.o: private HOST_ASAN_FLAGS += -Dnet_fetch=real_net_fetch -Dnet_post=real_net_post
$(HOST_ASAN)/ufukhost: tools/hostgui/ufukhost.c $(HOST_ASAN_OBJ) $(HOST_BUILD)/kernel.o
	@$(HOST_CC) $(HOST_UFUKHOST_FLAGS) -O1 -g -fsanitize=address,undefined $< $(filter-out %.c,$^) -o $@ -lm

.PHONY: ufuk-fuzz
ufuk-fuzz: $(HOST_ASAN)/ufukhost $(INITRD)
	@mkdir -p $(BUILD)/ufuk-fuzz
	@cd $(BUILD)/ufuk-fuzz && PZ_HOST_ROOT=$(CURDIR)/$(BUILD)/initrd $(CURDIR)/$< fuzz $(UFUK_FUZZ_SEED) $(UFUK_FUZZ_ROUNDS) \
		$(addprefix $(CURDIR)/,$(UFUK_FUZZ_PAGES))

.PHONY: screens
screens: $(HOST_BINS) $(HOST_UFUK) $(INITRD)
	@python3 tools/hostgui/screens.py $(HOST_BUILD)/bin $(BUILD)/initrd $(BUILD)/screens

-include $(HOST_BINS:%=%.d) $(HOST_LIB:.o=.d) $(filter-out %/quickjs/%,$(HOST_UFUK_OBJ:.o=.d)) $(HOST_BUILD)/bin/ufuk.d $(filter-out %/quickjs/%,$(HOST_ASAN_OBJ:.o=.d))
