// x86-64 Linux implementation of platform.h: mprotect code patching, ELF GOT/PLT import redirection, dlopen.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "platform.h"

uint64_t platform_ticks_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

bool platform_str_eq_ci(const char *a, const char *b) { return strcasecmp(a, b) == 0; }

bool platform_file_exists(const char *path) { return access(path, F_OK) == 0; }

void platform_file_version_str(const char *path, char *out, size_t out_size) {
    (void)path;
    snprintf(out, out_size, "?");
}

bool platform_library_open(const char *path, PlatformLibrary *out, char *err, size_t err_size) {
    dlerror();
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        const char *e = dlerror();
        snprintf(err, err_size, "%s", e ? e : "unknown error");
        return false;
    }
    *out = h;
    return true;
}

void *platform_library_symbol(PlatformLibrary lib, const char *name) {
    dlerror();
    return dlsym(lib, name);
}

PlatformLibrary platform_open_vulkan(char *err, size_t err_size) {
    dlerror();
    void *h = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        dlerror();
        h = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!h) {
        const char *e = dlerror();
        snprintf(err, err_size, "%s", e ? e : "not found");
    }
    return h;
}

void *platform_host_symbol(const char *name) {
    dlerror();
    return dlsym(RTLD_DEFAULT, name);
}

void platform_loader_directory(const char *override_path, const char *module_dir, char *out, size_t out_size) {
    if (!override_path || !*override_path) {
        snprintf(out, out_size, "%s", module_dir ? module_dir : ".");
        return;
    }
    snprintf(out, out_size, "%s", override_path);
    size_t n = strlen(out);
    while (n > 1 && out[n - 1] == '/') out[--n] = 0;
    struct stat st;
    if (stat(out, &st) == 0 && S_ISDIR(st.st_mode)) return;
    char *slash = strrchr(out, '/');
    if (slash) {
        if (slash == out) slash[1] = 0;
        else *slash = 0;
    } else {
        snprintf(out, out_size, ".");
    }
}

// ---- memory protection and writing ----
static int page_protection(uintptr_t addr) {
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return -1;
    char line[1024];
    int found = -1;
    while (fgets(line, sizeof line, f)) {
        unsigned long start, end;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) == 3 && addr >= start && addr < end) {
            found = 0;
            if (perms[0] == 'r') found |= PROT_READ;
            if (perms[1] == 'w') found |= PROT_WRITE;
            if (perms[2] == 'x') found |= PROT_EXEC;
            break;
        }
    }
    fclose(f);
    return found;
}

static bool write_mem(void *where, const void *bytes, size_t n) {
    if (!n) return true;
    long pgsz = sysconf(_SC_PAGESIZE);
    if (pgsz <= 0) return false;
    uintptr_t page_mask = (uintptr_t)pgsz - 1;
    uintptr_t first = (uintptr_t)where & ~page_mask;
    uintptr_t last = ((uintptr_t)where + n + page_mask) & ~page_mask;
    size_t npages = (last - first) / (uintptr_t)pgsz;
    if (npages == 0 || npages > 16) return false;
    int old[16];
    for (size_t i = 0; i < npages; i++) {
        old[i] = page_protection(first + i * (uintptr_t)pgsz);
        if (old[i] < 0) return false;
    }
    for (size_t i = 0; i < npages; i++) {
        void *page = (void *)(first + i * (uintptr_t)pgsz);
        int target = old[i] | PROT_READ | PROT_WRITE;
        if (mprotect(page, (size_t)pgsz, target) != 0) {
            // W^X policies may forbid RWX: drop execute while writing, restore it below.
            target = (old[i] & ~PROT_EXEC) | PROT_READ | PROT_WRITE;
            if (mprotect(page, (size_t)pgsz, target) != 0) {
                for (size_t j = 0; j < i; j++) mprotect((void *)(first + j * (uintptr_t)pgsz), (size_t)pgsz, old[j]);
                return false;
            }
        }
    }
    memcpy(where, bytes, n);
    __builtin___clear_cache((char *)where, (char *)where + n);
    bool ok = true;
    for (size_t i = 0; i < npages; i++) {
        if (mprotect((void *)(first + i * (uintptr_t)pgsz), (size_t)pgsz, old[i]) != 0) ok = false;
    }
    return ok;
}

bool platform_write_code(void *where, const void *bytes, size_t n) { return write_mem(where, bytes, n); }

// ---- ELF import redirection (the GOT/PLT equivalent of the Windows import table hook) ----
#define MAX_IMPORT_SLOTS 32
static struct { void **slot; void *orig; } g_imports[MAX_IMPORT_SLOTS];
static int g_nimports;

typedef struct ImportSearch {
    const char *name;
    void *replacement;
    void *real;
    bool found;
    bool failed;
} ImportSearch;

static bool object_contains(uintptr_t base, const Elf64_Phdr *ph, size_t phnum, uintptr_t addr) {
    for (size_t i = 0; i < phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        uintptr_t start = base + (uintptr_t)ph[i].p_vaddr;
        uintptr_t end = start + (uintptr_t)ph[i].p_memsz;
        if (addr >= start && addr < end) return true;
    }
    return false;
}

