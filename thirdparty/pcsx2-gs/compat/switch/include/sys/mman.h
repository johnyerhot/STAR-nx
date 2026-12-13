// Horizon has no mmap for homebrew. PCSX2's GS build calls it in three places (common/FileSystem.cpp's file mapping,
// compat/HostStubs.cpp's recompiler block, GS.cpp's wrapped memory, which has its own __SWITCH__ version): anonymous
// memory comes from the heap, a file mapping fails (its callers read the file instead).
#pragma once
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED 0x10
#define MAP_FILE 0
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_FAILED ((void *)-1)

static inline void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
    (void)addr; (void)prot; (void)fd; (void)offset;
    if (!(flags & MAP_ANONYMOUS) || (flags & MAP_FIXED))
        return MAP_FAILED;
    void *p = aligned_alloc(0x1000, (length + 0xFFF) & ~(size_t)0xFFF);
    if (!p)
        return MAP_FAILED;
    memset(p, 0, length);
    return p;
}
static inline int munmap(void *addr, size_t length) { (void)length; free(addr); return 0; }
static inline int mprotect(void *addr, size_t len, int prot) { (void)addr; (void)len; (void)prot; return 0; }
static inline int madvise(void *addr, size_t len, int advice) { (void)addr; (void)len; (void)advice; return 0; }
