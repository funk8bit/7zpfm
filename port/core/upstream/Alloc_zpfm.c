/* Linux explicit hugetlb adapter; other hosts use ordinary aligned allocation.
 * Unchanged upstream allocators retain their
 * alignment/offset/realloc contracts. Only BigAlloc/BigFree are replaced.
 * No MAP_NORESERVE: successful mappings reserve backing before use. */
#define _GNU_SOURCE
#ifndef Z7_LARGE_PAGES
#define Z7_LARGE_PAGES
#endif
#define BigAlloc zpf_upstream_BigAlloc
#define BigFree zpf_upstream_BigFree
#define g_BigAlloc zpf_upstream_BigAllocator
#include "../../../vendor/7zip/C/Alloc.c"
#undef BigAlloc
#undef BigFree
#undef g_BigAlloc
#include "../../abi/memory/zpfm_large_pages.h"
#include <pthread.h>
#include <stdio.h>
#include <errno.h>
#include <limits.h>

#ifdef __linux__
extern int zpf_large_pages_enabled(void);
typedef struct Mapping {
  void *ptr;
  size_t size;
  struct Mapping *next;
} Mapping;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static Mapping *mappings;
static size_t huge_size;
static int64_t attempts, successes, releases, fallbacks, last_error;
static void detect_page_size(void) {
  FILE *f = fopen("/proc/meminfo", "re");
  char line[256];
  unsigned long kb;
  if (!f)
    return;
  while (fgets(line, sizeof(line), f))
    if (sscanf(line, "Hugepagesize: %lu kB", &kb) == 1 && kb && kb <= SIZE_MAX / 1024) {
      size_t n = (size_t)kb * 1024;
      if (!(n & (n - 1)))
        huge_size = n;
      break;
    }
  fclose(f);
}
#endif
void *BigAlloc(size_t size) {
  if (!size || size > PTRDIFF_MAX)
    return NULL;
#ifdef __linux__
  void *p;
  int enabled = 0;
  pthread_once(&once, detect_page_size);
  /* Out of memory reading the setting (-1) fails the allocation: the engine
   * says out of memory and the operation ends. */
  if (huge_size && size >= huge_size && (enabled = zpf_large_pages_enabled()) < 0)
    return NULL;
  if (enabled) {
    size_t rounded = (size + huge_size - 1) & ~(huge_size - 1);
    Mapping *m = rounded >= size ? malloc(sizeof(*m)) : NULL;
    int error = ENOMEM;
    p = MAP_FAILED;
    if (m) {
      p = mmap(NULL, rounded, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB, -1, 0);
      if (p == MAP_FAILED)
        error = errno;
    }
    pthread_mutex_lock(&lock);
    ++attempts;
    if (p != MAP_FAILED) {
      m->ptr = p;
      m->size = rounded;
      m->next = mappings;
      mappings = m;
      ++successes;
      last_error = 0;
    } else {
      ++fallbacks;
      last_error = error;
      free(m);
    }
    pthread_mutex_unlock(&lock);
    if (p != MAP_FAILED)
      return p;
  }
#endif
  return z7_AlignedAlloc(size);
}
void BigFree(void *p) {
#ifdef __linux__
  Mapping **it, *m = NULL;
  if (!p)
    return;
  pthread_mutex_lock(&lock);
  for (it = &mappings; *it; it = &(*it)->next)
    if ((*it)->ptr == p) {
      m = *it;
      *it = m->next;
      break;
    }
  if (m) {
    if (munmap(m->ptr, m->size) == 0)
      ++releases;
    else
      last_error = errno;
  }
  pthread_mutex_unlock(&lock);
  if (m)
    free(m);
  else
    z7_AlignedFree(p);
#else
  z7_AlignedFree(p);
#endif
}
static void *allocate_big(ISzAllocPtr p, size_t n) {
  UNUSED_VAR(p) return BigAlloc(n);
}
static void free_big(ISzAllocPtr p, void *v) {
  UNUSED_VAR(p) BigFree(v);
}
const ISzAlloc g_BigAlloc = {allocate_big, free_big};
int64_t zpfm_large_pages_stats(ZpfmLargePagesStats *out) {
  if (!out)
    return ZPFM_ERR_INVALID_ARG;
#ifdef __linux__
  pthread_once(&once, detect_page_size);
  pthread_mutex_lock(&lock);
  *out =
      (ZpfmLargePagesStats){1, 1, (int64_t)huge_size, attempts, successes, releases, fallbacks, last_error};
  pthread_mutex_unlock(&lock);
#else
  /* This ABI describes explicit Linux hugetlb, not Darwin superpages. */
  *out = (ZpfmLargePagesStats){1, 0, 0, 0, 0, 0, 0, 0};
#endif
  return ZPFM_OK;
}
