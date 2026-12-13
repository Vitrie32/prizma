# winexe: the loader that runs Windows x64 console programs (PE32+). Included from GNUmakefile.
#   make wintests   build the Windows test programs on the host (needs x86_64-w64-mingw32-gcc)

WIN_SRC := pe wstr k32file k32sys fmt crt_io crt_lib seh
WIN_OBJ := $(addprefix $(USER_BUILD)/win/,$(addsuffix .o,$(WIN_SRC)) setjmp.o seh_asm.o)
WINEXE := $(USER_BUILD)/bin/winexe

$(USER_BUILD)/win/setjmp.o: user/win/setjmp.S GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  AS   $<"
	@$(CC) $(ASFLAGS) -c $< -o $@

$(USER_BUILD)/win/seh_asm.o: user/win/seh.S GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  AS   $<"
	@$(CC) $(ASFLAGS) -c $< -o $@

$(WINEXE): $(WIN_OBJ) $(USER_CRT) $(USER_LIB) user/win/winexe.ld
	@echo "  LD   $@"
	@mkdir -p $(dir $@)
	@$(LD) -m elf_x86_64 -static -nostdlib -z max-page-size=0x1000 --gc-sections -T user/win/winexe.ld $(USER_CRT) $(WIN_OBJ) $(USER_LIB) -o $@
-include $(WIN_OBJ:.o=.d)

# Windows test programs: real PE32+ files built on the host with MinGW-w64 (skipped when it is
# missing). The C tests are built against both C runtimes where the toolchain can: msvcrt.dll
# and the Universal CRT; the C++ test only against the latter (libstdc++ needs at_quick_exit).
# Sources are in tests/win; wintest (user/bin/wintest.c) runs them.
MINGW_CC  := x86_64-w64-mingw32-gcc
MINGW_CXX := x86_64-w64-mingw32-g++
HAVE_MINGW := $(shell command -v $(MINGW_CC) 2>/dev/null)
WIN_TEST_DIR := $(BUILD)/wintests
WIN_C_TESTS := hello args files mathtime stdin winio misc missing spawn
WIN_CXX_TESTS := cxx cxxthrow
ifneq ($(HAVE_MINGW),)
# The toolchain's default C runtime varies (Arch: UCRT, Debian/Ubuntu: msvcrt.dll); ask for each explicitly when it can.
mingw_probe = $(shell mkdir -p $(BUILD) && echo 'int main(void){return 0;}' | $(MINGW_CC) -x c - $(1) -o $(BUILD)/mingw-probe.exe 2>/dev/null && echo $(1))
WIN_CRT_msvcrt := $(call mingw_probe,-mcrtdll=msvcrt-os)
WIN_CRT_ucrt := $(call mingw_probe,-mcrtdll=ucrt)
WIN_VARIANTS := $(strip $(if $(WIN_CRT_msvcrt),msvcrt) $(if $(WIN_CRT_ucrt),ucrt))
# Older toolchains know no -mcrtdll: build once with whatever runtime they default to (named msvcrt).
ifeq ($(WIN_VARIANTS),)
WIN_VARIANTS := msvcrt
endif
WIN_TEST_EXES := $(foreach v,$(WIN_VARIANTS),$(foreach t,$(WIN_C_TESTS),$(WIN_TEST_DIR)/$(t)-$(v).exe)) $(if $(WIN_CRT_ucrt),$(foreach t,$(WIN_CXX_TESTS),$(WIN_TEST_DIR)/$(t)-ucrt.exe))
endif

$(WIN_TEST_DIR)/%-msvcrt.exe: tests/win/%.c GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  WIN  $@"
	@$(MINGW_CC) -O2 -s -Wall $(WIN_CRT_msvcrt) $< -o $@
$(WIN_TEST_DIR)/%-ucrt.exe: tests/win/%.c GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  WIN  $@"
	@$(MINGW_CC) -O2 -s -Wall $(WIN_CRT_ucrt) $< -o $@
$(WIN_TEST_DIR)/%-ucrt.exe: tests/win/%.cpp GNUmakefile
	@mkdir -p $(dir $@)
	@echo "  WIN  $@"
	@$(MINGW_CXX) -O2 -s -Wall -static $(WIN_CRT_ucrt) $< -o $@
.PHONY: wintests
wintests: $(WIN_TEST_EXES)
