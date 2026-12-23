/* Keep upstream synchronization and affinity code byte-identical. Route only
   its thread creation through the operation-owned registration trampoline. */
#include <pthread.h>
extern "C" int zpf_scheduled_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
#define pthread_create zpf_scheduled_pthread_create
#include "../../../vendor/7zip/C/Threads.c"
