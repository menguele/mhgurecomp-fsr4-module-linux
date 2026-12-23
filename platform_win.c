// Windows x64 implementation of platform.h (PE import table, VirtualProtect, Win32 libraries).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

static wchar_t *wide_from_ansi(const char *path) {
    int n = MultiByteToWideChar(CP_ACP, 0, path, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w && !MultiByteToWideChar(CP_ACP, 0, path, -1, w, n)) { free(w); return NULL; }
    return w;
}

uint64_t platform_ticks_ms(void) { return GetTickCount64(); }

bool platform_str_eq_ci(const char *a, const char *b) { return _stricmp(a, b) == 0; }

bool platform_file_exists(const char *path) {
    wchar_t *w = wide_from_ansi(path);
    if (!w) return false;
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a != INVALID_FILE_ATTRIBUTES;
}

void platform_file_version_str(const char *path, char *out, size_t out_size) {
    snprintf(out, out_size, "?");
    wchar_t *w = wide_from_ansi(path);
    if (!w) return;
    DWORD z, sz = GetFileVersionInfoSizeW(w, &z);
    if (!sz) { free(w); return; }
    void *buf = malloc(sz);
    VS_FIXEDFILEINFO *fi;
    UINT l;
    if (buf && GetFileVersionInfoW(w, 0, sz, buf) && VerQueryValueW(buf, L"\\", (void **)&fi, &l) && fi)
        snprintf(out, out_size, "%u.%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS), HIWORD(fi->dwFileVersionLS),
                 LOWORD(fi->dwFileVersionLS));
    free(buf);
    free(w);
}

bool platform_library_open(const char *path, PlatformLibrary *out, char *err, size_t err_size) {
    wchar_t *w = wide_from_ansi(path);
    if (!w) {
        snprintf(err, err_size, "path conversion failed");
        return false;
    }
    HMODULE h = LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    DWORD e = GetLastError();
    free(w);
    if (!h) {
        snprintf(err, err_size, "error %lu", (unsigned long)e);
        return false;
    }
    *out = (PlatformLibrary)h;
    return true;
}

void *platform_library_symbol(PlatformLibrary lib, const char *name) {
    return (void *)GetProcAddress((HMODULE)lib, name);
}

PlatformLibrary platform_open_vulkan(char *err, size_t err_size) {
    HMODULE h = LoadLibraryA("vulkan-1.dll");
    if (!h) snprintf(err, err_size, "error %lu", (unsigned long)GetLastError());
    return (PlatformLibrary)h;
}

void *platform_host_symbol(const char *name) {
    return (void *)GetProcAddress(GetModuleHandleW(NULL), name);
}

void platform_loader_directory(const char *override_path, const char *module_dir, char *out, size_t out_size) {
    (void)override_path;  // Windows uses MHGU_FSR4_LOADER as the loader DLL path directly
    snprintf(out, out_size, "%s", module_dir ? module_dir : ".");
}

bool platform_write_code(void *where, const void *bytes, size_t n) {
    DWORD old;
    if (!VirtualProtect(where, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(where, bytes, n);
    VirtualProtect(where, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), where, n);
    return true;
}

// The import table entries changed, with what they held: platform_undo_imports puts them back (a module that says no
// must leave nothing behind).
#define MAX_IMPORT_SLOTS 2
static struct { ULONG_PTR *slot; ULONG_PTR orig; } g_iat[MAX_IMPORT_SLOTS];
static int g_niat;

void platform_undo_imports(void) {
    while (g_niat > 0) {
        int i = --g_niat;
        DWORD old;
        if (VirtualProtect(g_iat[i].slot, sizeof(void *), PAGE_READWRITE, &old)) {
            *g_iat[i].slot = g_iat[i].orig;
            VirtualProtect(g_iat[i].slot, sizeof(void *), old, &old);
        }
    }
}

bool platform_patch_import(const char *dll, const char *name, void *replacement, void *real, void **orig) {
    (void)real;  // the IAT slot already holds the resolved address
    HMODULE mod = GetModuleHandleW(NULL);
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return false;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dd->VirtualAddress); d->Name; d++) {
        if (_stricmp((const char *)(base + d->Name), dll)) continue;
        IMAGE_THUNK_DATA *oft = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *ft = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; oft->u1.AddressOfData; oft++, ft++) {
            if (IMAGE_SNAP_BY_ORDINAL(oft->u1.Ordinal)) continue;
            if (strcmp((const char *)((IMAGE_IMPORT_BY_NAME *)(base + oft->u1.AddressOfData))->Name, name)) continue;
            DWORD old;
            if (!VirtualProtect(&ft->u1.Function, sizeof(void *), PAGE_READWRITE, &old)) return false;
            *orig = (void *)ft->u1.Function;
            if (g_niat < MAX_IMPORT_SLOTS) g_iat[g_niat].slot = &ft->u1.Function, g_iat[g_niat++].orig = ft->u1.Function;
            ft->u1.Function = (ULONG_PTR)replacement;
            VirtualProtect(&ft->u1.Function, sizeof(void *), old, &old);
            return true;
        }
    }
    return false;
}
