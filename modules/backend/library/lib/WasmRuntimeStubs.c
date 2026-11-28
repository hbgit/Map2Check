/**
 * Copyright (C) 2026 Map2Check tool
 * SPDX-License-Identifier: GPL-2.0
 *
 * WasmRuntimeStubs -- the runtime a lifted WebAssembly module runs on.
 *
 * Linked (uninstrumented) after the passes, in --wasm mode only. Four parts:
 *
 *   1. wasm-rt memory and tables on calloc/realloc/free. The WABT runtime
 *      reserves linear memory with mmap and guard pages, which KLEE models
 *      poorly.
 *   2. Traps. wasm2c calls wasm_rt_trap for every runtime error of the module;
 *      each kind gets the meaning the native pipeline gives its counterpart.
 *   3. WASI preview 1, the imports a wasi-sdk program needs, without a host:
 *      stdin is nondeterministic input, everything else is inert.
 *   4. Memory safety of the linear memory: which byte ranges a program may
 *      touch, checked by calls MemoryTrackPass inserts in -wasm-mode.
 */

#include "wasm-rt.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* From the Map2Check library (Map2CheckFunctions.c, PropertyGenerator.c and
 * the nondet generator chosen at link time). Declared here rather than
 * included: this file is built against wasm-rt.h only. */
extern void map2check_error(void);
extern void map2check_success(void);
extern void map2check_assume(int expr);
extern unsigned char map2check_non_det_uchar(void);
extern unsigned map2check_non_det_unsigned(void);
extern void write_property(int violated, int line, const char *function_name);

/* PropertyGenerator's enum ViolatedProperty (Map2CheckTypes.h). */
#define M2C_FALSE_FREE 2
#define M2C_FALSE_DEREF 3

/* ------------------------------------------------------------------------
 * 1. Linear memory and tables
 * ---------------------------------------------------------------------- */

/* The data of the module's (one) linear memory while it is allocated. A run
 * that ends in a longjmp -- the AFL++ harness rejecting an input, or an
 * assumption pruning the path -- never reaches wasm2c_<mod>_free, and in
 * persistent mode the next run instantiates again: map2check_wasm_reset
 * releases the memory left behind. */
static uint8_t* g_live_memory = NULL;

/** Allocate WASM linear memory using calloc (KLEE-friendly). */
void wasm_rt_allocate_memory(wasm_rt_memory_t* mem,
                              uint64_t initial_pages,
                              uint64_t max_pages,
                              bool is64,
                              uint32_t page_size) {
    uint64_t byte_length = (uint64_t)page_size * initial_pages;
    mem->data = calloc(1, byte_length ? byte_length : 1);
    g_live_memory = mem->data;
    mem->data_end = mem->data + byte_length;
    mem->page_size = page_size;
    mem->size = byte_length;
    mem->pages = initial_pages;
    mem->max_pages = max_pages;
    /* mem->is64 = is64; // field may not exist in all WABT versions */
}

/** Grow WASM linear memory by `pages` using realloc (KLEE-friendly).
 *  Returns the previous page count, or UINT32_MAX on failure,
 *  matching the wasm-rt.h contract. Called by lifted code whenever
 *  the module executes `memory.grow` (e.g. sbrk/malloc in WASI libc). */
uint64_t wasm_rt_grow_memory(wasm_rt_memory_t* mem, uint64_t pages) {
    uint64_t old_pages = mem->pages;
    uint64_t new_pages = old_pages + pages;
    if (new_pages < old_pages || new_pages > mem->max_pages) {
        return (uint64_t)UINT32_MAX;
    }
    if (pages == 0) {
        return old_pages;
    }
    uint32_t page_size = mem->page_size ? mem->page_size : 65536;
    uint64_t old_size = mem->size;
    uint64_t new_size = new_pages * (uint64_t)page_size;
    uint8_t* new_data = (uint8_t*)realloc(mem->data, new_size);
    if (!new_data) {
        return (uint64_t)UINT32_MAX;
    }
    memset(new_data + old_size, 0, new_size - old_size);
    if (g_live_memory == mem->data) g_live_memory = new_data;
    mem->data = new_data;
    mem->data_end = new_data + new_size;
    mem->pages = new_pages;
    mem->size = new_size;
    return old_pages;
}

