/***************************************************************
 *
 * Copyright (C) 1990-2026, Condor Team, Computer Sciences Department,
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

// condor_virtiofs_launcher: runs virtiofsd for one virtiofs export of a
// VM universe job, as the job's user.  libvirt starts it, through a
// per-VM wrapper that the VM GAHP writes, as
//
//   condor_virtiofs_launcher --uid=U --gid=G --base=DIR --virtiofsd=PATH
//       [--trusted-uid=C --trusted-gid=D] [--guest-uid=N [--guest-gid=M]]
//       -- <virtiofsd arguments from libvirt>
//
// With --trusted-uid, it first opens DIR as root and checks that no user
// other than root and C (and no group other than root and D) can write
// it or any directory above it.  It then switches to U and G for good,
// opens the --shared-dir libvirt passes, which must be DIR or below it,
// from that descriptor (or from DIR without --trusted-uid) with no
// symbolic link below DIR, and runs virtiofsd on the opened directory.
// virtiofsd always runs as the job's user, never as root.
//
// With --guest-uid, guest user N reads and writes as U, and every other
// guest user is squashed to U; otherwise libvirt's <idmap> maps guest
// root to U.  --guest-gid (default: N) does the same for groups.

#include "condor_common.h"
#include "mount_volumes.h"
#include "vm_univ_utils.h"

#include <grp.h>
#include <pwd.h>

#include <string>
#include <vector>

static const char *Me = "condor_virtiofs_launcher";

int
main(int argc, char *argv[])
{
	VirtiofsLauncherArgs args;
	std::string err;
	int rc = parse_virtiofs_launcher_args(argc, argv, args, err);
	if (rc == 2) {
		fprintf(stderr, "%s: %s\nUsage: %s --uid=UID --gid=GID --base=DIR --virtiofsd=PATH "
			"[--trusted-uid=C --trusted-gid=D] [--guest-uid=N [--guest-gid=M]] "
			"-- VIRTIOFSD-ARGS...\n", Me, err.c_str(), Me);
		return 2;
	}
	if (rc != 0) {
		fprintf(stderr, "%s: %s\n", Me, err.c_str());
		return 1;
	}

	int base_fd = -1;
	if ( ! args.query && args.have_trusted) {
		base_fd = htcondor::OpenVolumeBaseTrusted(args.base, (uid_t)args.trusted_uid,
			(gid_t)args.trusted_gid, err);
		if (base_fd < 0) {
			fprintf(stderr, "%s: refusing to export %s: %s\n", Me, args.shared_dir.c_str(),
				err.c_str());
			return 1;
		}
	}

	// Become the job's user for good.
	struct passwd *pw = getpwuid((uid_t)args.uid);
	rc = pw ? initgroups(pw->pw_name, (gid_t)args.gid) : -1;
	if (rc != 0) {
		gid_t g = (gid_t)args.gid;
		rc = setgroups(1, &g);
	}
	if (rc != 0 || setresgid((gid_t)args.gid, (gid_t)args.gid, (gid_t)args.gid) != 0 ||
		setresuid((uid_t)args.uid, (uid_t)args.uid, (uid_t)args.uid) != 0) {
		fprintf(stderr, "%s: cannot switch to uid %lu gid %lu: %s\n", Me, args.uid, args.gid,
			strerror(errno));
		return 1;
	}
	if (getuid() != (uid_t)args.uid || geteuid() != (uid_t)args.uid ||
		getgid() != (gid_t)args.gid || getegid() != (gid_t)args.gid || setuid(0) == 0) {
		fprintf(stderr, "%s: uid switch did not take\n", Me);
		return 1;
	}

	// As the job's user, open the directory virtiofsd exports.
	if ( ! args.query) {
		int fd = base_fd >= 0 ?
			htcondor::OpenVolumeDirBelow(base_fd, args.base, args.shared_dir, err) :
			htcondor::OpenVolumeDirBelow(args.base, args.shared_dir, err);
		if (base_fd >= 0) {
			close(base_fd);
		}
		if (fd < 0) {
			fprintf(stderr, "%s: refusing to export %s: as uid %lu: %s\n", Me,
				args.shared_dir.c_str(), args.uid, err.c_str());
			return 1;
		}
		// virtiofsd 1.15 mounts over /proc before it opens the shared
		// directory, so hand it the directory as the working directory.
		if (fchdir(fd) != 0) {
			fprintf(stderr, "%s: fchdir: %s\n", Me, strerror(errno));
			return 1;
		}
		close(fd);
		args.virtiofsd_args[args.shared_dir_at] = "--shared-dir=.";
	}

	std::vector<char *> argv_out;
	for (auto &a: args.virtiofsd_args) {
		argv_out.push_back(a.data());
	}
	argv_out.push_back(nullptr);
	execv(args.virtiofsd.c_str(), argv_out.data());
	fprintf(stderr, "%s: cannot run %s: %s\n", Me, args.virtiofsd.c_str(), strerror(errno));
	return 1;
}
