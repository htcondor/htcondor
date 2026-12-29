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

#include "condor_common.h"
#include "condor_classad.h"
#include "condor_attributes.h"
#include "condor_config.h"
#include "condor_debug.h"
#include "condor_uid.h"
#include "condor_vm_universe_types.h"
#include "stl_string_utils.h"
#include "safe_open.h"
#include "mount_volumes.h"
#include "virtiofs_launchers.h"

#include <libvirt/libvirt.h>
#include <libvirt/virterror.h>

#include <sched.h>
#include <sys/wait.h>

#include <algorithm>
#include <dirent.h>
#include <string>
#include <vector>

static std::string
shell_quote(const std::string &s)
{
	std::string quoted = "'";
	for (char c: s) {
		if (c == '\'') {
			quoted += "'\\''";
		} else {
			quoted += c;
		}
	}
	return quoted + "'";
}

static bool
valid_tag(const std::string &tag)
{
	if (tag.empty() || tag.size() > 36) {
		return false;
	}
	for (char c: tag) {
		if ( ! isalnum((unsigned char)c) && c != '_' && c != '-' && c != '.') {
			return false;
		}
	}
	return true;
}

// Whether path can go in a ClassAd string, an XML attribute and a
// whitespace-separated line as is.
static bool
plain_path(const std::string &path)
{
	if (path.empty() || path[0] != '/') {
		return false;
	}
	for (char c: path) {
		unsigned char u = (unsigned char)c;
		if (u <= 0x20 || u == 0x7f || c == '"' || c == '\\') {
			return false;
		}
	}
	return true;
}

// A uid or gid from the job ad, if it sets one.
static bool
lookup_id(const ClassAd &ad, const char *attr, bool &present, unsigned long &id, std::string &err)
{
	present = false;
	if ( ! ad.Lookup(attr)) {
		return true;
	}
	long long value = -1;
	if ( ! ad.LookupInteger(attr, value) || value < 0 || value > 4294967294LL) {
		formatstr(err, "%s is not a uid or gid", attr);
		return false;
	}
	present = true;
	id = (unsigned long)value;
	return true;
}

// Flags for opening a directory the VM GAHP made or checked.
static const int DIR_OPEN_FLAGS = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;

