#include "../parallel.h"
#include "win32.h"

#include <errno.h>

typedef struct {
	OsParallelJob job;
	void* context;
	unsigned index;
	int status;
} WindowsJob;

static uint32_t run_job(void* argument) {
	WindowsJob* const task = argument;
	const int status = task->job(task->index, task->context);
	__atomic_store_n(&task->status, status == 0 ? 1 : 2, __ATOMIC_RELEASE);
	return 0;
}

int os_parallel_run(unsigned count, OsParallelJob job, void* context) {
	if (!job || count == 0 || count > OS_PARALLEL_MAX_JOBS) {
		errno = EINVAL;
		return -1;
	}
	WindowsJob tasks[OS_PARALLEL_MAX_JOBS - 1];
	WinHandle threads[OS_PARALLEL_MAX_JOBS - 1];
	unsigned started = 0;
	int failed = 0;
	for (unsigned i = 1; i < count; i++) {
		tasks[started] = (WindowsJob){job, context, i, 0};
		WinHandle thread = CreateThread(NULL, 0, run_job, &tasks[started], 0, NULL);
		if (!thread) {
			failed = 1;
			break;
		}
		threads[started++] = thread;
	}
	if (!failed && job(0, context) != 0) failed = 1;
	for (unsigned i = 0; i < started; i++) {
		if (WaitForSingleObject(threads[i], UINT32_MAX) != 0) {
			failed = 1;
			while (__atomic_load_n(&tasks[i].status, __ATOMIC_ACQUIRE) == 0) (void)SwitchToThread();
		}
		if (__atomic_load_n(&tasks[i].status, __ATOMIC_ACQUIRE) != 1) failed = 1;
		if (!CloseHandle(threads[i])) failed = 1;
	}
	if (!failed) return 0;
	errno = EIO;
	return -1;
}
