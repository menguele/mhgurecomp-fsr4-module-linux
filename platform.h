// Platform services the FSR 4 module needs: code patching, import redirection, libraries and paths.
// Windows x64 and x86-64 Linux are supported; the rest of the module is platform-neutral.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// An opened library (LoadLibrary / dlopen).
typedef void *PlatformLibrary;

// Monotonic milliseconds, for timing the FSR context creation.
uint64_t platform_ticks_ms(void);

// Case-insensitive ASCII string equality (settings values, library names).
bool platform_str_eq_ci(const char *a, const char *b);

// Filesystem and library helpers. Paths are in the platform's native encoding.
bool platform_file_exists(const char *path);
void platform_file_version_str(const char *path, char *out, size_t out_size);
bool platform_library_open(const char *path, PlatformLibrary *out, char *err, size_t err_size);
void *platform_library_symbol(PlatformLibrary lib, const char *name);
PlatformLibrary platform_open_vulkan(char *err, size_t err_size);
void *platform_host_symbol(const char *name);

// Directory holding AMD's DLLs: the override path if given (a directory, or a file in it), else module_dir.
void platform_loader_directory(const char *override_path, const char *module_dir, char *out, size_t out_size);

// Code patching (the original bytes can be put back with another platform_write_code).
bool platform_write_code(void *where, const void *bytes, size_t n);

// Replace the import slots for `name` with `replacement`; *orig receives the old value (or `real`, a resolved
// address of the function, where import slots cannot be read before resolution). Undo with platform_undo_imports.
bool platform_patch_import(const char *dll, const char *name, void *replacement, void *real, void **orig);
void platform_undo_imports(void);
