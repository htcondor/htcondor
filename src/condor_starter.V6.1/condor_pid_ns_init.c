/***************************************************************
 *
 * Copyright (C) 1990-2013, Condor Team, Computer Sciences Department,
 * University of Wisconsin-Madison, WI.
 * 
 * Licensed under the Apache License, Version 2.0 (the "License"); you
 * may not use this file except in compliance with the License.  You may
 * obtain a copy of the License at
 * 
 *    http://www.apache.org/licenses/LICENSE-2.0
 * 
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ***************************************************************/


#define _GNU_SOURCE // for ppoll()
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/inotify.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <stdbool.h>


// When running with PID namespaces enabled (via the
// USE_PID_NAMESPACES = true 
// flag, the process that the starter forks (usually the job) runs
// with pid 1, at least to processes within the namespace.  PID 1
// has special responsibilities.  First, all signals sent to it
// (except SIGKILL, SIGSTOP and SIGCONT) are blocked if there is
// no handler installed.  So, if we just ran the job as pid 1, 
// the softkill signal (SIGQUIT) isn't delivered, and after a condor_rm
// the job continues runnning until a hardkill.
//
// Also, the pid 1 acts like the real init wrt reaping orphan processes.
// If a child of this process forks a grandchild, and the child dies, the
// grandchild is reparented to this pid 1, not the ur-pid 1 launched by
// the kernel at boot time.  Thus we need to be careful that we must
// continue to reap processes that may not be direct children of this
// process.  If we don't, they will get re-parented up to the real init
// upon the death of this processes, but I think we lose resource
// information from when the starter calls getrusage on this process.

// To fix these problems, instead of running the job as pid 1, we run
// this simple init like process instead, which turns around and forks
// and execs the job proper.  It registers signal handlers, so that the
// starter can softkill and send other signals to it.  These signals are generally intended for the job, so they are forwarded to the job itself.  That way
// if the job catches SIGQUIT, it can itself perform a graceful shutdown.
//
// If the job itself exits with a signal, we need a way to communicate that back
// up to the starter.  This is done via a file, which is written by this
// process after the job exits.  The starter parses this file to get the
// real exit status and whether the job exitted via a signal.

// The starter also uses this program as the init process of docker containers,
// if DOCKER_USE_CONDOR_INIT is true.  It is mounted into images that may have
// no libraries at all, so it is linked statically, and uses only the C library.
// The environment variable _CONDOR_INIT_OOM_FILENAME selects this mode, in which:
//
//  - Whenever the kernel's OOM killer has killed a process in the container, the
//    number of processes killed so far is written to that file.  This doesn't
//    depend on the container runtime to tell docker about it.
//  - The job's executable is looked up in the PATH, as docker would.
//  - The exit code says how the job ended the way a shell (and docker's own init
//    process) would: 128 plus the signal number, 127 if the executable was not
//    found, and 126 if it could not be executed.

static const char *OOM_FILENAME_ENV = "_CONDOR_INIT_OOM_FILENAME";
static const char *MEMORY_EVENTS = "/sys/fs/cgroup/memory.events";

pid_t child_pid = -1;

// If we receive a signal from the outside world, it was probably intended for our
// child.  Pass it down to the child.
void signal_handler(int signo) {
	if (child_pid > 0) {
		kill(child_pid, signo);
	}
}

void write_status(const char *message, int status) {
	const char *filename = getenv("_CONDOR_PID_NS_INIT_STATUS_FILENAME");
	if (filename) {
		FILE *f = fopen(filename, "w");
		if (f) {
			fprintf(f, "%s: %d\n", message, status);
			fclose(f);
		}
	} 
}

// Only here to interrupt ppoll().
void child_handler(int signo) { (void)signo; }

// Write down the number of OOM kills, if it has changed.
void report_oom_kills(const char *filename) {
	static long reported = 0;
	long kills = 0;

	FILE *f = fopen(MEMORY_EVENTS, "r");
	if (!f) {
		return;
	}
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "oom_kill %ld", &kills) == 1) {
			break;
		}
	}
	fclose(f);

	if (kills > reported) {
		f = fopen(filename, "w");
		if (f) {
			fprintf(f, "OOMKills: %ld\n", kills);
			if (fclose(f) == 0) {
				reported = kills;
			}
		}
	}
}

