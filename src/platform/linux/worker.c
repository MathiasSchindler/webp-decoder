#define _GNU_SOURCE

#include "../worker.h"
#include "../../common/os.h"

#include <errno.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

struct OsWorkerChannel {
	int receive;
	int send;
};

int os_worker_wait(OsWorkerChannel* channel) {
	char byte;
	ssize_t ret;
	do {
		ret = read(channel->receive, &byte, 1);
	} while (ret < 0 && errno == EINTR);
	if (ret == 1) return 0;
	if (ret == 0) errno = EPIPE;
	return -1;
}

int os_worker_notify(OsWorkerChannel* channel) {
	return os_write_all(channel->send, "r", 1);
}

int os_worker_run(size_t shared_size, OsWorkerTask produce, OsWorkerTask consume, void* context) {
	void* shared = mmap(NULL, shared_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (shared == MAP_FAILED) return -1;

	int ready[2] = {-1, -1};
	int release[2] = {-1, -1};
	int rc = -1;
	if (pipe(ready) == 0 && pipe(release) == 0) {
		const pid_t child = fork();
		if (child == 0) {
			(void)close(ready[1]);
			(void)close(release[0]);
			OsWorkerChannel channel = {ready[0], release[1]};
			_exit(consume(&channel, shared, context) != 0);
		}
		if (child > 0) {
			(void)close(release[1]);
			release[1] = -1;
			// Keep ready[0] open so a worker error does not SIGPIPE the producer.
			OsWorkerChannel channel = {release[0], ready[1]};
			rc = produce(&channel, shared, context);
			const int produce_errno = errno;
			(void)close(ready[1]);
			ready[1] = -1;
			int status = 0;
			pid_t ret;
			do {
				ret = waitpid(child, &status, 0);
			} while (ret < 0 && errno == EINTR);
			if (rc != 0) errno = produce_errno;
			else if (ret < 0) rc = -1;
			else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
				errno = EIO;
				rc = -1;
			}
		}
	}
	const int saved_errno = errno;
	for (int i = 0; i < 2; ++i) {
		if (ready[i] >= 0) (void)close(ready[i]);
		if (release[i] >= 0) (void)close(release[i]);
	}
	(void)munmap(shared, shared_size);
	errno = saved_errno;
	return rc;
}
