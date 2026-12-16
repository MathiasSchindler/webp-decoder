#pragma once

#include <stddef.h>

typedef struct OsWorkerChannel OsWorkerChannel;
typedef int (*OsWorkerTask)(OsWorkerChannel* channel, void* shared, void* context);

int os_worker_run(size_t shared_size, OsWorkerTask produce, OsWorkerTask consume, void* context);
int os_worker_wait(OsWorkerChannel* channel);
int os_worker_notify(OsWorkerChannel* channel);
