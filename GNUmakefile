# Prizma build. Targets:
#   make            build the kernel and a hybrid BIOS/UEFI ISO (build/prizma.iso)
#   make run        boot the ISO in QEMU (BIOS), serial on this terminal
#   make run-uefi   boot the ISO in QEMU with OVMF (UEFI)
#   make test       headless boot with the "selftest" command line; exits 0 on pass
#   make clean      remove build output (keeps the fetched Limine)
#   make distclean  also remove the fetched Limine

MAKEFLAGS += -rR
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
    -Iuser/include -Ikernel/include -MMD -MP
USER_LDFLAGS := -m elf_x86_64 -static -nostdlib -z max-page-size=0x1000 --gc-sections -T user/user.ld
GUI_PROGRAMS := desktop terminal files viewer monitor settings
USER_PROGRAMS := init sh ls cat echo ps mem uptime hello utest crash $(GUI_PROGRAMS)
GUI_BINS := $(addprefix $(USER_BUILD)/bin/,$(GUI_PROGRAMS))
USER_BINS := $(addprefix $(USER_BUILD)/bin/,$(USER_PROGRAMS))
USER_LIBOBJ := $(addprefix $(USER_BUILD)/lib/,syscall.o malloc.o stdio.o string.o printf.o)
GFX_OBJ := $(addprefix $(USER_BUILD)/lib/,gfx.o font.o)
GUI_OBJ := $(addprefix $(USER_BUILD)/lib/,display_proto.o gui.o widgets.o)
GFX_LIB := $(USER_BUILD)/libgfx.a
GUI_LIB := $(USER_BUILD)/libgui.a
DESKTOP_RENDER := $(USER_BUILD)/desktop/render.o
USER_CRT := $(USER_BUILD)/lib/crt0.o
USER_LIB := $(USER_BUILD)/libc.a
ROOT_INPUTS := $(shell find user/root)

QEMUFLAGS := -M q35,vmport=on -m 256M -no-reboot -serial stdio -rtc base=localtime $(if $(wildcard /dev/kvm),-accel kvm -cpu host,)

.PHONY: all kernel run run-uefi test clean distclean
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
$(USER_BUILD)/bin/desktop: private APP_OBJ := $(DESKTOP_RENDER)
$(USER_BUILD)/bin/desktop: $(DESKTOP_RENDER)
$(USER_BINS): $(USER_BUILD)/bin/%: $(USER_BUILD)/bin/%.o $(USER_CRT) $(USER_LIB) user/user.ld
	@echo "  LD   $@"
	@$(LD) $(USER_LDFLAGS) $(USER_CRT) $(USER_BUILD)/bin/$(@F).o $(APP_OBJ) $(APP_LIBS) $(USER_LIB) -o $@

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

$(INITRD): $(FONT_ATLAS) $(FONT_LICENSES) $(USER_BINS) $(ROOT_INPUTS) GNUmakefile
	@echo "  TAR  $@"
	@rm -rf $(BUILD)/initrd
	@mkdir -p $(BUILD)/initrd/bin
	@cp -R user/root/. $(BUILD)/initrd/
	@mkdir -p $(BUILD)/initrd/fonts
	@cp $(FONT_ATLAS) $(FONT_LICENSES) $(BUILD)/initrd/fonts/
	@cp $(USER_BINS) $(BUILD)/initrd/bin/
	@llvm-strip --strip-all $(BUILD)/initrd/bin/*  # debug info stays in build/user/bin
	@LC_ALL=C tar --format=ustar --sort=name --owner=0 --group=0 --numeric-owner \
		--mtime=@0 --mode='u+rwX,go+rX,go-w' -cf $@.tmp -C $(BUILD)/initrd .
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

run: $(ISO)
	$(QEMU) $(QEMUFLAGS) -cdrom $(ISO)

run-uefi: $(ISO)
	$(QEMU) $(QEMUFLAGS) -bios $(OVMF) -cdrom $(ISO)

# The kernel writes the result to the isa-debug-exit port: QEMU then exits with (code << 1) | 1.
# Pass = 0x10 -> 33, fail = 0x11 -> 35.
test: $(TESTISO)
	@timeout 60 $(QEMU) -M q35 -m 256M -no-reboot -display none -serial stdio \
		-device isa-debug-exit,iobase=0xf4,iosize=0x04 -cdrom $(TESTISO); \
	code=$$?; if [ $$code -eq 33 ]; then echo "SELFTEST PASS"; else echo "SELFTEST FAIL (qemu exit $$code)"; exit 1; fi

clean:
	rm -rf $(BUILD)

distclean: clean
	rm -rf limine

-include $(OBJ:.o=.d)
-include $(USER_BINS:%=%.d) $(USER_LIBOBJ:.o=.d) $(GFX_OBJ:.o=.d) $(GUI_OBJ:.o=.d) $(DESKTOP_RENDER:.o=.d) $(USER_CRT:.o=.d)

include tools/hostgui/host.mk
