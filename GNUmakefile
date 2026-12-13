# Prizma build. Targets:
#   make            build the kernel and a hybrid BIOS/UEFI ISO (build/prizma.iso)
#   make run        boot the ISO in QEMU (BIOS), serial on this terminal
#   make run-uefi   boot the ISO in QEMU with OVMF (UEFI)
#   make test       headless boot with the "selftest" command line; exits 0 on pass
#   make clean      remove build output (keeps the fetched Limine)
#   make distclean  also remove the fetched Limine

MAKEFLAGS += -rR
.DEFAULT_GOAL := all
# Older mtools reject images whose size is not a whole number of "tracks"; ours are plain files.
export MTOOLS_SKIP_CHECK := 1
.SUFFIXES:

CC      := clang
LD      := ld.lld
AR      := llvm-ar
QEMU    := qemu-system-x86_64
OVMF    ?= $(firstword $(wildcard /usr/share/edk2/x64/OVMF.4m.fd /usr/share/ovmf/x64/OVMF.4m.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/ovmf/OVMF.fd))
LIMINE_BRANCH := v9.x-binary

BUILD   := build
KERNEL  := $(BUILD)/prizma.elf
ISO     := $(BUILD)/prizma.iso
TESTISO := $(BUILD)/prizma-test.iso
INITRD  := $(BUILD)/initrd.tar

CFLAGS := --target=x86_64-unknown-none-elf -std=gnu11 -O2 -g -pipe \
	-Wall -Wextra -Werror=implicit-function-declaration \
	-ffreestanding -fno-stack-protector -fno-stack-check -fno-lto -fno-PIC \
	-fno-omit-frame-pointer -ffunction-sections -fdata-sections \
	-m64 -march=x86-64 -mno-80387 -mno-mmx -mno-sse -mno-sse2 -mno-red-zone \
	-mcmodel=kernel -DLIMINE_API_REVISION=3 -Ikernel/include -MMD -MP
ASFLAGS := --target=x86_64-unknown-none-elf -Ikernel/include -MMD -MP
LDFLAGS := -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 --gc-sections -T kernel/linker.ld

CSRC := $(shell find kernel/src -name '*.c')
SSRC := $(shell find kernel/src -name '*.S')
OBJ  := $(CSRC:%.c=$(BUILD)/%.c.o) $(SSRC:%.S=$(BUILD)/%.S.o)

USER_BUILD := $(BUILD)/user
USER_CFLAGS := --target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding \
    -fno-stack-protector -fno-pic -fno-pie -mno-mmx -mno-80387 \
    -O2 -g -Wall -Wextra -Werror=implicit-function-declaration -ffunction-sections -fdata-sections \
    -Iuser/include -Ikernel/include -Iuser/third_party/bearssl/inc -MMD -MP