/** Free WASM linear memory. */
void wasm_rt_free_memory(wasm_rt_memory_t* mem) {
    if (g_live_memory == mem->data) g_live_memory = NULL;
    free(mem->data);
    mem->data = NULL;
    mem->size = 0;
}

/* Tables. An element is a wasm_rt_funcref_t (type, function, tail-callee,
 * instance: 32 bytes), not a pointer: sized as sizeof(void*), the table of
 * any module with an indirect call -- all of wasi-libc's stdio -- was
 * overrun by funcref_table_init, and KLEE stopped every path there ("memory
 * error: out of bound pointer" in memcpy, from instantiate). */
void wasm_rt_allocate_funcref_table(wasm_rt_funcref_table_t* table,
                                     uint32_t elements,
                                     uint32_t max_elements) {
    table->data = calloc(elements ? elements : 1, sizeof(wasm_rt_funcref_t));
    table->size = elements;
    table->max_size = max_elements;
}

void wasm_rt_free_funcref_table(wasm_rt_funcref_table_t* table) {
    free(table->data);
    table->data = NULL;
    table->size = 0;
}

uint32_t wasm_rt_grow_funcref_table(wasm_rt_funcref_table_t* table,
                                    uint32_t delta, wasm_rt_funcref_t init) {
    uint32_t old_size = table->size;
    uint64_t new_size = (uint64_t)old_size + delta;
    if (new_size > table->max_size) return UINT32_MAX;
    if (delta == 0) return old_size;
    wasm_rt_funcref_t* data = (wasm_rt_funcref_t*)realloc(
        table->data, (size_t)new_size * sizeof(wasm_rt_funcref_t));
    if (data == NULL) return UINT32_MAX;
    for (uint64_t i = old_size; i < new_size; i++) data[i] = init;
    table->data = data;
    table->size = (uint32_t)new_size;
    return old_size;
}

void wasm_rt_allocate_externref_table(wasm_rt_externref_table_t* table,
                                       uint32_t elements,
                                       uint32_t max_elements) {
    table->data =
        calloc(elements ? elements : 1, sizeof(wasm_rt_externref_t));
    table->size = elements;
    table->max_size = max_elements;
}

void wasm_rt_free_externref_table(wasm_rt_externref_table_t* table) {
    free(table->data);
    table->data = NULL;
    table->size = 0;
}

uint32_t wasm_rt_grow_externref_table(wasm_rt_externref_table_t* table,
                                      uint32_t delta,
                                      wasm_rt_externref_t init) {
    uint32_t old_size = table->size;
    uint64_t new_size = (uint64_t)old_size + delta;
    if (new_size > table->max_size) return UINT32_MAX;
    if (delta == 0) return old_size;
    wasm_rt_externref_t* data = (wasm_rt_externref_t*)realloc(
        table->data, (size_t)new_size * sizeof(wasm_rt_externref_t));
    if (data == NULL) return UINT32_MAX;
    for (uint64_t i = old_size; i < new_size; i++) data[i] = init;
    table->data = data;
    table->size = (uint32_t)new_size;
    return old_size;
}

static int g_wasm_rt_initialized = 1;  // Always initialized for KLEE

bool wasm_rt_is_initialized(void) {
    return g_wasm_rt_initialized;
}

void wasm_rt_init(void) {
    g_wasm_rt_initialized = 1;
}

void wasm_rt_free(void) {
    g_wasm_rt_initialized = 0;
}

/* ------------------------------------------------------------------------
 * 2. Traps
 * ---------------------------------------------------------------------- */

/* Every trap used to be a violation, so a module that trapped for any reason
 * was FALSE. Now:
 *   OOB          an access outside the linear memory (wasm2c's own bounds
 *                check): a memory-safety violation, valid-deref.
 *   UNREACHABLE  what abort() compiles to (wasi-libc: __builtin_trap). The
 *                native pipeline prunes the path of a program's own abort()
 *                (NonDetPass, rewriteAbortCallsToPrune); so does this.
 *   the rest     division by zero, a trapping float-to-int conversion, a bad
 *                call_indirect, call-stack exhaustion: not memory safety, and
 *                no property of this mode. abort() ends the path the way a
 *                crash would: KLEE records an .err (no TRUE from that run) and
 *                no violation is reported. */