// Creates name below dir_fd (the directory dir_path), owned by root, with
// mode, and writes contents to it.  Fails if name exists.
static bool
write_file_at(int dir_fd, const std::string &dir_path, const std::string &name,
	const std::string &contents, mode_t mode, std::string &err)
{
	std::string path = dir_path + "/" + name;
	int fd = openat(dir_fd, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
	if (fd < 0) {
		formatstr(err, "cannot create %s: %s", path.c_str(), strerror(errno));
		return false;
	}
	bool ok = fchown(fd, 0, 0) == 0 && fchmod(fd, mode) == 0 &&
		full_write(fd, contents.data(), contents.size()) == (ssize_t)contents.size();
	if ( ! ok) {
		formatstr(err, "cannot write %s: %s", path.c_str(), strerror(errno));
	}
	if (close(fd) != 0 && ok) {
		formatstr(err, "cannot write %s: %s", path.c_str(), strerror(errno));
		ok = false;
	}
	return ok;
}

// Removes name below parent_fd (the directory parent_path) and everything
// in it.  It follows no symbolic link, stays on dev's file system, removes
// only what root owns, and goes at most 16 directories deep.  If name is
// a directory with an entry named last, that entry goes after the others.
static bool
remove_root_tree_at(int parent_fd, const std::string &parent_path, const std::string &name,
	dev_t dev, int depth, const char *last, std::string &err)
{
	std::string path = parent_path + "/" + name;
	struct stat st;
	if (fstatat(parent_fd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
		if (errno == ENOENT) {
			return true;
		}
		formatstr(err, "cannot remove %s: %s", path.c_str(), strerror(errno));
		return false;
	}
	if (st.st_dev != dev) {
		formatstr(err, "not removing %s: it is on another file system", path.c_str());
		return false;
	}
	if (st.st_uid != 0) {
		formatstr(err, "not removing %s: it belongs to uid %u, not root", path.c_str(),
			(unsigned)st.st_uid);
		return false;
	}
	if ( ! S_ISDIR(st.st_mode)) {
		if (unlinkat(parent_fd, name.c_str(), 0) != 0 && errno != ENOENT) {
			formatstr(err, "cannot remove %s: %s", path.c_str(), strerror(errno));
			return false;
		}
		return true;
	}
	if (depth >= 16) {
		formatstr(err, "not removing %s: it is too deep", path.c_str());
		return false;
	}

	int fd = openat(parent_fd, name.c_str(), DIR_OPEN_FLAGS);
	struct stat fst;
	if (fd >= 0 && (fstat(fd, &fst) != 0 || fst.st_dev != st.st_dev || fst.st_ino != st.st_ino)) {
		close(fd);
		formatstr(err, "not removing %s: it changed while it was removed", path.c_str());
		return false;
	}
	DIR *dir = fd >= 0 ? fdopendir(fd) : nullptr;
	if ( ! dir) {
		formatstr(err, "cannot remove %s: %s", path.c_str(), strerror(errno));
		if (fd >= 0) {
			close(fd);
		}
		return false;
	}
	std::vector<std::string> names;
	struct dirent *ent;
	while ((ent = readdir(dir)) != nullptr) {
		if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
			names.emplace_back(ent->d_name);
		}
	}
	if (last) {
		std::stable_partition(names.begin(), names.end(),
			[last](const std::string &n) { return n != last; });
	}
	bool ok = true;
	for (const auto &entry: names) {
		if ( ! remove_root_tree_at(dirfd(dir), path, entry, dev, depth + 1, nullptr, err)) {
			ok = false;
			break;
		}
	}
	closedir(dir);
	if (ok && unlinkat(parent_fd, name.c_str(), AT_REMOVEDIR) != 0 && errno != ENOENT) {
		formatstr(err, "cannot remove %s: %s", path.c_str(), strerror(errno));
		ok = false;
	}
	return ok;
}

static bool
remove_root_tree_at(int parent_fd, const std::string &parent_path, const std::string &name,
	std::string &err, const char *last = nullptr)
{
	struct stat st;
	if (fstat(parent_fd, &st) != 0) {
		formatstr(err, "cannot stat %s: %s", parent_path.c_str(), strerror(errno));
		return false;
	}
	return remove_root_tree_at(parent_fd, parent_path, name, st.st_dev, 0, last, err);
}

enum class RootDir {
	Keep,      // use the directory if it exists
	Replace,   // remove the directory and what is in it if it exists
	Exclusive, // fail with EEXIST if it exists
};

// Makes the directory name below parent_fd (the directory parent_path),
// owned by root, with mode, and opens it.  It must belong to root and be
// writable by no one else, whether it existed or not.  Returns the
// descriptor, with close-on-exec set, or -1 with err set and errno
// EEXIST if how is Exclusive and name exists.
static int
make_root_dir_at(int parent_fd, const std::string &parent_path, const std::string &name,
	mode_t mode, RootDir how, std::string &err)
{
	std::string path = parent_path + "/" + name;
	if (how == RootDir::Replace && ! remove_root_tree_at(parent_fd, parent_path, name, err)) {
		return -1;
	}
	bool created = mkdirat(parent_fd, name.c_str(), mode) == 0;
	if ( ! created && (errno != EEXIST || how != RootDir::Keep)) {
		int saved = errno;
		formatstr(err, "cannot create %s: %s", path.c_str(), strerror(errno));
		errno = saved;
		return -1;
	}
	int fd = openat(parent_fd, name.c_str(), DIR_OPEN_FLAGS);
	if (fd < 0) {
		formatstr(err, "cannot open %s: %s", path.c_str(), strerror(errno));
		return -1;
	}
	if (created && (fchown(fd, 0, 0) != 0 || fchmod(fd, mode) != 0)) {
		formatstr(err, "cannot set the owner and mode of %s: %s", path.c_str(), strerror(errno));
		close(fd);
		return -1;
	}
	struct stat st;
	if (fstat(fd, &st) != 0) {
		formatstr(err, "cannot stat %s: %s", path.c_str(), strerror(errno));
		close(fd);
		return -1;
	}
	if (st.st_uid != 0 || (st.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
		formatstr(err, "%s must belong to root and be writable only by root "
			"(it is uid %u, mode %03o)", path.c_str(), (unsigned)st.st_uid,
			(unsigned)(st.st_mode & 07777));
		close(fd);
		return -1;
	}
	return fd;
}

// Opens dir, a directory that only root and the condor user can change,
// along with every directory above it.  dir itself must not be a
// symbolic link.  Returns the descriptor or -1 with err set.
static int
open_trusted_parent(const VirtiofsLauncherConfig &cfg, const std::string &dir, std::string &err)
{
	int fd = htcondor::OpenVolumeBaseTrusted(dir, cfg.condor_uid, cfg.condor_gid, err);
	if (fd < 0) {
		return -1;
	}
	struct stat lst, fst;
	if (lstat(dir.c_str(), &lst) != 0 || fstat(fd, &fst) != 0 ||
		lst.st_dev != fst.st_dev || lst.st_ino != fst.st_ino) {
		formatstr(err, "%s is a symbolic link or changed while it was checked", dir.c_str());
		close(fd);
		return -1;
	}
	return fd;
}

// Removes the directories below root_fd (the directory root) left by VMs
// whose working directories are gone.  One without a record yet may
// belong to a VM starting right now, so it stays.  The record goes last,
// so a directory that cannot be removed is tried again next time.
static void
sweep_fallback_root(int root_fd, const std::string &root)
{
	int list_fd = fcntl(root_fd, F_DUPFD_CLOEXEC, 0);
	DIR *dir = list_fd >= 0 ? fdopendir(list_fd) : nullptr;
	if ( ! dir) {
		if (list_fd >= 0) {
			close(list_fd);
		}
		return;
	}
	std::vector<std::string> stale;
	struct dirent *ent;
	while ((ent = readdir(dir)) != nullptr) {
		std::string name = ent->d_name;
		if (name.size() <= 3 || name.compare(0, 3, "vm.") != 0) {
			continue;
		}
		int vm_fd = openat(root_fd, name.c_str(), DIR_OPEN_FLAGS);
		if (vm_fd < 0) {
			continue;
		}
		int fd = openat(vm_fd, "workdir", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		close(vm_fd);
		if (fd < 0) {
			continue;
		}
		char buf[4096];
		ssize_t n = full_read(fd, buf, sizeof(buf) - 1);
		close(fd);
		if (n <= 0) {
			continue;
		}
		std::string workdir(buf, (size_t)n);
		while ( ! workdir.empty() && workdir.back() == '\n') {
			workdir.pop_back();
		}
		struct stat st;
		if (workdir.empty() || stat(workdir.c_str(), &st) == 0 ||
			(errno != ENOENT && errno != ENOTDIR)) {
			continue;
		}
		stale.push_back(name);
	}
	closedir(dir);
	for (const auto &name: stale) {
		std::string err;
		if ( ! remove_root_tree_at(root_fd, root, name, err, "workdir")) {
			dprintf(D_ERROR, "%s\n", err.c_str());
		}
	}
}

// A new directory below cfg.fallback_root for this VM's files, with a
// record of the VM's working directory.  The fallback root and the new
// directory must belong to root and be writable only by root, and only
// root and the condor user may change the directories above them.
static int
make_fallback_dir(const VirtiofsLauncherConfig &cfg, std::string &dir, std::string &err)
{
	const std::string &root = cfg.fallback_root;
	size_t slash = root.find_last_of('/');
	if (slash == std::string::npos || slash + 1 >= root.size()) {
		formatstr(err, "%s is not an absolute path to a directory", root.c_str());
		return -1;
	}
	std::string parent = slash == 0 ? "/" : root.substr(0, slash);
	int parent_fd = open_trusted_parent(cfg, parent, err);
	if (parent_fd < 0) {
		return -1;
	}
	int root_fd = make_root_dir_at(parent_fd, parent == "/" ? "" : parent,
		root.substr(slash + 1), 0711, RootDir::Keep, err);
	close(parent_fd);
	if (root_fd < 0) {
		return -1;
	}
	sweep_fallback_root(root_fd, root);

	int fd = -1;
	for (int attempt = 0; fd < 0 && attempt < 100; ++attempt) {
		std::string name;
		formatstr(name, "vm.%d.%lld.%d", (int)getpid(), (long long)time(nullptr), attempt);
		fd = make_root_dir_at(root_fd, root, name, 0700, RootDir::Exclusive, err);
		if (fd >= 0) {
			dir = root + "/" + name;
		} else if (errno != EEXIST) {
			break;
		}
	}
	close(root_fd);
	if (fd < 0) {
		return -1;
	}
	if ( ! write_file_at(fd, dir, "workdir", cfg.workdir + "\n", 0600, err)) {
		close(fd);
		return -1;
	}
	return fd;
}

// Opens the directory for this VM's files: htcondor/ beside the working
// directory if only root and the condor user can change it and the
// directories above it, otherwise a new one below cfg.fallback_root.
// Returns the descriptor, with close-on-exec set, or -1 with err set.
static int
private_dir(const VirtiofsLauncherConfig &cfg, std::string &dir, std::string &err)
{
	const std::string suffix = "/scratch";
	std::string workdir = cfg.workdir;
	if (workdir.size() > suffix.size() &&
		workdir.compare(workdir.size() - suffix.size(), suffix.size(), suffix) == 0) {
		std::string candidate = workdir.substr(0, workdir.size() - suffix.size()) + "/htcondor";
		std::string why;
		int fd = open_trusted_parent(cfg, candidate, why);
		if (fd >= 0) {
			dir = candidate;
			return fd;
		}
		dprintf(D_FULLDEBUG, "Not using %s for the virtiofs wrappers: %s\n",
			candidate.c_str(), why.c_str());
	}
	return make_fallback_dir(cfg, dir, err);
}

// The value of a sysctl under /proc/sys, or "" if it cannot be read.
static std::string
read_sysctl(const char *name)
{
	std::string path = "/proc/sys/";
	for (const char *p = name; *p; ++p) {
		path += (*p == '.') ? '/' : *p;
	}
	int fd = safe_open_no_create(path.c_str(), O_RDONLY);
	if (fd < 0) {
		return "";
	}
	char buf[64];
	ssize_t n = full_read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0) {
		return "";
	}
	std::string value(buf, (size_t)n);
	trim(value);
	return value;
}

// Whether a process without privileges can create the namespaces that
// virtiofsd's --sandbox=namespace creates.  A child switches to uid and
// gid, then creates a user namespace and, inside it, mount, PID and
// network namespaces; it runs no other program.  On failure, sets why,
// naming the sysctl that prevents it if one does.
static bool
unprivileged_namespaces_work(uid_t uid, gid_t gid, std::string &why)
{
	int fds[2];
	if (pipe(fds) != 0) {
		formatstr(why, "cannot test user namespaces: pipe: %s", strerror(errno));
		return false;
	}
	pid_t pid = fork();
	if (pid < 0) {
		formatstr(why, "cannot test user namespaces: fork: %s", strerror(errno));
		close(fds[0]);
		close(fds[1]);
		return false;
	}
	if (pid == 0) {
		// Only system calls from here on.
		close(fds[0]);
		int result[2] = { 0, 0 };
		if (setgroups(1, &gid) != 0 || setresgid(gid, gid, gid) != 0 ||
			setresuid(uid, uid, uid) != 0) {
			result[0] = 1;
		} else if (unshare(CLONE_NEWUSER) != 0) {
			result[0] = 2;
		} else if (unshare(CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWNET) != 0) {
			result[0] = 3;
		}
		if (result[0] != 0) {
			result[1] = errno;
		}
		ssize_t ignored = write(fds[1], result, sizeof(result));
		(void)ignored;
		_exit(0);
	}
	close(fds[1]);
	int result[2] = { 0, 0 };
	ssize_t n = full_read(fds[0], result, sizeof(result));
	close(fds[0]);
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	if (n != (ssize_t)sizeof(result)) {
		why = "cannot test user namespaces: the test process failed";
		return false;
	}

	const char *step = nullptr;
	switch (result[0]) {
	case 0:
		return true;
	case 1:
		formatstr(why, "cannot test user namespaces: cannot switch to uid %u: %s",
			(unsigned)uid, strerror(result[1]));
		return false;
	case 2:
		step = "create a user namespace";
		break;
	default:
		step = "create mount, PID and network namespaces in a user namespace";
		break;
	}

	// Name the sysctl that is in the way, if one is.
	std::string sysctl;
	if (read_sysctl("user.max_user_namespaces") == "0") {
		sysctl = "user.max_user_namespaces is 0";
	} else if (read_sysctl("kernel.apparmor_restrict_unprivileged_userns") == "1") {
		sysctl = "kernel.apparmor_restrict_unprivileged_userns is 1";
	} else if (read_sysctl("kernel.unprivileged_userns_clone") == "0") {
		sysctl = "kernel.unprivileged_userns_clone is 0";
	}
	formatstr(why, "virtiofsd's namespace sandbox would fail: a process without "
		"privileges cannot %s (%s)", step, strerror(result[1]));
	if ( ! sysctl.empty()) {
		formatstr_cat(why, "; the sysctl %s", sysctl.c_str());
	} else {
		why += "; check the sysctls user.max_user_namespaces and "
			"kernel.apparmor_restrict_unprivileged_userns";
	}
	return false;
}

bool
VirtiofsAvailable(const std::string &vm_type, std::string &why)
{
	if (strcasecmp(vm_type.c_str(), CONDOR_VM_UNIVERSE_KVM) != 0) {
		why = "the VM type is not kvm";
		return false;
	}
	if ( ! param_boolean("VM_ENABLE_VOLUMES", true)) {
		why = "VM_ENABLE_VOLUMES is false";
		return false;
	}
	if ( ! can_switch_ids()) {
		why = "the VM GAHP cannot switch to the job's user";
		return false;
	}
	for (const char *knob: { "VM_VIRTIOFSD", "VM_VIRTIOFS_LAUNCHER" }) {
		std::string path;
		param(path, knob);
		if ( ! plain_path(path) || access(path.c_str(), X_OK) != 0) {
			formatstr(why, "%s (%s) is not an executable absolute path", knob, path.c_str());
			return false;
		}
	}

	// virtiofsd runs as the job's user with --sandbox=namespace.  Test
	// as the condor user, or nobody if that is root.
	uid_t test_uid = get_condor_uid();
	gid_t test_gid = get_condor_gid();
	if (test_uid == 0) {
		test_uid = 65534;
		test_gid = 65534;
	}
	{
		TemporaryPrivSentry sentry(PRIV_ROOT);
		if ( ! unprivileged_namespaces_work(test_uid, test_gid, why)) {
			dprintf(D_ALWAYS, "VM volumes are not available: %s\n", why.c_str());
			return false;
		}
	}

	// libvirt 11.0.0 added <readonly/> for virtiofs, the newest of the
	// <filesystem> elements the XML helper script uses.
	const unsigned long min_version = 11 * 1000000UL;
	unsigned long version = 0;
	TemporaryPrivSentry sentry(PRIV_ROOT);
	virConnectPtr conn = virConnectOpen("qemu:///session");
	if ( ! conn) {
		virErrorPtr verr = virGetLastError();
		formatstr(why, "cannot connect to libvirt: %s", verr ? verr->message : "no reason given");
		return false;
	}
	int rc = virConnectGetLibVersion(conn, &version);
	virConnectClose(conn);
	if (rc != 0 || version < min_version) {
		formatstr(why, "libvirt is version %lu.%lu.%lu; virtiofs needs %lu.0.0 or later",
			version / 1000000, (version / 1000) % 1000, version % 1000, min_version / 1000000);
		return false;
	}
	return true;
}

// Checks each volume and writes its wrapper in dir_fd (the directory dir).
static bool
prepare_volumes(const ClassAd &job_ad, const VirtiofsLauncherConfig &cfg, long long count,
	bool have_guest_uid, unsigned long guest_uid, unsigned long guest_gid,
	int dir_fd, const std::string &dir, std::string &ad_lines, std::string &err, bool &refused)
{
	std::string lines;
	for (long long i = 0; i < count; ++i) {
		std::string prefix, tag, source, base;
		formatstr(prefix, "VM_VOLUME_%lld_", i);
		job_ad.LookupString(prefix + "TAG", tag);
		job_ad.LookupString(prefix + "SOURCE", source);
		job_ad.LookupString(prefix + "BASE", base);
		if ( ! valid_tag(tag)) {
			formatstr(err, "volume %lld has tag '%s'", i, tag.c_str());
			refused = true;
			return false;
		}
		if ( ! plain_path(source) || ! plain_path(base)) {
			formatstr(err, "volume %s has a relative or unusual source or base", tag.c_str());
			refused = true;
			return false;
		}
		// The launcher makes these checks again when libvirt starts it.
		// The starter exports the working directory, which belongs to
		// the job's user, as the tag "scratch"; other bases must be
		// writable only by root and the condor user, and the job's user
		// opens the source from the checked base.
		std::string why;
		bool trusted_base = base != cfg.workdir || source != cfg.workdir;
		int base_fd = -1;
		if (trusted_base) {
			base_fd = htcondor::OpenVolumeBaseTrusted(base, cfg.condor_uid, cfg.condor_gid, why);
			if (base_fd < 0) {
				formatstr(err, "volume %s: %s", tag.c_str(), why.c_str());
				refused = true;
				return false;
			}
		}
		int fd;
		{
			TemporaryPrivSentry user_sentry(PRIV_USER);
			fd = trusted_base ? htcondor::OpenVolumeDirBelow(base_fd, base, source, why) :
				htcondor::OpenVolumeDirBelow(base, source, why);
		}
		if (base_fd >= 0) {
			close(base_fd);
		}
		if (fd < 0) {
			formatstr(err, "volume %s: as the job's user: %s", tag.c_str(), why.c_str());
			refused = true;
			return false;
		}
		close(fd);

		std::string script = "#!/bin/sh\nexec " + shell_quote(cfg.launcher);
		formatstr_cat(script, " --uid=%u --gid=%u", (unsigned)cfg.job_uid, (unsigned)cfg.job_gid);
		script += " --base=" + shell_quote(base) + " --virtiofsd=" + shell_quote(cfg.virtiofsd);
		if (trusted_base) {
			formatstr_cat(script, " --trusted-uid=%u --trusted-gid=%u",
				(unsigned)cfg.condor_uid, (unsigned)cfg.condor_gid);
		}
		if (have_guest_uid) {
			formatstr_cat(script, " --guest-uid=%lu --guest-gid=%lu", guest_uid, guest_gid);
		}
		script += " -- \"$@\"\n";

		std::string name;
		formatstr(name, "fs%lld.sh", i);
		if ( ! write_file_at(dir_fd, dir, name, script, 0700, err)) {
			return false;
		}
		std::string wrapper = dir + "/" + name;
		formatstr_cat(lines, "%s%lld%s = \"%s\"\n", VMPARAM_VM_VOLUME_PREFIX, i,
			VMPARAM_VM_VOLUME_LAUNCHER_SUFFIX, wrapper.c_str());
		dprintf(D_FULLDEBUG, "virtiofs %s: %s below %s, through %s\n", tag.c_str(),
			source.c_str(), base.c_str(), wrapper.c_str());
	}
	// Empty when the job chooses the guest user.
	std::string idmap_uid, idmap_gid;
	if ( ! have_guest_uid) {
		idmap_uid = std::to_string(cfg.job_uid);
		idmap_gid = std::to_string(cfg.job_gid);
	}
	formatstr_cat(lines, "%s = \"%s\"\n%s = \"%s\"\n", VMPARAM_VM_VOLUME_IDMAP_UID,
		idmap_uid.c_str(), VMPARAM_VM_VOLUME_IDMAP_GID, idmap_gid.c_str());
	ad_lines += lines;
	return true;
}

bool
PrepareVirtiofsLaunchers(const ClassAd &job_ad, const VirtiofsLauncherConfig &cfg,
	std::string &ad_lines, std::string &err, bool &refused)
{
	refused = false;
	long long count = 0;
	if (job_ad.Lookup("VM_VOLUME_COUNT") && ! job_ad.LookupInteger("VM_VOLUME_COUNT", count)) {
		err = "VM_VOLUME_COUNT is not an integer";
		return false;
	}
	if (count <= 0) {
		return true;
	}
	if (count > 1000) {
		err = "VM_VOLUME_COUNT is too large";
		return false;
	}

	if ( ! VirtiofsAvailable(CONDOR_VM_UNIVERSE_KVM, err)) {
		return false;
	}
	if (cfg.job_uid == 0 || cfg.job_gid == 0) {
		err = "the job's uid and gid are not known, or are root";
		return false;
	}
	if (cfg.condor_uid == cfg.job_uid || cfg.condor_gid == cfg.job_gid) {
		err = "the job runs as the condor user or group";
		return false;
	}
	if ( ! plain_path(cfg.launcher) || ! plain_path(cfg.virtiofsd)) {
		err = "VM_VIRTIOFS_LAUNCHER and VM_VIRTIOFSD must be absolute paths";
		return false;
	}
	if ( ! plain_path(cfg.workdir)) {
		formatstr(err, "the working directory '%s' is not an absolute path", cfg.workdir.c_str());
		return false;
	}

	// Optionally, one guest uid (and gid) reads and writes as the job's
	// user, and all others are squashed to it; otherwise guest root does.
	bool have_guest_uid = false, have_guest_gid = false;
	unsigned long guest_uid = 0, guest_gid = 0;
	if ( ! lookup_id(job_ad, ATTR_VM_VOLUME_GUEST_UID, have_guest_uid, guest_uid, err) ||
		! lookup_id(job_ad, ATTR_VM_VOLUME_GUEST_GID, have_guest_gid, guest_gid, err)) {
		refused = true;
		return false;
	}
	if (have_guest_gid && ! have_guest_uid) {
		err = ATTR_VM_VOLUME_GUEST_GID " is set without " ATTR_VM_VOLUME_GUEST_UID;
		refused = true;
		return false;
	}
	if (have_guest_uid && ! have_guest_gid) {
		guest_gid = guest_uid;
	}

	// The wrappers go in a directory that belongs to root and that only
	// root can write.
	std::string dir;
	int parent_fd = private_dir(cfg, dir, err);
	if (parent_fd < 0) {
		return false;
	}
	int dir_fd = make_root_dir_at(parent_fd, dir, "virtiofs", 0700, RootDir::Replace, err);
	close(parent_fd);
	if (dir_fd < 0) {
		return false;
	}
	dir += "/virtiofs";
	if ( ! plain_path(dir)) {
		formatstr(err, "%s is not a plain absolute path", dir.c_str());
		close(dir_fd);
		return false;
	}
	bool ok = prepare_volumes(job_ad, cfg, count, have_guest_uid, guest_uid, guest_gid,
		dir_fd, dir, ad_lines, err, refused);
	close(dir_fd);
	return ok;
}
