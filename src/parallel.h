#ifndef HAYA_PARALLEL_H
#define HAYA_PARALLEL_H
#include "base.h"

/* A worker parses with its private arenas. It publishes just the retained
   object and dependency strings in a region inherited from the parent.
   A missing result requests ordinary serial compilation of this file. */
enum { WORKER_FULL = 125, MAX_JOBS = 128 };
typedef void *(*Task)(const char *path);
void **parallel_map(Vec *paths, int jobs, Task run);
void result_arena(void *base, size_t size);
#endif
