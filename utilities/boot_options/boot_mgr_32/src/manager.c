typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define NULL ((void *)0)
#define U32_LIMIT 0x100000000ULL
#define PAGE_SIZE 0x1000ULL
#define PT_LOAD 1
#define PF_X 1

struct limine_file {
    u64 revision;
    u64 address;
    u64 size;
    u64 path;
    u64 string;
};

struct limine_module_response {
    u64 revision;
    u64 module_count;
    u64 modules;
};

struct limine_memmap_entry {
    u64 base;
    u64 length;
    u64 type;
};

struct limine_memmap_response {
    u64 revision;
    u64 entry_count;
    u64 entries;
};

struct limine_hhdm_response {
    u64 revision;
    u64 offset;
};

struct limine_framebuffer_response {
    u64 revision;
    u64 framebuffer_count;
    u64 framebuffers;
};

struct limine_request {
    u64 id[4];
    u64 revision;
    u64 response;
};

struct elf32_header {
    u8 ident[16];
    u16 type;
    u16 machine;
    u32 version;
    u32 entry;
    u32 phoff;
    u32 shoff;
    u32 flags;
    u16 ehsize;
    u16 phentsize;
    u16 phnum;
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
};

struct elf32_program_header {
    u32 type;
    u32 offset;
    u32 vaddr;
    u32 paddr;
    u32 filesz;
    u32 memsz;
    u32 flags;
    u32 align;
};

#define MAG0 0xc7b1dd30df4c8b88ULL
#define MAG1 0x0a82e883a194f07bULL
#define ID_MODULE_0 0x3e7e279702be32afULL
#define ID_MODULE_1 0xca1c4f3bd1280ceeULL
#define ID_MEMMAP_0 0x67cf3d9d378a806fULL
#define ID_MEMMAP_1 0xe304acdfc50c3c62ULL
#define ID_HHDM_0 0x48dcf1cb8ad2b852ULL
#define ID_HHDM_1 0x63984e959a98244bULL
#define ID_FB_0 0x9d5827dcd881dd75ULL
#define ID_FB_1 0xa3148604f6fab11bULL
#define ID_BASE_REV_0 0xf9562b2d5c95a6c8ULL
#define ID_BASE_REV_1 0x6a7b384944536bdcULL

__attribute__((used, section(".limine_requests_start")))
static volatile u64 requests_start[] = {
    0xf6b8f4b39de7d1aeULL, 0xfab91a6940fcb9cfULL,
    0x785c6ed015d3e316ULL, 0x181e920a7852b9d9ULL
};