USER_LDFLAGS := -m elf_x86_64 -static -nostdlib -z max-page-size=0x1000 --gc-sections -T user/user.ld
GUI_PROGRAMS := desktop terminal files editor monitor settings
USER_PROGRAMS := init sh ls cat echo ps mem uptime hello mkdir rm mv cp touch ping fetch netinfo utest fstest nettest crash js jstest $(GUI_PROGRAMS)
# wintest runs the Windows test programs, which exist only when MinGW-w64 is installed (see user/win/win.mk).
USER_PROGRAMS += $(if $(shell command -v x86_64-w64-mingw32-gcc 2>/dev/null),wintest)
GUI_BINS := $(addprefix $(USER_BUILD)/bin/,$(GUI_PROGRAMS))
USER_BINS := $(addprefix $(USER_BUILD)/bin/,$(USER_PROGRAMS))
QJS_DIR := user/third_party/quickjs
QJS_LIB := $(USER_BUILD)/libquickjs.a
MUSL_DIR := user/third_party/musl-math
MUSL_OBJ := $(patsubst $(MUSL_DIR)/src/%.c,$(USER_BUILD)/musl-math/%.o,$(wildcard $(MUSL_DIR)/src/*.c))
USER_LIBOBJ := $(addprefix $(USER_BUILD)/lib/,syscall.o malloc.o stdio.o string.o printf.o libc_extra.o net.o tls.o tls_anchors.o libc_js.o fprintf.o vsnprintf.o setjmp.o callstack.o) $(MUSL_OBJ)
GFX_OBJ := $(addprefix $(USER_BUILD)/lib/,gfx.o font.o brand.o)
GUI_OBJ := $(addprefix $(USER_BUILD)/lib/,display_proto.o gui.o widgets.o)
GFX_LIB := $(USER_BUILD)/libgfx.a
GUI_LIB := $(USER_BUILD)/libgui.a
DESKTOP_RENDER := $(addprefix $(USER_BUILD)/desktop/,render.o pack.o)
USER_CRT := $(USER_BUILD)/lib/crt0.o
USER_LIB := $(USER_BUILD)/libc.a
# Defined before the link rules below: prerequisites are expanded when a rule is read.
BEARSSL_SRC := $(shell find user/third_party/bearssl/src -name '*.c')
BEARSSL_OBJ := $(BEARSSL_SRC:user/third_party/bearssl/src/%.c=$(USER_BUILD)/bearssl/%.o)
BEARSSL_LIB := $(USER_BUILD)/libbearssl.a
ROOT_INPUTS := $(shell find user/root)

# ---- Ufuk (Skyline) web browser: engine library in user/ufuk, window in user/bin/ufuk.c ----
UFUK_OBJ := $(addprefix $(USER_BUILD)/ufuk/,$(addsuffix .o,dom html css layout paint page image svg webfont js jsnative jsio))
UFUK_QJS_FLAGS := -isystem user/third_party/quickjs -DCONFIG_VERSION='"$(shell cat user/third_party/quickjs/VERSION)"'
$(USER_BUILD)/ufuk/js.o $(USER_BUILD)/ufuk/jsnative.o: private USER_CFLAGS += $(UFUK_QJS_FLAGS)
UFUK_LIB := $(USER_BUILD)/libufuk.a
USER_PROGRAMS += ufuk
USER_BINS += $(USER_BUILD)/bin/ufuk
$(UFUK_LIB): $(UFUK_OBJ)
	@echo "  AR   $@"
	@rm -f $@
	@$(AR) rcs $@ $^
$(USER_BUILD)/bin/ufuk: private APP_LIBS := $(UFUK_LIB) $(QJS_LIB) $(GUI_LIB) $(GFX_LIB)
$(USER_BUILD)/bin/ufuk: $(UFUK_LIB) $(QJS_LIB) $(GUI_LIB) $(GFX_LIB)
# The browser font atlas is a committed snapshot (like ui.pzf); `make webfont` regenerates it.
.PHONY: webfont
webfont:
	python3 tools/mkfont.py --web user/root/fonts/web.pzf --noto "$(NOTO_DIR)" --mono "$(MONO_FONT)"
-include $(UFUK_OBJ:.o=.d)

include user/win/win.mk

# The persistent disk lives next to the sources (not in build/) so `make clean` keeps your files.
DISK      := disk.img
DISK_MB   := 64
diskflags = -boot d -drive file=$(1),if=none,id=d0,format=raw -device virtio-blk-pci,drive=d0,disable-legacy=off

QEMUFLAGS := -M q35,vmport=on -m 1G -no-reboot -serial stdio -rtc base=localtime $(if $(wildcard /dev/kvm),-accel kvm -cpu host,) \
	$(call diskflags,$(DISK)) -netdev user,id=n0 -device virtio-net-pci,netdev=n0,disable-legacy=off

.PHONY: all kernel run run-uefi test clean distclean

# A FAT32 image (mkfs.fat + mtools) that also opens on the host: mdir -i disk.img ::/
# $(1) = image path. Built under a temporary name so an interrupted build leaves no half image.
define make_disk
	@echo "  DISK $(1)"
	@rm -f $(1).new
	@mkfs.fat -C -F 32 -s 1 -n PRIZMA $(1).new $$(($(DISK_MB) * 1024)) > $(BUILD)/mkfs.log || { cat $(BUILD)/mkfs.log; exit 1; }
	@printf 'Prizma diskine ho\305\237 geldin!\nBu klas\303\266rdeki dosyalar yeniden ba\305\237latt\304\261\304\237\304\261nda da kal\304\261r.\n' > $(BUILD)/welcome.txt
	@mmd -i $(1).new ::/Belgeler
	@LC_ALL=C.UTF-8 mcopy -i $(1).new $(BUILD)/welcome.txt "::/$$(printf 'Ho\305\237 geldin.txt')"
	@mv -f $(1).new $(1)
endef

$(DISK):
	@mkdir -p $(BUILD)
	$(call make_disk,$@)
all: $(ISO)
kernel: $(KERNEL)

$(BUILD)/%.c.o: %.c GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  CC   $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.S.o: %.S GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  AS   $<"
	@$(CC) $(ASFLAGS) -c $< -o $@

$(KERNEL): $(OBJ) kernel/linker.ld
	@echo "  LD   $@"
	@$(LD) $(LDFLAGS) $(OBJ) -o $@

$(USER_BUILD)/%.o: user/%.c GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  CC   $<"
	@$(CC) $(USER_CFLAGS) -c $< -o $@

$(USER_BUILD)/lib/%.o: kernel/src/lib/%.c GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  CC   $< (user)"
	@$(CC) $(USER_CFLAGS) -c $< -o $@

$(USER_BUILD)/lib/%.o: user/lib/%.S GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  AS   $<"
	@$(CC) $(ASFLAGS) -c $< -o $@

$(USER_CRT): user/lib/crt0.S GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  AS   $<"
	@$(CC) $(ASFLAGS) -c $< -o $@

$(GFX_LIB): $(GFX_OBJ)
$(GUI_LIB): $(GUI_OBJ)
$(USER_LIB): $(USER_LIBOBJ)
$(USER_LIB) $(GFX_LIB) $(GUI_LIB):
	@echo "  AR   $@"
	@rm -f $@
	@$(AR) rcs $@ $^

$(GUI_BINS): private APP_LIBS := $(GUI_LIB) $(GFX_LIB)
$(GUI_BINS): $(GUI_LIB) $(GFX_LIB)
$(USER_BUILD)/bin/js $(USER_BUILD)/bin/jstest: private APP_LIBS := $(QJS_LIB)
$(USER_BUILD)/bin/js $(USER_BUILD)/bin/jstest: $(QJS_LIB)
$(USER_BUILD)/bin/desktop: private APP_OBJ := $(DESKTOP_RENDER)
$(USER_BUILD)/bin/desktop: $(DESKTOP_RENDER)
$(USER_BINS): $(USER_BUILD)/bin/%: $(USER_BUILD)/bin/%.o $(USER_CRT) $(USER_LIB) $(BEARSSL_LIB) user/user.ld
	@echo "  LD   $@"
	@$(LD) $(USER_LDFLAGS) $(USER_CRT) $(USER_BUILD)/bin/$(@F).o $(APP_OBJ) $(APP_LIBS) $(USER_LIB) $(BEARSSL_LIB) -o $@

# BearSSL (TLS for https), vendored unchanged under user/third_party/bearssl. Built without
# our warning flags: it is third-party code. No OS entropy source is configured in it; tls.c
# seeds it with RDRAND and timer jitter.
BEARSSL_CFLAGS := $(filter-out -Wall -Wextra -g -MMD -MP,$(USER_CFLAGS)) -w -Iuser/third_party/bearssl/src
$(USER_BUILD)/bearssl/%.o: user/third_party/bearssl/src/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(BEARSSL_CFLAGS) -c $< -o $@
$(BEARSSL_LIB): $(BEARSSL_OBJ)
	@echo "  AR   $@ ($(words $^) files)"
	@$(AR) rcs $@.new $^ && mv -f $@.new $@

# QuickJS (JavaScript engine) and the musl libm it needs, both vendored under user/third_party.
# Third-party code: built without our warning flags. libm goes into libc.a (MUSL_OBJ above);
# libquickjs.a is linked ahead of it by the programs that embed the engine (js, jstest). The
# printf.c copy in the user library is renamed: user/lib/vsnprintf.c adds float formatting.
QJS_OBJ := $(addprefix $(USER_BUILD)/quickjs/,quickjs.o libregexp.o libunicode.o cutils.o dtoa.o)
QJS_VERSION_FLAG := -DCONFIG_VERSION='"$(shell cat $(QJS_DIR)/VERSION)"'
QJS_CFLAGS := $(filter-out -Wall -Wextra -g -MMD -MP,$(USER_CFLAGS)) -w -funsigned-char -fwrapv \
	-I$(QJS_DIR) $(QJS_VERSION_FLAG) -DCONFIG_NO_ATOMICS
$(USER_BUILD)/quickjs/%.o: $(QJS_DIR)/%.c GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  CC   $< (quickjs)"
	@$(CC) $(QJS_CFLAGS) -c $< -o $@
$(QJS_LIB): $(QJS_OBJ)
	@echo "  AR   $@"
	@rm -f $@
	@$(AR) rcs $@ $^

MUSL_CFLAGS := $(filter-out -Wall -Wextra -g -MMD -MP -mno-80387,$(USER_CFLAGS)) -w -mlong-double-64 \
	-include features.h -I$(MUSL_DIR)/shim -I$(MUSL_DIR)/src
$(USER_BUILD)/musl-math/%.o: $(MUSL_DIR)/src/%.c GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  CC   $< (musl)"
	@$(CC) $(MUSL_CFLAGS) -c $< -o $@

$(USER_BUILD)/lib/printf.o: private USER_CFLAGS += -Dvsnprintf=__vsnprintf_basic -Dsnprintf=__snprintf_basic
$(USER_BUILD)/bin/js.o $(USER_BUILD)/bin/jstest.o: private USER_CFLAGS += -isystem $(QJS_DIR) $(QJS_VERSION_FLAG)

NOTO_DIR ?= /usr/share/fonts/noto
MONO_FONT ?= /usr/share/fonts/TTF/DejaVuSansMono.ttf
FONT_INPUTS := $(addprefix $(NOTO_DIR)/NotoSans-,Regular.ttf Medium.ttf Bold.ttf) $(MONO_FONT)
FONT_ATLAS := $(BUILD)/fonts/ui.pzf

FONT_SNAPSHOT := user/root/fonts/ui.pzf
FONT_LICENSES := docs/Noto-OFL.txt docs/DejaVu-LICENSE

$(FONT_ATLAS): tools/mkfont.py $(wildcard $(FONT_INPUTS)) $(FONT_SNAPSHOT)
	@mkdir -p $(dir $@)
	@if test "$(words $(wildcard $(FONT_INPUTS)))" = 4 && python3 -c 'from PIL import ImageFont' 2>/dev/null; then \
		python3 $< $@ --noto "$(NOTO_DIR)" --mono "$(MONO_FONT)"; \
	else cp $(FONT_SNAPSHOT) $@; fi

$(INITRD): tools/mkinitrd.py $(FONT_ATLAS) $(FONT_LICENSES) $(USER_BINS) $(WINEXE) $(WIN_TEST_EXES) $(ROOT_INPUTS) GNUmakefile
	@echo "  TAR  $@"
	@rm -rf $(BUILD)/initrd
	@# The initrd becomes the Sistem: volume. Sources keep plain ASCII names; the
	@# user-facing Turkish names are given here.
	@mkdir -p $(BUILD)/initrd/Programlar $(BUILD)/initrd/Ayarlar "$(BUILD)/initrd/$$(printf 'Yaz\304\261 Tipleri')"
	@cp -R user/root/etc/. $(BUILD)/initrd/Ayarlar/
	@cp -R user/root/fonts/. $(FONT_ATLAS) $(FONT_LICENSES) "$(BUILD)/initrd/$$(printf 'Yaz\304\261 Tipleri')/"
	@cp user/root/README "$(BUILD)/initrd/Beni oku.txt"
	@cp $(USER_BINS) $(WINEXE) $(BUILD)/initrd/Programlar/
	@llvm-strip --strip-all $(BUILD)/initrd/Programlar/*  # debug info stays in build/user/bin
	@if test -n "$(WIN_TEST_EXES)"; then mkdir -p $(BUILD)/initrd/Programlar/windows-test && cp $(WIN_TEST_EXES) $(BUILD)/initrd/Programlar/windows-test/; fi
	@# Page-aligned USTAR: the kernel maps initrd pages into programs without copying them.
	@python3 tools/mkinitrd.py $(BUILD)/initrd $@.tmp
	@mv $@.tmp $@

limine/limine:
	@test -d limine || git clone --depth=1 --branch=$(LIMINE_BRANCH) https://github.com/limine-bootloader/limine.git limine
	$(MAKE) -C limine CC=cc

# $(1) = iso path, $(2) = limine.conf
define make_iso
	rm -rf $(BUILD)/iso_root-$(notdir $(1))
	mkdir -p $(BUILD)/iso_root-$(notdir $(1))/boot/limine $(BUILD)/iso_root-$(notdir $(1))/EFI/BOOT
	cp $(KERNEL) $(INITRD) $(BUILD)/iso_root-$(notdir $(1))/boot/
	cp $(2) $(BUILD)/iso_root-$(notdir $(1))/boot/limine/limine.conf
	cp limine/limine-bios.sys limine/limine-bios-cd.bin limine/limine-uefi-cd.bin $(BUILD)/iso_root-$(notdir $(1))/boot/limine/
	cp limine/BOOTX64.EFI $(BUILD)/iso_root-$(notdir $(1))/EFI/BOOT/
	xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table -hfsplus \
		-apm-block-size 2048 --efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(BUILD)/iso_root-$(notdir $(1)) -o $(1) 2>/dev/null
	./limine/limine bios-install $(1) 2>/dev/null
endef

$(ISO): $(KERNEL) $(INITRD) limine/limine boot/limine.conf
	$(call make_iso,$@,boot/limine.conf)

$(TESTISO): $(KERNEL) $(INITRD) limine/limine boot/limine-test.conf
	$(call make_iso,$@,boot/limine-test.conf)

run: $(ISO) $(DISK)
	$(QEMU) $(QEMUFLAGS) -cdrom $(ISO)

run-uefi: $(ISO) $(DISK)
	$(QEMU) $(QEMUFLAGS) -bios $(OVMF) -cdrom $(ISO)

# The kernel writes the result to the isa-debug-exit port: QEMU then exits with (code << 1) | 1.
# Pass = 0x10 -> 33, fail = 0x11 -> 35.
test: $(TESTISO)
	@mkdir -p $(BUILD)
	$(call make_disk,$(BUILD)/test-disk.img)
	@# nettest talks to this server through QEMU user networking (10.0.2.2:8781).
	@python3 tools/nettest_server.py 8781 & server=$$!; \
	timeout 90 $(QEMU) -M q35 -m 256M -no-reboot -display none -serial stdio \
		-device isa-debug-exit,iobase=0xf4,iosize=0x04 $(call diskflags,$(BUILD)/test-disk.img) \
		-netdev user,id=n0 -device virtio-net-pci,netdev=n0,disable-legacy=off -cdrom $(TESTISO); \
	code=$$?; kill $$server 2>/dev/null; if [ $$code -eq 33 ]; then echo "SELFTEST PASS"; else echo "SELFTEST FAIL (qemu exit $$code)"; exit 1; fi
	@# Independent check of what Prizma wrote: the host's FAT tools must accept the image and read the file back.
	@fsck.fat -n $(BUILD)/test-disk.img >/dev/null || { echo "DISK CHECK FAIL: fsck.fat"; exit 1; }
	@LC_ALL=C.UTF-8 mtype -i $(BUILD)/test-disk.img "::/$$(printf 'Kal\304\261c\304\261 dosya.txt')" | grep -q "yeniden" \
		&& echo "DISK CHECK PASS" || { echo "DISK CHECK FAIL: file not readable on the host"; exit 1; }

clean:
	rm -rf $(BUILD)

distclean: clean
	rm -rf limine

-include $(OBJ:.o=.d)
-include $(USER_BINS:%=%.d) $(USER_LIBOBJ:.o=.d) $(GFX_OBJ:.o=.d) $(GUI_OBJ:.o=.d) $(DESKTOP_RENDER:.o=.d) $(USER_CRT:.o=.d)

include tools/hostgui/host.mk
