.SUFFIXES:

CC := clang
LD := ld.lld

COMMON_CFLAGS := -ffreestanding -fno-builtin -nostdinc -fno-stack-protector \
	-ffunction-sections -fdata-sections -O2 -Wall -Wextra -Werror
LDFLAGS := -nostdlib -static --gc-sections -z noseparate-code

AARCH32_TRIPLE := armv7-none-eabi
AARCH32_CFLAGS := -target $(AARCH32_TRIPLE) $(COMMON_CFLAGS)
RISCV32_TRIPLE := riscv32-unknown-none-elf
RISCV32_CFLAGS := -target $(RISCV32_TRIPLE) $(COMMON_CFLAGS) -mcmodel=medany

AARCH32_OBJECTS := obj-aarch32/manager.o obj-aarch32/start.o
RISCV32_OBJECTS := obj-riscv32/manager.o obj-riscv32/start.o

.PHONY: all clean distclean
all: bin-aarch32/boot_mgr bin-riscv32/boot_mgr

obj-aarch32/manager.o: src/manager.c
	@mkdir -p $(dir $@)
	$(CC) $(AARCH32_CFLAGS) -c $< -o $@

obj-aarch32/start.o: src/start.S
	@mkdir -p $(dir $@)
	$(CC) $(AARCH32_CFLAGS) -c $< -o $@

obj-riscv32/manager.o: src/manager.c
	@mkdir -p $(dir $@)
	$(CC) $(RISCV32_CFLAGS) -c $< -o $@

obj-riscv32/start.o: src/start.S
	@mkdir -p $(dir $@)
	$(CC) $(RISCV32_CFLAGS) -c $< -o $@

bin-aarch32/boot_mgr: $(AARCH32_OBJECTS) link-aarch32.ld
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -T link-aarch32.ld $(AARCH32_OBJECTS) -o $@

bin-riscv32/boot_mgr: $(RISCV32_OBJECTS) link-riscv32.ld
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -T link-riscv32.ld $(RISCV32_OBJECTS) -o $@

clean:
	rm -rf obj-aarch32 obj-riscv32 bin-aarch32 bin-riscv32

distclean: clean
