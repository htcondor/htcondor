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

// TEST: safe_open_dir_below() and safe_openat_dir_below()

#include "condor_common.h"
#include "function_test_driver.h"
#include "unit_test_utils.h"
#include "emit.h"
#include "safe_open.h"

#include <string>

#if !defined(WIN32)
//------------------------------------------------------------------------------------
static bool test_safe_open_dir_below() {
	emit_test("safe_open_dir_below() sets errno and the offset of the failing component");

	char tmpl[] = "/tmp/safe_open_dir_below_test.XXXXXX";
	char *top_c = mkdtemp(tmpl);
	if ( ! top_c) { FAIL; }
	std::string top = top_c;
	std::string base = top + "/base";
	bool setup = mkdir(base.c_str(), 0755) == 0 &&
		mkdir((base + "/a").c_str(), 0755) == 0 &&
		symlink("a", (base + "/link").c_str()) == 0 &&
		symlink("base", (top + "/linkbase").c_str()) == 0;
	int ffd = safe_create_fail_if_exists((base + "/file").c_str(), O_WRONLY, 0644);
	if (ffd >= 0) { close(ffd); }
	if ( ! setup || ffd < 0) { FAIL; }

	struct { std::string base, path; int flags; int expect_errno; std::string expect_comp; } cases[] = {
		{ base, base + "/a", 0, 0, "" },
		{ base, base + "/link/x", 0, ELOOP, "link" },
		{ base, base + "/a/../link", 0, EINVAL, "" },
		{ base, base + "/file/x", 0, ENOTDIR, "file" },
		{ base, base + "/a/missing", 0, ENOENT, "missing" },
		{ base, top, 0, EINVAL, "" },
		{ base + "/", base + "/a", 0, EINVAL, "" },
		{ base, base + "/a", O_CREAT, EINVAL, "" },
		{ top, base + "/a", 0, 0, "" },
		{ base, base + "/link", 0, ELOOP, "link" },
		{ top + "/linkbase", top + "/linkbase/a", 0, 0, "" },
	};
	emit_input_header();
	emit_param("tree", "base/{a, link -> a, file}, linkbase -> base");
	emit_param("cases", "a, link/x, a/../link, file/x, a/missing, (above base), (base with '/'), O_CREAT, "
		"a (base two levels up), link (last component), linkbase/a (base is a symbolic link)");
	emit_output_expected_header();
	std::string expected = "ok ELOOP@link EINVAL ENOTDIR@file ENOENT@missing EINVAL EINVAL EINVAL ok "
		"ELOOP@link ok";
	emit_retval("%s", expected.c_str());

	std::string actual;
	for (const auto &c: cases) {
		size_t bad = 12345;
		errno = 0;
		int fd = safe_open_dir_below(c.base.c_str(), c.path.c_str(), c.flags, &bad);
		if ( ! actual.empty()) { actual += ' '; }
		if (fd >= 0) {
			// The descriptor must be the directory the path names.
			struct stat fd_st, path_st;
			bool same = fstat(fd, &fd_st) == 0 && stat(c.path.c_str(), &path_st) == 0 &&
				fd_st.st_dev == path_st.st_dev && fd_st.st_ino == path_st.st_ino;
			close(fd);
			actual += same ? "ok" : "wrong-dir";
			continue;
		}
		int e = errno;
		actual += e == ELOOP ? "ELOOP" : e == ENOTDIR ? "ENOTDIR" : e == ENOENT ? "ENOENT" :
			e == EINVAL ? "EINVAL" : std::to_string(e);
		if (bad != 0 && bad < c.path.size()) {
			size_t end = c.path.find('/', bad);
			actual += "@" + c.path.substr(bad, end == std::string::npos ? end : end - bad);
		}
	}
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());

	unlink((base + "/file").c_str());
	unlink((base + "/link").c_str());
	unlink((top + "/linkbase").c_str());
	rmdir((base + "/a").c_str());
	rmdir(base.c_str());
	rmdir(top.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}

//------------------------------------------------------------------------------------
static bool test_safe_openat_dir_below() {
	emit_test("safe_openat_dir_below() walks below an open directory without following links");

	char tmpl[] = "/tmp/safe_openat_dir_below_test.XXXXXX";
	char *top_c = mkdtemp(tmpl);
	if ( ! top_c) { FAIL; }
	std::string base = top_c;
	bool setup = mkdir((base + "/a").c_str(), 0755) == 0 &&
		mkdir((base + "/a/b").c_str(), 0755) == 0 &&
		symlink("a", (base + "/link").c_str()) == 0;
	int ffd = safe_create_fail_if_exists((base + "/file").c_str(), O_WRONLY, 0644);
	if (ffd >= 0) { close(ffd); }
	int base_fd = open(base.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if ( ! setup || ffd < 0 || base_fd < 0) { FAIL; }

	struct { int fd; std::string rel; std::string expect_path; } cases[] = {
		{ base_fd, "a/b", base + "/a/b" },
		{ base_fd, "", base },
		{ base_fd, "link/b", "" },
		{ base_fd, "link", "" },
		{ base_fd, "file", "" },
		{ base_fd, "a/missing", "" },
		{ base_fd, "/a", "" },
		{ base_fd, "a/", "" },
		{ base_fd, "a/../a", "" },
		{ base_fd, "./a", "" },
		{ -1, "a", "" },
	};
	emit_input_header();
	emit_param("tree", "base/{a/b, link -> a, file}");
	emit_param("cases", "a/b, \"\", link/b, link, file, a/missing, /a, a/, a/../a, ./a, (fd -1) a");
	emit_output_expected_header();
	std::string expected = "ok ok ELOOP@link ELOOP@link ENOTDIR@file ENOENT@missing EINVAL EINVAL "
		"EINVAL EINVAL EBADF";
	emit_retval("%s", expected.c_str());

	std::string actual;
	for (const auto &c: cases) {
		size_t bad = 12345;
		errno = 0;
		int fd = safe_openat_dir_below(c.fd, c.rel.c_str(), 0, &bad);
		if ( ! actual.empty()) { actual += ' '; }
		if (fd >= 0) {
			struct stat fd_st, path_st;
			bool same = fstat(fd, &fd_st) == 0 && stat(c.expect_path.c_str(), &path_st) == 0 &&
				fd_st.st_dev == path_st.st_dev && fd_st.st_ino == path_st.st_ino;
			close(fd);
			actual += same ? "ok" : "wrong-dir";
			continue;
		}
		int e = errno;
		actual += e == ELOOP ? "ELOOP" : e == ENOTDIR ? "ENOTDIR" : e == ENOENT ? "ENOENT" :
			e == EINVAL ? "EINVAL" : e == EBADF ? "EBADF" : std::to_string(e);
		if (bad != (size_t)-1 && bad < c.rel.size()) {
			size_t end = c.rel.find('/', bad);
			actual += "@" + c.rel.substr(bad, end == std::string::npos ? end : end - bad);
		}
	}
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());

	close(base_fd);
	unlink((base + "/file").c_str());
	unlink((base + "/link").c_str());
	rmdir((base + "/a/b").c_str());
	rmdir((base + "/a").c_str());
	rmdir(base.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}

#endif

//------------------------------------------------------------------------------------
bool FTEST_safe_open_dir_below() {
	emit_function("safe_open_dir_below(base, path, flags, bad_component_offset)");
	emit_comment("Opens a directory below a base without following symbolic links below the base.");

	FunctionDriver driver;
#if !defined(WIN32)
	driver.register_function(test_safe_open_dir_below);
	driver.register_function(test_safe_openat_dir_below);
#endif
	return driver.do_all_functions();
}