/* Section 4: the module's functions on the call stack. */
static const char* violation_site(void);

void wasm_rt_trap(wasm_rt_trap_t code) {
    if (code == WASM_RT_TRAP_OOB) {
        write_property(M2C_FALSE_DEREF, 0, violation_site());
        map2check_error();
        return;
    }
    if (code == WASM_RT_TRAP_UNREACHABLE) {
        map2check_assume(0);
        return;
    }
    abort();
}

/* ------------------------------------------------------------------------
 * 3. WASI preview 1
 * ---------------------------------------------------------------------- */

/* The module's linear memory, set by the generated main() right after
 * instantiation (Caller::generateWasmWrapperStatic). The imports receive an
 * opaque instance pointer, NULL here, so this is how they reach memory. */
wasm_rt_memory_t* map2check_wasi_memory = NULL;

struct w2c_wasi__snapshot__preview1;

#define WASI_ESUCCESS 0
#define WASI_EBADF 8
#define WASI_EFAULT 21
#define WASI_ENOSYS 52
#define WASI_ESPIPE 70

/* Total bytes stdin can deliver over the whole run. Every byte is a
 * nondeterministic input, so this bounds what an exhaustive KLEE run covers:
 * a TRUE in --wasm mode holds for inputs of at most this many bytes. Eight is
 * enough for the integers the Juliet fgets variants parse ("10", "-1") and
 * keeps atoi's paths few enough to exhaust. */
#define M2C_WASI_STDIN_MAX 8u
static unsigned g_stdin_delivered = 0;

static uint8_t* wasi_ptr(uint32_t offset, uint64_t size) {
    wasm_rt_memory_t* mem = map2check_wasi_memory;
    if (mem == NULL || (uint64_t)offset + size > mem->size) return NULL;
    return mem->data + offset;
}

static int wasi_store32(uint32_t offset, uint32_t value) {
    uint8_t* p = wasi_ptr(offset, 4);
    if (p == NULL) return 0;
    memcpy(p, &value, 4);
    return 1;
}

static int wasi_store64(uint32_t offset, uint64_t value) {
    uint8_t* p = wasi_ptr(offset, 8);
    if (p == NULL) return 0;
    memcpy(p, &value, 8);
    return 1;
}

static int wasi_load32(uint32_t offset, uint32_t* value) {
    uint8_t* p = wasi_ptr(offset, 4);
    if (p == NULL) return 0;
    memcpy(value, p, 4);
    return 1;
}

/** No arguments: argc = 0, no argv buffer. */
uint32_t w2c_wasi__snapshot__preview1_args_sizes_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t argc_ptr,
    uint32_t buf_size_ptr) {
    (void)instance;
    if (!wasi_store32(argc_ptr, 0) || !wasi_store32(buf_size_ptr, 0))
        return WASI_EFAULT;
    return WASI_ESUCCESS;
}

uint32_t w2c_wasi__snapshot__preview1_args_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t argv,
    uint32_t argv_buf) {
    (void)instance; (void)argv; (void)argv_buf;
    return WASI_ESUCCESS;
}

/** No environment. */
uint32_t w2c_wasi__snapshot__preview1_environ_sizes_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t count_ptr,
    uint32_t buf_size_ptr) {
    (void)instance;
    if (!wasi_store32(count_ptr, 0) || !wasi_store32(buf_size_ptr, 0))
        return WASI_EFAULT;
    return WASI_ESUCCESS;
}

uint32_t w2c_wasi__snapshot__preview1_environ_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t environ,
    uint32_t environ_buf) {
    (void)instance; (void)environ; (void)environ_buf;
    return WASI_ESUCCESS;
}

/** Time stands still at 0: Juliet seeds srand(time(NULL)) and the run must
 *  not depend on the host clock. */
uint32_t w2c_wasi__snapshot__preview1_clock_time_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t clock_id,
    uint64_t precision, uint32_t time_ptr) {
    (void)instance; (void)clock_id; (void)precision;
    if (!wasi_store64(time_ptr, 0)) return WASI_EFAULT;
    return WASI_ESUCCESS;
}

/** fd 0 delivers nondeterministic bytes, a nondeterministic number of them
 *  (0 is end of file), up to M2C_WASI_STDIN_MAX over the run. Other fds read
 *  as empty. */