// Wait for the child, and report OOM kills as they happen.  SIGCHLD must be
// blocked, and not be in wait_mask.
int wait_and_report(const char *oom_filename, const sigset_t *wait_mask) {
	struct pollfd pfd;
	pfd.fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	pfd.events = POLLIN;
	if (pfd.fd >= 0 && inotify_add_watch(pfd.fd, MEMORY_EVENTS, IN_MODIFY) < 0) {
		// Most likely cgroup v1, which has no such file.
		close(pfd.fd);
		pfd.fd = -1; // ppoll() ignores it
	}

	while (true) {
		int status = 0;
		pid_t pid;
		while ((pid = waitpid(-1, &status, WNOHANG)) > 0 && pid != child_pid) {}

		// Look after the child is known to have exited, to not miss its own end.
		report_oom_kills(oom_filename);
		if (pid == child_pid) {
			return status;
		}

		if (ppoll(&pfd, 1, NULL, wait_mask) > 0) {
			char buf[4096];
			while (read(pfd.fd, buf, sizeof(buf)) > 0) {}
		}
	}
}

int main(int argc, char **argv, char **envp) {
	
	struct sigaction sa;
	sa.sa_handler = signal_handler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;

	// Remove the status file, if it exists
	const char *status_filename = getenv("_CONDOR_PID_NS_INIT_STATUS_FILENAME");
	if (status_filename) {
		unlink(status_filename);
	}

	const char *oom_filename = getenv(OOM_FILENAME_ENV);
	sigset_t old_mask;
	if (oom_filename) {
		if (argc < 2) {
			fprintf(stderr, "%s: no command to run\n", argv[0]);
			exit(127);
		}
		unlink(oom_filename);

		sigset_t child_mask;
		sigemptyset(&child_mask);
		sigaddset(&child_mask, SIGCHLD);
		sigprocmask(SIG_BLOCK, &child_mask, &old_mask);
		sa.sa_handler = child_handler;
		sigaction(SIGCHLD, &sa, 0);
		sa.sa_handler = signal_handler;
	}
	
	// Install the signal handlers, so if we're running as pid 1 they will
	// get delivered.

	sigaction(SIGHUP, &sa, 0);
	sigaction(SIGINT, &sa, 0);
	sigaction(SIGQUIT, &sa, 0);
	sigaction(SIGILL, &sa, 0);
	sigaction(SIGABRT, &sa, 0);
	sigaction(SIGTERM, &sa, 0);
	sigaction(SIGSEGV, &sa, 0);
	sigaction(SIGPIPE, &sa, 0);
	sigaction(SIGUSR1, &sa, 0);
	sigaction(SIGUSR2, &sa, 0);

	
	child_pid = fork();

	if (child_pid == -1) {
		/// fork failed
		// Write nothing to log file, starter knows this means something failed
		// with this tool itself.  There's nothing wrong with the job.
		exit(-1);
	}

	if (child_pid == 0) {
		// in the child
		int i = 0;
		for (i = 0; i < argc - 1; i++) {
			argv[i] = argv[i + 1];
		}
		argv[i] = 0;
		argc--;

		if (oom_filename) {
			sigprocmask(SIG_SETMASK, &old_mask, NULL);
			unsetenv(OOM_FILENAME_ENV);
			execvp(argv[0], argv);
			int exec_errno = errno;
			fprintf(stderr, "Cannot execute %s: %s\n", argv[0], strerror(exec_errno));
			_exit(exec_errno == ENOENT ? 127 : 126);
		}
		execve(argv[0], argv, envp);

		// We're in trouble if we get here... exec failed
		// maybe bad path, maybe bad interpreter...
		// Must let starter and shadow know that something is wrong with this
		// job, not the machine.
		write_status("ExecFailed", errno);
		exit(0);
	}

	if (child_pid > 0) {
		// in the parent, just wait to see what happens...
		int status;
		int result;

		if (oom_filename) {
			status = wait_and_report(oom_filename, &old_mask);
			exit(WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status));
		}

retry:
		result = wait(&status);
		if (((result == -1) && (errno == EINTR)) || (result != child_pid)) {
			goto retry; // Signal must have been handled
		}

		// Child has exited.  First see if we failed to exec
		struct stat buf;
		const char *filename = getenv("_CONDOR_PID_NS_INIT_STATUS_FILENAME");
		if (filename) {
			result = stat(filename, &buf);
			if (result != 0) {
				write_status("Exited", status);
			}
		}
		exit(WEXITSTATUS(status));
	}
}