__attribute__((used, section(".limine_requests")))
static volatile u64 base_revision[] = {
    ID_BASE_REV_0, ID_BASE_REV_1, 6
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_request module_request = {
    {MAG0, MAG1, ID_MODULE_0, ID_MODULE_1}, 0, 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_request memmap_request = {
    {MAG0, MAG1, ID_MEMMAP_0, ID_MEMMAP_1}, 0, 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_request hhdm_request = {
    {MAG0, MAG1, ID_HHDM_0, ID_HHDM_1}, 0, 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_request framebuffer_request = {
    {MAG0, MAG1, ID_FB_0, ID_FB_1}, 0, 0
};

__attribute__((used, section(".limine_requests_end")))
static volatile u64 requests_end[] = {
    0xadc0e0531bb10d03ULL, 0x9572709f31764c62ULL
};

static u64 hhdm_offset;

static void *protocol_pointer(u64 address)
{
    return address < U32_LIMIT ? (void *)(u32)address : NULL;
}

static void *memcpy(void *dst, const void *src, u64 size)
{
    u8 *d = dst;
    const u8 *s = src;
    while (size--) {
        *d++ = *s++;
    }
    return dst;
}

static void *memset(void *dst, int value, u64 size)
{
    u8 *d = dst;
    while (size--) {
        *d++ = (u8)value;
    }
    return dst;
}

static u64 strlen(const char *text)
{
    u64 length = 0;
    if (text == NULL) {
        return 0;
    }
    while (text[length] != '\0') {
        length++;
    }
    return length;
}

static int contains(const char *text, const char *needle)
{
    u64 needle_length = strlen(needle);
    if (text == NULL || needle_length == 0) {
        return 0;
    }
    for (; *text != '\0'; text++) {
        u64 i = 0;
        while (i < needle_length && text[i] == needle[i]) {
            i++;
        }
        if (i == needle_length) {
            return 1;
        }
    }
    return 0;
}

#if defined(__arm__)
#define UART_BASE 0x09000000U
#define ARM_L1_TABLE 0x1U
#define ARM_L1_SECTION_FLAGS 0x00011402U
#define ARM_L1_DEVICE_FLAGS 0x00010406U
#define ARM_L2_SMALL_FLAGS 0x00000452U
#define ARM_L2_DEVICE_FLAGS 0x00000416U

static void halt(void)
{
    for (;;) {
        __asm__ volatile("wfi");
    }
}

static int arm_map_range(u64 start, u64 end, int device)
{
    u32 ttbr0;
    __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(ttbr0));
    u64 root_phys = ttbr0 & 0xffffc000U;
    u64 root_virt = hhdm_offset + root_phys;
    if (start >= end || end > U32_LIMIT || root_virt >= U32_LIMIT) {
        return 0;
    }

    volatile u32 *root = (volatile u32 *)(u32)root_virt;
    u64 section = start & ~0xfffffULL;
    u64 limit = (end + 0xfffffULL) & ~0xfffffULL;
    while (section < limit) {
        u32 index = (u32)(section >> 20);
        u32 entry = root[index];
        if ((entry & 3U) == ARM_L1_TABLE) {
            u64 table_phys = entry & 0xfffffc00U;
            u64 table_virt = hhdm_offset + table_phys;
            if (table_virt >= U32_LIMIT) {
                return 0;
            }
            volatile u32 *table = (volatile u32 *)(u32)table_virt;
            u32 flags = device ? ARM_L2_DEVICE_FLAGS : ARM_L2_SMALL_FLAGS;
            for (u32 page = 0; page < 256; page++) {
                u32 physical = (u32)section + (page << 12);
                table[page] = physical | flags;
            }
        } else {
            u32 flags = device ? ARM_L1_DEVICE_FLAGS : ARM_L1_SECTION_FLAGS;
            root[index] = (u32)section | flags;
        }
        section += 0x100000ULL;
    }
    return 1;
}

static int arch_prepare_devices(void)
{
    return arm_map_range(0x08000000ULL, 0x0b000000ULL, 1)
        && arm_map_range(0x48000000ULL, 0x4a000000ULL, 1);
}

static int arch_prepare_kernel(u64 start, u64 end)
{
    return arm_map_range(start, end, 0);
}

static void arch_sync(void)
{
    u32 zero = 0;
    __asm__ volatile("dsb ishst\n\t"
                     "mcr p15, 0, %0, c8, c7, 0\n\t"
                     "dsb ish\n\t"
                     "isb" :: "r"(zero) : "memory");
}

static void uart_putc(char c)
{
    volatile u32 *uart = (volatile u32 *)UART_BASE;
    uart[12] = 0x301U;
    while (uart[6] & 0x20U) {
    }
    uart[0] = (u32)(u8)c;
}
#elif defined(__riscv)
#define UART_BASE 0x10000000U

static void halt(void)
{
    for (;;) {
        __asm__ volatile("wfi");
    }
}

static int arch_prepare_devices(void)
{
    return 1;
}

static int arch_prepare_kernel(u64 start, u64 end)
{
    return start < end && end <= U32_LIMIT;
}

static void arch_sync(void)
{
    __asm__ volatile("sfence.vma" ::: "memory");
}

static void uart_putc(char c)
{
    volatile u8 *uart = (volatile u8 *)UART_BASE;
    while (!(uart[5] & 0x20U)) {
    }
    uart[0] = (u8)c;
}
#else
#error Unsupported boot manager architecture
#endif

static void puts(const char *text)
{
    while (*text != '\0') {
        if (*text == '\n') {
            uart_putc('\r');
        }
        uart_putc(*text++);
    }
}

static void fail(const char *reason)
{
    puts("[boot_mgr32] ERROR: ");
    puts(reason);
    puts("\n");
    halt();
}

static int range_overlaps(u64 start_a, u64 size_a, u64 start_b, u64 size_b)
{
    if (size_a == 0 || size_b == 0 ||
        start_a > (~0ULL - size_a) || start_b > (~0ULL - size_b)) {
        return 0;
    }
    return start_a < start_b + size_b && start_b < start_a + size_a;
}

static const char *kernel_module_path(void)
{
#if defined(__arm__)
    return "/kernel_32bit/arm/kernel";
#else
    return "/kernel_32bit/risc-v/kernel";
#endif
}

static u16 kernel_machine(void)
{
#if defined(__arm__)
    return 40;
#else
    return 243;
#endif
}

static int valid_elf32(const u8 *file, u64 file_size,
                       const struct elf32_header **header_out)
{
    if (file_size < sizeof(struct elf32_header)) {
        return 0;
    }
    const struct elf32_header *header = (const struct elf32_header *)file;
    if (header->ident[0] != 0x7f || header->ident[1] != 'E' ||
        header->ident[2] != 'L' || header->ident[3] != 'F' ||
        header->ident[4] != 1 || header->ident[5] != 1 ||
        header->type != 2 || header->machine != kernel_machine() ||
        header->version != 1 ||
        header->ehsize < sizeof(struct elf32_header) ||
        header->phentsize != sizeof(struct elf32_program_header) ||
        header->phnum == 0) {
        return 0;
    }
    u64 phdr_bytes = (u64)header->phnum * header->phentsize;
    if (header->phoff > file_size || phdr_bytes > file_size - header->phoff) {
        return 0;
    }
    *header_out = header;
    return 1;
}

static int valid_load_segments(const u8 *file, u64 file_size,
                               const struct elf32_header *header,
                               u64 *min_phys, u64 *max_phys)
{
    const struct elf32_program_header *phdrs =
        (const struct elf32_program_header *)(file + header->phoff);
    int load_count = 0;
    int entry_is_executable = 0;
    *min_phys = U32_LIMIT;
    *max_phys = 0;

    for (u32 i = 0; i < header->phnum; i++) {
        const struct elf32_program_header *ph = &phdrs[i];
        if (ph->type != PT_LOAD) {
            continue;
        }
        if (ph->memsz < ph->filesz || ph->offset > file_size ||
            ph->filesz > file_size - ph->offset ||
            ph->paddr != ph->vaddr ||
            (u64)ph->paddr + ph->memsz > U32_LIMIT ||
            (u64)ph->vaddr + ph->memsz > U32_LIMIT) {
            return 0;
        }
        if (ph->memsz == 0) {
            continue;
        }
        if (ph->paddr < *min_phys) {
            *min_phys = ph->paddr;
        }
        if ((u64)ph->paddr + ph->memsz > *max_phys) {
            *max_phys = (u64)ph->paddr + ph->memsz;
        }
        if ((ph->flags & PF_X) && header->entry >= ph->vaddr &&
            (u64)header->entry < (u64)ph->vaddr + ph->memsz) {
            entry_is_executable = 1;
        }
        load_count++;
    }
    return load_count > 0 && entry_is_executable;
}

static u64 module_phys_addr(const struct limine_file *module)
{
    if (module->address >= hhdm_offset) {
        return module->address - hhdm_offset;
    }
    return module->address;
}

static int stage_overlaps_kernel(u64 stage_phys, u64 stage_size,
                                 const struct elf32_program_header *phdrs,
                                 u32 phnum)
{
    for (u32 i = 0; i < phnum; i++) {
        const struct elf32_program_header *ph = &phdrs[i];
        if (ph->type == PT_LOAD && ph->memsz != 0 &&
            range_overlaps(stage_phys, stage_size, ph->paddr, ph->memsz)) {
            return 1;
        }
        if (ph->type == PT_LOAD && ph->memsz != 0 &&
            range_overlaps(hhdm_offset + stage_phys, stage_size,
                           ph->vaddr, ph->memsz)) {
            return 1;
        }
    }
    return 0;
}

static u8 *find_staging_area(struct limine_module_response *modules,
                             struct limine_memmap_response *memmap,
                             const struct elf32_header *header,
                             u64 file_size)
{
    if (memmap->entries >= U32_LIMIT || modules->modules >= U32_LIMIT) {
        return NULL;
    }
    u64 *entry_addresses = (u64 *)(u32)memmap->entries;
    u64 *module_addresses = (u64 *)(u32)modules->modules;
    const struct elf32_program_header *phdrs =
        (const struct elf32_program_header *)((const u8 *)header + header->phoff);
    for (u64 i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry =
            (struct limine_memmap_entry *)(u32)entry_addresses[i];
        if (entry == NULL) {
            continue;
        }
        if (entry->type != 0 || entry->length < file_size ||
            entry->base > (~0ULL - entry->length)) {
            continue;
        }
        u64 base = entry->base;
        u64 top = entry->base + entry->length;
        if (top > U32_LIMIT) {
            top = U32_LIMIT;
        }
        if (top < base || top - base < file_size) {
            continue;
        }

        u64 candidate = (top - file_size) & ~(PAGE_SIZE - 1);
        for (;;) {
            if (candidate < base || candidate + file_size > top) {
                break;
            }
            u64 stage_virt = hhdm_offset + candidate;
            int conflict = stage_virt > U32_LIMIT ||
                           file_size > U32_LIMIT - stage_virt ||
                           stage_overlaps_kernel(candidate, file_size, phdrs,
                                                 header->phnum);
            for (u64 m = 0; !conflict && m < modules->module_count; m++) {
                struct limine_file *module =
                    (struct limine_file *)(u32)module_addresses[m];
                if (module == NULL) {
                    continue;
                }
                u64 module_phys = module_phys_addr(module);
                if (range_overlaps(candidate, file_size,
                                   module_phys, module->size)) {
                    conflict = 1;
                }
            }
            if (!conflict) {
                return (u8 *)(u32)stage_virt;
            }
            if (candidate < PAGE_SIZE || candidate - PAGE_SIZE < base) {
                break;
            }
            candidate -= PAGE_SIZE;
        }
    }
    return NULL;
}

static int id4_matches(const u64 *value, u64 id2, u64 id3)
{
    return value[0] == MAG0 && value[1] == MAG1 &&
           value[2] == id2 && value[3] == id3;
}

static void pass_kernel_requests(const struct elf32_header *header,
                                 const struct elf32_program_header *phdrs)
{
    void *framebuffer_response =
        protocol_pointer(framebuffer_request.response);
    for (u32 p = 0; p < header->phnum; p++) {
        const struct elf32_program_header *ph = &phdrs[p];
        if (ph->type != PT_LOAD || ph->memsz < 48) {
            continue;
        }
        volatile u64 *words = (volatile u64 *)(u32)ph->paddr;
        u64 word_count = ph->memsz / sizeof(u64);
        for (u64 i = 0; i + 6 <= word_count; i++) {
            if (id4_matches((const u64 *)&words[i], ID_FB_0, ID_FB_1)) {
                volatile u32 *response_slot =
                    (volatile u32 *)((volatile u8 *)&words[i] + 40);
                *response_slot = (u32)framebuffer_response;
            }
        }
    }
}

extern void boot_jump(u32 entry, u32 dtb) __attribute__((noreturn));

void kmain(u32 dtb)
{
    struct limine_hhdm_response *hhdm =
        protocol_pointer(hhdm_request.response);
    struct limine_module_response *modules =
        protocol_pointer(module_request.response);
    struct limine_memmap_response *memmap =
        protocol_pointer(memmap_request.response);
    if (hhdm == NULL || modules == NULL || memmap == NULL) {
        fail("required Limine responses are missing");
    }
    if (modules->module_count == 0 || modules->module_count > 4096 ||
        modules->modules == 0 || modules->modules >= U32_LIMIT ||
        memmap->entry_count == 0 || memmap->entry_count > 4096 ||
        memmap->entries == 0 || memmap->entries >= U32_LIMIT) {
        fail("Limine response lists are invalid");
    }
    hhdm_offset = hhdm->offset;
    if (hhdm_offset >= U32_LIMIT || !arch_prepare_devices()) {
        fail("cannot map architecture MMIO");
    }
    arch_sync();
    puts("[boot_mgr32] loading 32-bit kernel\n");

    u64 *module_addresses = (u64 *)(u32)modules->modules;
    struct limine_file *kernel = NULL;
    for (u64 i = 0; i < modules->module_count; i++) {
        struct limine_file *candidate =
            (struct limine_file *)(u32)module_addresses[i];
        const char *path = candidate == NULL
            ? NULL : protocol_pointer(candidate->path);
        if (candidate != NULL && path != NULL &&
            contains(path, kernel_module_path())) {
            kernel = candidate;
            break;
        }
    }
    if (kernel == NULL || kernel->address >= U32_LIMIT ||
        kernel->size < sizeof(struct elf32_header) ||
        kernel->size > U32_LIMIT - kernel->address) {
        fail("kernel module is missing or invalid");
    }

    const u8 *file = protocol_pointer(kernel->address);
    if (file == NULL) {
        fail("kernel module address is invalid");
    }
    const struct elf32_header *header = NULL;
    if (!valid_elf32(file, kernel->size, &header)) {
        fail("kernel is not a valid ELF32 image for this architecture");
    }
    const struct elf32_program_header *phdrs =
        (const struct elf32_program_header *)(file + header->phoff);
    u64 min_phys, max_phys;
    if (!valid_load_segments(file, kernel->size, header, &min_phys, &max_phys)) {
        fail("kernel ELF load segments are invalid");
    }

    u8 *staged_file = find_staging_area(modules, memmap, header,
                                        kernel->size);
    if (staged_file == NULL) {
        fail("no safe memory area is available for the kernel image");
    }
    memcpy(staged_file, file, kernel->size);

    header = (const struct elf32_header *)staged_file;
    phdrs = (const struct elf32_program_header *)(staged_file + header->phoff);
    if (!arch_prepare_kernel(min_phys, max_phys)) {
        fail("cannot create identity mappings for the kernel");
    }
    if (dtb != 0) {
        if (dtb > U32_LIMIT - 8) {
            fail("device tree address is invalid");
        }
        const volatile u8 *tree = (const volatile u8 *)dtb;
        if (tree[0] == 0xd0 && tree[1] == 0x0d &&
            tree[2] == 0xfe && tree[3] == 0xed) {
            u64 total_size = ((u64)tree[4] << 24) | ((u64)tree[5] << 16) |
                             ((u64)tree[6] << 8) | tree[7];
            if (total_size < 40 || (u64)dtb + total_size > U32_LIMIT ||
                !arch_prepare_kernel(dtb, (u64)dtb + total_size)) {
                fail("cannot map the device tree");
            }
        }
    }
    arch_sync();

    for (u32 i = 0; i < header->phnum; i++) {
        const struct elf32_program_header *ph = &phdrs[i];
        if (ph->type != PT_LOAD || ph->memsz == 0) {
            continue;
        }
        memcpy((void *)ph->paddr, staged_file + ph->offset, ph->filesz);
        if (ph->memsz > ph->filesz) {
            memset((void *)(ph->paddr + ph->filesz), 0,
                   ph->memsz - ph->filesz);
        }
    }

    pass_kernel_requests(header, phdrs);
    arch_sync();
    puts("[boot_mgr32] handing off to kernel\n");
    boot_jump(header->entry, dtb);
}
