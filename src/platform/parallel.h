#pragma once

enum { OS_PARALLEL_MAX_JOBS = 8 };

typedef int (*OsParallelJob)(unsigned index, void* context);

// Each job owns its output by index. The caller retains all storage and this
// call joins everything it starts before returning, including on failure.
int os_parallel_run(unsigned count, OsParallelJob job, void* context);
