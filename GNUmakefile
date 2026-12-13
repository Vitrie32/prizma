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
QEMU    := qemu-system-x86_64
OVMF    ?= $(firstword $(wildcard /usr/share/edk2/x64/OVMF.4m.fd /usr/share/ovmf/x64/OVMF.4m.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/ovmf/OVMF.fd))
LIMINE_BRANCH := v9.x-binary

BUILD   := build
KERNEL  := $(BUILD)/prizma.elf
ISO     := $(BUILD)/prizma.iso
TESTISO := $(BUILD)/prizma-test.iso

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

QEMUFLAGS := -M q35 -m 256M -no-reboot -serial stdio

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

limine/limine:
	@test -d limine || git clone --depth=1 --branch=$(LIMINE_BRANCH) https://github.com/limine-bootloader/limine.git limine
	$(MAKE) -C limine CC=cc

# $(1) = iso path, $(2) = limine.conf
define make_iso
	rm -rf $(BUILD)/iso_root-$(notdir $(1))
	mkdir -p $(BUILD)/iso_root-$(notdir $(1))/boot/limine $(BUILD)/iso_root-$(notdir $(1))/EFI/BOOT
	cp $(KERNEL) $(BUILD)/iso_root-$(notdir $(1))/boot/prizma.elf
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

$(ISO): $(KERNEL) limine/limine boot/limine.conf
	$(call make_iso,$@,boot/limine.conf)

$(TESTISO): $(KERNEL) limine/limine boot/limine-test.conf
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