// Dynamic-section pointer values are virtual addresses; in a PIE (or shared object) they are relative to the load bias.
static void *object_ptr(uintptr_t base, const Elf64_Phdr *ph, size_t phnum, uintptr_t value) {
    if (!value) return NULL;
    if (object_contains(base, ph, phnum, value)) return (void *)value;
    return (void *)(base + value);
}

static void scan_rela_table(ImportSearch *s, uintptr_t base, const Elf64_Phdr *ph, size_t phnum, const Elf64_Sym *symtab,
                            const char *strtab, size_t syment, const Elf64_Rela *rela, size_t bytes, size_t ent) {
    if (!rela || !bytes || ent < sizeof(Elf64_Rela)) return;
    size_t count = bytes / ent;
    for (size_t i = 0; i < count; i++) {
        const Elf64_Rela *r = (const Elf64_Rela *)((const uint8_t *)rela + i * ent);
        unsigned type = (unsigned)ELF64_R_TYPE(r->r_info);
        if (type != R_X86_64_JUMP_SLOT && type != R_X86_64_GLOB_DAT && !(type == R_X86_64_64 && r->r_addend == 0)) continue;
        size_t symidx = (size_t)ELF64_R_SYM(r->r_info);
        if (!symidx) continue;
        const Elf64_Sym *sym = (const Elf64_Sym *)((const uint8_t *)symtab + symidx * syment);
        if (sym->st_shndx != SHN_UNDEF) continue;
        const char *name = strtab + sym->st_name;
        if (strcmp(name, s->name) != 0) continue;
        void **slot = (void **)object_ptr(base, ph, phnum, (uintptr_t)r->r_offset);
        if (!slot) continue;
        bool seen = false;
        for (int j = 0; j < g_nimports; j++)
            if (g_imports[j].slot == slot) { seen = true; break; }
        if (seen) { s->found = true; continue; }
        if (g_nimports >= MAX_IMPORT_SLOTS) { s->failed = true; continue; }
        void *orig = s->real ? s->real : *slot;
        if (!write_mem(slot, &s->replacement, sizeof s->replacement)) { s->failed = true; continue; }
        g_imports[g_nimports].slot = slot;
        g_imports[g_nimports].orig = orig;
        g_nimports++;
        s->found = true;
    }
}

static int patch_object(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    ImportSearch *s = data;
    uintptr_t base = (uintptr_t)info->dlpi_addr;
    const Elf64_Phdr *ph = (const Elf64_Phdr *)info->dlpi_phdr;
    size_t phnum = info->dlpi_phnum;
    const Elf64_Dyn *dyn = NULL;
    for (size_t i = 0; i < phnum; i++)
        if (ph[i].p_type == PT_DYNAMIC) dyn = (const Elf64_Dyn *)(base + (uintptr_t)ph[i].p_vaddr);
    if (!dyn) return 0;
    const Elf64_Sym *symtab = NULL;
    const char *strtab = NULL;
    size_t syment = sizeof(Elf64_Sym);
    const Elf64_Rela *jmprel = NULL;
    size_t pltrelsz = 0;
    int pltrel = DT_RELA;
    const Elf64_Rela *rela = NULL;
    size_t relasz = 0;
    size_t relaent = sizeof(Elf64_Rela);
    for (const Elf64_Dyn *d = dyn; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
        case DT_SYMTAB: symtab = (const Elf64_Sym *)object_ptr(base, ph, phnum, (uintptr_t)d->d_un.d_ptr); break;
        case DT_STRTAB: strtab = (const char *)object_ptr(base, ph, phnum, (uintptr_t)d->d_un.d_ptr); break;
        case DT_SYMENT: syment = (size_t)d->d_un.d_val; break;
        case DT_JMPREL: jmprel = (const Elf64_Rela *)object_ptr(base, ph, phnum, (uintptr_t)d->d_un.d_ptr); break;
        case DT_PLTRELSZ: pltrelsz = (size_t)d->d_un.d_val; break;
        case DT_PLTREL: pltrel = (int)d->d_un.d_val; break;
        case DT_RELA: rela = (const Elf64_Rela *)object_ptr(base, ph, phnum, (uintptr_t)d->d_un.d_ptr); break;
        case DT_RELASZ: relasz = (size_t)d->d_un.d_val; break;
        case DT_RELAENT: relaent = (size_t)d->d_un.d_val; break;
        default: break;
        }
    }
    if (!symtab || !strtab || syment < sizeof(Elf64_Sym)) return 0;
    if (jmprel && pltrel == DT_RELA) scan_rela_table(s, base, ph, phnum, symtab, strtab, syment, jmprel, pltrelsz, sizeof(Elf64_Rela));
    if (rela) scan_rela_table(s, base, ph, phnum, symtab, strtab, syment, rela, relasz, relaent);
    return 0;
}

bool platform_patch_import(const char *dll, const char *name, void *replacement, void *real, void **orig) {
    (void)dll;
    if (orig) *orig = real;
    ImportSearch s = {.name = name, .replacement = replacement, .real = real, .found = false, .failed = false};
    dl_iterate_phdr(patch_object, &s);
    return s.found && !s.failed;
}

void platform_undo_imports(void) {
    while (g_nimports > 0) {
        int i = --g_nimports;
        write_mem(g_imports[i].slot, &g_imports[i].orig, sizeof(void *));
    }
}
