#define _GNU_SOURCE

#include "../parallel.h"
#include "../../arch/x86_64/linux_syscall.h"

#include <errno.h>
#include <sched.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/syscall.h>

enum { GUARD_BYTES = 4096, STACK_BYTES = 64 * 1024, FUTEX_WAIT_OP = 0 };

typedef struct {
	OsParallelJob job;
	void* context;
	unsigned index;
	int tid;
	int status;
} LinuxJob;

long webp_linux_clone_worker(unsigned long flags, void* stack_top, int* tid,
                             void (*entry)(void*), void* context);

static void run_job(void* argument) {
	LinuxJob* const task = argument;
	__atomic_store_n(&task->status, task->job(task->index, task->context), __ATOMIC_RELEASE);
}

int os_parallel_run(unsigned count, OsParallelJob job, void* context) {
	if (!job || count == 0 || count > OS_PARALLEL_MAX_JOBS) {
		errno = EINVAL;
		return -1;
	}
	const unsigned long flags = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD |
	                            CLONE_SYSVSEM | CLONE_PARENT_SETTID | CLONE_CHILD_CLEARTID;
	const size_t length = GUARD_BYTES + STACK_BYTES;
	LinuxJob tasks[OS_PARALLEL_MAX_JOBS - 1];
	void* stacks[OS_PARALLEL_MAX_JOBS - 1];
	unsigned started = 0;
	int error = 0;
	for (unsigned i = 1; i < count; i++) {
		void* stack = mmap(NULL, length, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (stack == MAP_FAILED) {
			error = errno;
			break;
		}
		const long protect = sys_call3(SYS_mprotect, (long)((char*)stack + GUARD_BYTES),
		                               (long)STACK_BYTES, PROT_READ | PROT_WRITE);
		if (protect < 0) {
			error = (int)-protect;
			(void)munmap(stack, length);
			break;
		}
		LinuxJob* task = &tasks[started];
		*task = (LinuxJob){job, context, i, 0, -1};
		const long tid = webp_linux_clone_worker(flags, (char*)stack + length, &task->tid, run_job, task);
		if (tid < 0) {
			error = (int)-tid;
			(void)munmap(stack, length);
			break;
		}
		stacks[started++] = stack;
	}
	if (!error && job(0, context) != 0) error = EIO;
	for (unsigned i = 0; i < started; i++) {
		int tid;
		while ((tid = __atomic_load_n(&tasks[i].tid, __ATOMIC_ACQUIRE)) != 0) {
			const long rc = sys_call6(SYS_futex, (long)&tasks[i].tid, FUTEX_WAIT_OP, tid, 0, 0, 0);
			if (rc < 0 && rc != -EAGAIN && rc != -EINTR) {
				if (!error) error = (int)-rc;
				(void)sys_call1(SYS_sched_yield, 0);
			}
		}
		if (__atomic_load_n(&tasks[i].status, __ATOMIC_ACQUIRE) != 0 && !error) error = EIO;
		(void)munmap(stacks[i], length);
	}
	if (!error) return 0;
	errno = error;
	return -1;
}