uint32_t w2c_wasi__snapshot__preview1_fd_read(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t iovs,
    uint32_t iovs_len, uint32_t nread_ptr) {
    (void)instance;
    uint32_t total = 0;
    if (fd == 0) {
        uint64_t room = 0;
        for (uint32_t i = 0; i < iovs_len; i++) {
            uint32_t len = 0;
            if (!wasi_load32(iovs + 8 * i + 4, &len)) return WASI_EFAULT;
            room += len;
        }
        unsigned left = M2C_WASI_STDIN_MAX - g_stdin_delivered;
        if (room < left) left = (unsigned)room;
        unsigned want = map2check_non_det_unsigned() % (left + 1);
        for (uint32_t i = 0; i < iovs_len && total < want; i++) {
            uint32_t buf = 0, len = 0;
            if (!wasi_load32(iovs + 8 * i, &buf) ||
                !wasi_load32(iovs + 8 * i + 4, &len))
                return WASI_EFAULT;
            for (uint32_t k = 0; k < len && total < want; k++, total++) {
                uint8_t* p = wasi_ptr(buf + k, 1);
                if (p == NULL) return WASI_EFAULT;
                *p = map2check_non_det_uchar();
            }
        }
        g_stdin_delivered += total;
    }
    if (!wasi_store32(nread_ptr, total)) return WASI_EFAULT;
    return WASI_ESUCCESS;
}

/** Output is discarded but reported as fully written. */
uint32_t w2c_wasi__snapshot__preview1_fd_write(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t iovs,
    uint32_t iovs_len, uint32_t nwritten_ptr) {
    (void)instance; (void)fd;
    uint32_t total = 0;
    for (uint32_t i = 0; i < iovs_len; i++) {
        uint32_t len = 0;
        if (!wasi_load32(iovs + 8 * i + 4, &len)) return WASI_EFAULT;
        total += len;
    }
    if (!wasi_store32(nwritten_ptr, total)) return WASI_EFAULT;
    return WASI_ESUCCESS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_seek(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd,
    uint64_t offset, uint32_t whence, uint32_t newoffset_ptr) {
    (void)instance; (void)fd; (void)offset; (void)whence; (void)newoffset_ptr;
    return WASI_ESPIPE;
}

uint32_t w2c_wasi__snapshot__preview1_fd_close(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd) {
    (void)instance; (void)fd;
    return WASI_ESUCCESS;
}

/** The standard streams are character devices without seek rights, so
 *  wasi-libc's isatty() holds for them; any other fd is closed. */
uint32_t w2c_wasi__snapshot__preview1_fd_fdstat_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd,
    uint32_t stat_ptr) {
    (void)instance;
    if (fd > 2) return WASI_EBADF;
    uint8_t* p = wasi_ptr(stat_ptr, 24);
    if (p == NULL) return WASI_EFAULT;
    memset(p, 0, 24);
    p[0] = 2; /* __WASI_FILETYPE_CHARACTER_DEVICE */
    return WASI_ESUCCESS;
}

/** No preopened directories: the enumeration in wasi-libc's startup ends at
 *  the first fd. */
uint32_t w2c_wasi__snapshot__preview1_fd_prestat_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd,
    uint32_t buf) {
    (void)instance; (void)fd; (void)buf;
    return WASI_EBADF;
}

uint32_t w2c_wasi__snapshot__preview1_fd_prestat_dir_name(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd,
    uint32_t path, uint32_t path_len) {
    (void)instance; (void)fd; (void)path; (void)path_len;
    return WASI_EBADF;
}

uint32_t w2c_wasi__snapshot__preview1_random_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t buf,
    uint32_t buf_len) {
    (void)instance;
    uint8_t* p = wasi_ptr(buf, buf_len);
    if (p == NULL) return WASI_EFAULT;
    memset(p, 0, buf_len);
    return WASI_ESUCCESS;
}

/* The rest of WASI preview 1. No file system, no sockets, no polling: each
 * call fails with ENOSYS, which wasi-libc turns into -1/errno like any
 * failed system call. Without them a module that imports one -- anything
 * linked with --export-all imports them all -- did not link: the AFL++
 * binary was not built and KLEE stopped every path at the external call. */

uint32_t w2c_wasi__snapshot__preview1_fd_advise(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint64_t offset, uint64_t len, uint32_t advice) {
    (void)instance; (void)fd; (void)offset; (void)len; (void)advice;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_allocate(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint64_t offset, uint64_t len) {
    (void)instance; (void)fd; (void)offset; (void)len;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_datasync(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd) {
    (void)instance; (void)fd;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_fdstat_set_flags(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t flags) {
    (void)instance; (void)fd; (void)flags;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_fdstat_set_rights(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint64_t base, uint64_t inheriting) {
    (void)instance; (void)fd; (void)base; (void)inheriting;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_filestat_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t buf) {
    (void)instance; (void)fd; (void)buf;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_filestat_set_size(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint64_t size) {
    (void)instance; (void)fd; (void)size;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_filestat_set_times(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint64_t atim, uint64_t mtim, uint32_t flags) {
    (void)instance; (void)fd; (void)atim; (void)mtim; (void)flags;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_pread(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t iovs, uint32_t iovs_len, uint64_t offset, uint32_t nread_ptr) {
    (void)instance; (void)fd; (void)iovs; (void)iovs_len; (void)offset; (void)nread_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_pwrite(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t iovs, uint32_t iovs_len, uint64_t offset, uint32_t nwritten_ptr) {
    (void)instance; (void)fd; (void)iovs; (void)iovs_len; (void)offset; (void)nwritten_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_readdir(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t buf, uint32_t buf_len, uint64_t cookie, uint32_t used_ptr) {
    (void)instance; (void)fd; (void)buf; (void)buf_len; (void)cookie; (void)used_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_renumber(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t from, uint32_t to) {
    (void)instance; (void)from; (void)to;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_sync(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd) {
    (void)instance; (void)fd;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_create_directory(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t path, uint32_t path_len) {
    (void)instance; (void)fd; (void)path; (void)path_len;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_filestat_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t flags, uint32_t path, uint32_t path_len, uint32_t buf) {
    (void)instance; (void)fd; (void)flags; (void)path; (void)path_len; (void)buf;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_filestat_set_times(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t flags, uint32_t path, uint32_t path_len, uint64_t atim, uint64_t mtim, uint32_t fst_flags) {
    (void)instance; (void)fd; (void)flags; (void)path; (void)path_len; (void)atim; (void)mtim; (void)fst_flags;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_link(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t old_fd, uint32_t old_flags, uint32_t old_path, uint32_t old_len, uint32_t new_fd, uint32_t new_path, uint32_t new_len) {
    (void)instance; (void)old_fd; (void)old_flags; (void)old_path; (void)old_len; (void)new_fd; (void)new_path; (void)new_len;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_open(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t dirflags, uint32_t path, uint32_t path_len, uint32_t oflags, uint64_t rights_base, uint64_t rights_inheriting, uint32_t fdflags, uint32_t fd_ptr) {
    (void)instance; (void)fd; (void)dirflags; (void)path; (void)path_len; (void)oflags; (void)rights_base; (void)rights_inheriting; (void)fdflags; (void)fd_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_readlink(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t path, uint32_t path_len, uint32_t buf, uint32_t buf_len, uint32_t used_ptr) {
    (void)instance; (void)fd; (void)path; (void)path_len; (void)buf; (void)buf_len; (void)used_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_remove_directory(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t path, uint32_t path_len) {
    (void)instance; (void)fd; (void)path; (void)path_len;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_rename(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t old_path, uint32_t old_len, uint32_t new_fd, uint32_t new_path, uint32_t new_len) {
    (void)instance; (void)fd; (void)old_path; (void)old_len; (void)new_fd; (void)new_path; (void)new_len;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_symlink(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t old_path, uint32_t old_len, uint32_t fd, uint32_t new_path, uint32_t new_len) {
    (void)instance; (void)old_path; (void)old_len; (void)fd; (void)new_path; (void)new_len;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_path_unlink_file(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t path, uint32_t path_len) {
    (void)instance; (void)fd; (void)path; (void)path_len;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_poll_oneoff(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t in, uint32_t out, uint32_t nsubscriptions, uint32_t nevents_ptr) {
    (void)instance; (void)in; (void)out; (void)nsubscriptions; (void)nevents_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_sock_accept(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t flags, uint32_t fd_ptr) {
    (void)instance; (void)fd; (void)flags; (void)fd_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_sock_recv(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t ri_data, uint32_t ri_data_len, uint32_t ri_flags, uint32_t ro_datalen_ptr, uint32_t ro_flags_ptr) {
    (void)instance; (void)fd; (void)ri_data; (void)ri_data_len; (void)ri_flags; (void)ro_datalen_ptr; (void)ro_flags_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_sock_send(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t si_data, uint32_t si_data_len, uint32_t si_flags, uint32_t so_datalen_ptr) {
    (void)instance; (void)fd; (void)si_data; (void)si_data_len; (void)si_flags; (void)so_datalen_ptr;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_sock_shutdown(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd, uint32_t how) {
    (void)instance; (void)fd; (void)how;
    return WASI_ENOSYS;
}

uint32_t w2c_wasi__snapshot__preview1_clock_res_get(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t clock_id,
    uint32_t resolution_ptr) {
    (void)instance; (void)clock_id;
    if (!wasi_store64(resolution_ptr, 1)) return WASI_EFAULT;
    return WASI_ESUCCESS;
}

uint32_t w2c_wasi__snapshot__preview1_fd_tell(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t fd,
    uint32_t offset_ptr) {
    (void)instance; (void)fd; (void)offset_ptr;
    return WASI_ESPIPE;
}

uint32_t w2c_wasi__snapshot__preview1_sched_yield(
    struct w2c_wasi__snapshot__preview1* instance) {
    (void)instance;
    return WASI_ESUCCESS;
}

/** exit(): the end of the run, as for a native exit(), before which
 *  Map2CheckLibrary inserts its "exit function" -- map2check_success
 *  (LibraryFunctions.hpp), which records NONE and then runs the end-of-run
 *  checks. With map2check_exit instead no property file was written, and an
 *  exhaustive run of a program that calls exit() could only be UNKNOWN. It
 *  used to return, and the lifted code then executed the `unreachable` after
 *  the call. */
void w2c_wasi__snapshot__preview1_proc_exit(
    struct w2c_wasi__snapshot__preview1* instance, uint32_t code) {
    (void)instance;
    map2check_success();
    exit((int)code);
}

/* ------------------------------------------------------------------------
 * 4. Memory safety of the linear memory
 * ---------------------------------------------------------------------- */

/* A lifted module keeps its stack, its globals and its heap in one linear
 * memory, and the binary carries no bounds for stack or global objects. What
 * it does carry is the allocator: every call to malloc, calloc, realloc,
 * aligned_alloc and free is a call in the lifted code, which MemoryTrackPass
 * brackets with map2check_wasm_alloc_enter/_leave. So:
 *
 *   - the blocks the program holds are known exactly;
 *   - wasm-ld puts the heap above the data and the stack, so everything from
 *     the lowest block (less its chunk header) up is heap;
 *   - an access in the heap must lie inside one live block: anything else is
 *     an overflow, an underflow or a use after free (valid-deref);
 *   - an access below the heap (stack, globals) is not checked: an overflow
 *     there goes unreported. A TRUE in --wasm mode means "no violation in the
 *     heap or outside the linear memory", not that the stack is safe.
 *
 * The allocator's own code reads and writes chunk headers and free lists in
 * the heap; checks are off while it runs (g_alloc_depth > 0), and the calls
 * it makes to itself (malloc -> dlmalloc, calloc -> dlmalloc) are not
 * recorded twice: only the outermost call counts.
 *
 * Checks start with the first block. Before it the heap's lower end is not
 * known, and nothing is checked (no false alarm, no detection). */

#define M2C_WASM_ALLOC_MALLOC 1   /* (size) -> ptr, also dlmalloc */
#define M2C_WASM_ALLOC_CALLOC 2   /* (n, size) -> ptr */
#define M2C_WASM_ALLOC_REALLOC 3  /* (ptr, size) -> ptr */
#define M2C_WASM_ALLOC_ALIGNED 4  /* (alignment, size) -> ptr */
#define M2C_WASM_ALLOC_FREE 5     /* (ptr) */

/* dlmalloc's chunk header on wasm32 (prev_foot + head). An underwrite of the
 * lowest block lands in it, so it belongs to the heap. */
#define M2C_WASM_CHUNK_HEADER 8u
#define M2C_WASM_MAX_BLOCKS 1024u

static uint64_t g_block_start[M2C_WASM_MAX_BLOCKS];
static uint64_t g_block_size[M2C_WASM_MAX_BLOCKS];
static char g_block_live[M2C_WASM_MAX_BLOCKS];
static unsigned g_block_count = 0;
/* Lowest heap offset seen; UINT64_MAX until the first block. */
static uint64_t g_heap_low = UINT64_MAX;
/* Set when the table is full: from then on the heap is not checked. */
static int g_heap_untracked = 0;
static int g_alloc_depth = 0;

/* Where a violation happened: the module's functions on the call stack,
 * pushed and popped by calls MemoryTrackPass puts at the entry and the
 * returns of every lifted function, with their names from the module's name
 * section. The binary has no line table left (wasm2c drops the DWARF), so a
 * function is the finest location there is; the innermost frames are
 * reported, innermost first, e.g. "memcpy<-CWE122_..._bad<-main". */
#define M2C_WASM_FRAMES 64u
#define M2C_WASM_REPORTED_FRAMES 10u
static const char* g_frames[M2C_WASM_FRAMES];
static unsigned g_frame_depth = 0;
static char g_where[1024];

void map2check_wasm_enter_function(const char* name) {
    if (g_frame_depth < M2C_WASM_FRAMES) g_frames[g_frame_depth] = name;
    g_frame_depth++;
}

void map2check_wasm_leave_function(void) {
    if (g_frame_depth > 0) g_frame_depth--;
}

static const char* violation_site(void) {
    g_where[0] = '\0';
    unsigned depth = g_frame_depth < M2C_WASM_FRAMES ? g_frame_depth
                                                     : M2C_WASM_FRAMES;
    size_t used = 0;
    for (unsigned k = 0; k < depth && k < M2C_WASM_REPORTED_FRAMES; k++) {
        const char* name = g_frames[depth - 1 - k];
        size_t len = strlen(name);
        if (used + len + 3 >= sizeof(g_where)) break;
        if (k > 0) {
            memcpy(g_where + used, "<-", 2);
            used += 2;
        }
        memcpy(g_where + used, name, len);
        used += len;
        g_where[used] = '\0';
    }
    return g_where;
}

/* The null page. wasm has no unmapped page 0: a NULL dereference reads or
 * writes linear memory like any other access. wasm-ld puts either nothing
 * there (data first, from --global-base=1024) or the far end of the stack
 * (stack first, the wasi-sdk default: the stack grows down from
 * __stack_pointer towards 0). Either way a program reaches the first
 * kilobyte only through a null (or nearly null: a field of a null struct)
 * pointer, unless its stack is nearly exhausted; so accesses there are
 * valid-deref violations. With a small stack the page shrinks to 1/16 of the
 * stack (map2check_wasm_set_stack_top), so a deep but legal stack is not
 * flagged. */
#define M2C_WASM_NULL_PAGE 1024u
static uint64_t g_null_limit = M2C_WASM_NULL_PAGE;

static int find_live_block(uint64_t start) {
    for (unsigned i = g_block_count; i > 0; i--) {
        if (g_block_live[i - 1] && g_block_start[i - 1] == start)
            return (int)(i - 1);
    }
    return -1;
}

static void record_block(uint64_t start, uint64_t size) {
    if (start == 0) return; /* allocation failed */
    if (g_block_count == M2C_WASM_MAX_BLOCKS) {
        g_heap_untracked = 1;
        return;
    }
    g_block_start[g_block_count] = start;
    g_block_size[g_block_count] = size;
    g_block_live[g_block_count] = 1;
    g_block_count++;
    uint64_t low = start > M2C_WASM_CHUNK_HEADER ? start - M2C_WASM_CHUNK_HEADER
                                                 : 0;
    if (low < g_heap_low) g_heap_low = low;
}

/* free(p) and realloc(p, n) on a p the program does not hold. */
static void check_free(uint64_t start) {
    if (start == 0 || g_heap_untracked) return;
    if (find_live_block(start) < 0) {
        write_property(M2C_FALSE_FREE, 0, violation_site());
        map2check_error();
    }
}

static void release_block(uint64_t start) {
    int i = find_live_block(start);
    if (i >= 0) g_block_live[i] = 0;
}

/* Called by the generated main() before it instantiates the module. Under
 * KLEE every path starts from a fresh process and this is a no-op; the AFL++
 * harness runs main() many times in one process (persistent mode), and
 * without it the second run inherited the first one's blocks (an overflow
 * into a block of an earlier run read as in bounds), its allocator depth (a
 * run cut short inside malloc left every later check off) and its stdin
 * budget (every later run read an empty stdin). */
void map2check_wasm_reset(void) {
    if (g_live_memory != NULL) {
        free(g_live_memory);
        g_live_memory = NULL;
    }
    g_block_count = 0;
    g_heap_low = UINT64_MAX;
    g_heap_untracked = 0;
    g_alloc_depth = 0;
    g_frame_depth = 0;
    g_null_limit = M2C_WASM_NULL_PAGE;
    g_stdin_delivered = 0;
    map2check_wasi_memory = NULL;
}

/* Called by the generated main() with the initial __stack_pointer, when the
 * module has one. */
void map2check_wasm_set_stack_top(uint64_t top) {
    if (top / 16 < g_null_limit) g_null_limit = top / 16;
}

void map2check_wasm_alloc_enter(int32_t kind, uint64_t a0) {
    if (g_alloc_depth == 0 &&
        (kind == M2C_WASM_ALLOC_FREE || kind == M2C_WASM_ALLOC_REALLOC)) {
        check_free(a0);
    }
    g_alloc_depth++;
}

void map2check_wasm_alloc_leave(int32_t kind, uint64_t ret, uint64_t a0,
                                uint64_t a1) {
    g_alloc_depth--;
    if (g_alloc_depth != 0) return;
    switch (kind) {
        case M2C_WASM_ALLOC_MALLOC:
            record_block(ret, a0);
            break;
        case M2C_WASM_ALLOC_CALLOC:
            record_block(ret, a0 * a1);
            break;
        case M2C_WASM_ALLOC_ALIGNED:
            record_block(ret, a1);
            break;
        case M2C_WASM_ALLOC_REALLOC:
            /* dlrealloc(p, 0) frees p and returns 0; a failed realloc keeps
             * p. */
            if (ret != 0) {
                if (a0 != 0) release_block(a0);
                record_block(ret, a1);
            } else if (a1 == 0 && a0 != 0) {
                release_block(a0);
            }
            break;
        case M2C_WASM_ALLOC_FREE:
            if (a0 != 0) release_block(a0);
            break;
        default:
            break;
    }
}

/* An aligned word load whose first byte is inside a live block and that does
 * not cross the next alignment boundary past the block's end. musl's string
 * functions (strlen, memchr, strchr... in wasi-libc) read a word at a time
 * once aligned, and read up to 3 (7) bytes past the terminator inside the
 * last word: harmless, the word never leaves the allocator's chunk, but read
 * strictly it made a correct program FALSE (Juliet CWE416 return_freed_ptr,
 * good variant: printLine of a 9-byte string). Loads only: a store past the
 * end is a write the program did itself. */
static int word_overread_of_block(uint64_t offset, uint64_t size) {
    if ((size != 4 && size != 8) || offset % size != 0) return 0;
    for (unsigned i = g_block_count; i > 0; i--) {
        unsigned b = i - 1;
        if (!g_block_live[b]) continue;
        uint64_t start = g_block_start[b], end = start + g_block_size[b];
        uint64_t rounded = (end + size - 1) / size * size;
        if (offset >= start && offset < end && offset + size <= rounded)
            return 1;
    }
    return 0;
}

void map2check_wasm_check_access(uint64_t offset, uint64_t size,
                                 int32_t is_load) {
    if (g_alloc_depth > 0 || size == 0) return;
    if (offset < g_null_limit) {
        write_property(M2C_FALSE_DEREF, 0, violation_site());
        map2check_error();
        return;
    }
    if (g_heap_untracked || g_heap_low == UINT64_MAX) return;
    uint64_t end = offset + size;
    if (end <= g_heap_low) return;
    for (unsigned i = g_block_count; i > 0; i--) {
        unsigned b = i - 1;
        if (g_block_live[b] && offset >= g_block_start[b] &&
            end <= g_block_start[b] + g_block_size[b])
            return;
    }
    if (is_load && word_overread_of_block(offset, size)) return;
    write_property(M2C_FALSE_DEREF, 0, violation_site());
    map2check_error();
}
