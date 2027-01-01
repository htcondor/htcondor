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

// TEST: the <PREFIX>_VOLUME_DIR_<NAME> helpers in mount_volumes.h

#include "condor_common.h"
#include "condor_debug.h"
#include "condor_config.h"
#include "function_test_driver.h"
#include "unit_test_utils.h"
#include "emit.h"
#include "mount_volumes.h"
#include "safe_open.h"

#include <string>

using namespace htcondor;

static std::string
spec_str(const VolumeSpec &s)
{
	return s.source + "|" + s.target + "|" + s.options + "|" + (s.has_target ? "T" : "F");
}

//------------------------------------------------------------------------------------
static bool test_parse_volume_spec() {
	emit_test("ParseVolumeSpec() splits source[:target[:options]]");
	emit_input_header();
	emit_param("values", "/a, /a:b, /a:b:ro,rw, /a:");
	emit_output_expected_header();
	std::string expected = "/a|||F /a|b||T /a|b|ro,rw|T /a|||T";
	emit_retval("%s", expected.c_str());

	std::string actual = spec_str(ParseVolumeSpec("/a")) + " " + spec_str(ParseVolumeSpec("/a:b")) +
		" " + spec_str(ParseVolumeSpec("/a:b:ro,rw")) + " " + spec_str(ParseVolumeSpec("/a:"));
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}

//------------------------------------------------------------------------------------
static bool test_check_volume_path() {
	emit_test("CheckVolumePath() accepts absolute paths without empty, '.' or '..' components");
	emit_input_header();
	emit_param("paths", "/, /home, /home/smith, home, '', //home, /home/, /home/./x, /home/../etc, /home/.., (5000 bytes)");
	emit_output_expected_header();
	std::string expected = "TTTFFFFFFFF";
	emit_retval("%s", expected.c_str());

	std::string longpath = "/" + std::string(5000, 'x');
	const char *paths[] = { "/", "/home", "/home/smith", "home", "", "//home", "/home/",
		"/home/./x", "/home/../etc", "/home/.." };
	std::string actual, err;
	for (const char *p: paths) {
		actual += CheckVolumePath(p, err) ? 'T' : 'F';
	}
	actual += CheckVolumePath(longpath, err) ? 'T' : 'F';
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}

//------------------------------------------------------------------------------------
static bool test_volume_path_within() {
	emit_test("VolumePathWithin() compares component by component");
	emit_input_header();
	emit_param("pairs", "/home/smith in /home, /home in /home, /homework in /home, "
		"/home in /home/smith, /x in /, / in /home, /home/smithy in /home/smith");
	emit_output_expected_header();
	std::string expected = "TTFFTFF";
	emit_retval("%s", expected.c_str());

	std::string actual;
	actual += VolumePathWithin("/home/smith", "/home") ? 'T' : 'F';
	actual += VolumePathWithin("/home", "/home") ? 'T' : 'F';
	actual += VolumePathWithin("/homework", "/home") ? 'T' : 'F';
	actual += VolumePathWithin("/home", "/home/smith") ? 'T' : 'F';
	actual += VolumePathWithin("/x", "/") ? 'T' : 'F';
	actual += VolumePathWithin("/", "/home") ? 'T' : 'F';
	actual += VolumePathWithin("/home/smithy", "/home/smith") ? 'T' : 'F';
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}

//------------------------------------------------------------------------------------
static bool test_reads_job_ad() {
	emit_test("VolumeParamReadsJobAd() finds references that resolve in the job ad");
	ClassAd slot;
	slot.Assign("Machine", "ep.example");
	slot.AssignExpr("FromJob", "TARGET.Owner");
	param_insert("MVT_MY_FROMJOB", "strcat(\"/x/\", MY.FromJob)");
	param_insert("MVT_LITERAL", "/opt/software:software:ro");
	param_insert("MVT_OWNER", "strcat(\"/home/\", Owner)");
	param_insert("MVT_MACHINE", "strcat(\"/scratch/\", Machine)");
	param_insert("MVT_TARGET_MACHINE", "strcat(\"/scratch/\", TARGET.Machine)");
	param_insert("MVT_MY", "strcat(\"/scratch/\", MY.Machine)");
	param_insert("MVT_EVAL", "eval(\"strcat(\\\"/x/\\\", \\\"y\\\")\")");
	param_insert("MVT_STRING", "\"/data/shared\"");
	param_insert("MVT_SLOT", "strcat(\"/scratch/\", SLOT.Machine)");
	param_insert("MVT_JOB", "strcat(\"/home/\", JOB.Owner)");
	param_insert("MVT_LOWER_MY", "strcat(\"/scratch/\", my.Machine)");
	param_insert("MVT_LOWER_MY_FROMJOB", "strcat(\"/x/\", my.FromJob)");
	param_insert("MVT_SLOT_FROMJOB", "strcat(\"/x/\", SLOT.FromJob)");
	param_insert("MVT_OTHER_SCOPE", "strcat(\"/x/\", Other.Machine)");
	param_insert("MVT_ABSOLUTE", "strcat(\"/x/\", .Machine)");
	param_insert("MVT_NESTED", "strcat(\"/x/\", [a = TARGET.Owner].a)");
	emit_input_header();
	emit_param("slot ad", "Machine = \"ep.example\"; FromJob = TARGET.Owner");
	emit_param("values", "literal, Owner, Machine (unscoped, in the slot ad), TARGET.Machine, "
		"MY.Machine, eval(), string constant, (undefined), MY.FromJob, SLOT.Machine, JOB.Owner, "
		"my.Machine, my.FromJob, SLOT.FromJob, Other.Machine, .Machine, [a = TARGET.Owner].a");
	emit_output_expected_header();
	std::string expected = "FTTTFTFFTFTFTTTTT";
	emit_retval("%s", expected.c_str());

	std::string actual;
	for (const char *name: { "MVT_LITERAL", "MVT_OWNER", "MVT_MACHINE", "MVT_TARGET_MACHINE",
			"MVT_MY", "MVT_EVAL", "MVT_STRING", "MVT_NOT_DEFINED", "MVT_MY_FROMJOB",
			"MVT_SLOT", "MVT_JOB", "MVT_LOWER_MY", "MVT_LOWER_MY_FROMJOB", "MVT_SLOT_FROMJOB",
			"MVT_OTHER_SCOPE", "MVT_ABSOLUTE", "MVT_NESTED" }) {
		actual += VolumeParamReadsJobAd(name, slot) ? 'T' : 'F';
	}
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}

//------------------------------------------------------------------------------------
static const char *
res_str(VolumeResolution r)
{
	switch (r) {
	case VolumeResolution::Mount: return "Mount";
	case VolumeResolution::Skip: return "Skip";
	case VolumeResolution::Undefined: return "Undefined";
	case VolumeResolution::Refused: return "Refused";
	}
	return "?";
}

static std::string
resolve_str(const char *name, const char *owner, ResolvedVolume *out = nullptr)
{
	ClassAd slot, job;
	slot.Assign("Machine", "ep.example");
	job.Assign("Owner", owner);
	job.Assign("WantSoftware", false);
	ResolvedVolume vol;
	std::string err;
	VolumeResolution r = ResolveVolume("MVT", name, &slot, &job, vol, err);
	if (out) { *out = vol; }
	return res_str(r);
}

static bool test_resolve_volume() {
	emit_test("ResolveVolume() evaluates the knobs and applies the base checks");
	param_insert("MVT_VOLUME_DIR_NOBASE", "strcat(\"/home/\", Owner, \":home\")");
	param_insert("MVT_VOLUME_DIR_HOME", "strcat(\"/home/\", Owner, \":home\")");
	param_insert("MVT_VOLUME_DIR_HOME_BASE", "/home/");
	param_insert("MVT_VOLUME_DIR_SW", "/opt/software:software:ro");
	param_insert("MVT_VOLUME_DIR_SW_MOUNT_IF", "TARGET.WantSoftware =?= true");
	param_insert("MVT_VOLUME_DIR_SLOT", "strcat(\"/scratch/\", MY.Machine)");
	param_insert("MVT_VOLUME_DIR_SLOTU", "strcat(\"/scratch/\", Machine)");
	param_insert("MVT_VOLUME_DIR_WORK", "/homework");
	param_insert("MVT_VOLUME_DIR_WORK_BASE", "/home");
	param_insert("MVT_VOLUME_DIR_JOBBASE", "strcat(\"/home/\", Owner)");
	param_insert("MVT_VOLUME_DIR_JOBBASE_BASE", "strcat(\"/home/\", Owner)");
	param_insert("MVT_VOLUME_DIR_REL", "data:data");
	param_insert("MVT_VOLUME_DIR_SLOTA", "strcat(\"/scratch/\", SLOT.Machine)");
	param_insert("MVT_VOLUME_DIR_JOBA", "strcat(\"/home/\", JOB.Owner, \":home\")");
	param_insert("MVT_VOLUME_DIR_JOBA_BASE", "/home");
	param_insert("MVT_VOLUME_DIR_JOBA_MOUNT_IF", "JOB.Owner == \"smith\"");

	emit_input_header();
	emit_param("cases", "NOBASE/smith, HOME/smith, HOME/.., HOME/smith/../.., HOME/'', "
		"SW, SLOT (MY.Machine), SLOTU (unscoped Machine), WORK, JOBBASE, REL, UNDEF, "
		"SLOTA (SLOT.Machine), JOBA/smith and JOBA/jones (JOB.Owner, and in _MOUNT_IF)");
	emit_output_expected_header();
	std::string expected = "Refused Mount Refused Refused Refused Skip Mount Refused Refused Refused Refused Undefined "
		"Mount Mount Skip";
	emit_retval("%s", expected.c_str());

	ResolvedVolume home;
	std::string actual = resolve_str("NOBASE", "smith");
	actual += std::string(" ") + resolve_str("HOME", "smith", &home);
	actual += std::string(" ") + resolve_str("HOME", "..");
	actual += std::string(" ") + resolve_str("HOME", "smith/../..");
	actual += std::string(" ") + resolve_str("HOME", "");
	actual += std::string(" ") + resolve_str("SW", "smith");
	actual += std::string(" ") + resolve_str("SLOT", "smith");
	actual += std::string(" ") + resolve_str("SLOTU", "smith");
	actual += std::string(" ") + resolve_str("WORK", "smith");
	actual += std::string(" ") + resolve_str("JOBBASE", "smith");
	actual += std::string(" ") + resolve_str("REL", "smith");
	actual += std::string(" ") + resolve_str("UNDEF", "smith");
	ResolvedVolume slota, joba;
	actual += std::string(" ") + resolve_str("SLOTA", "smith", &slota);
	actual += std::string(" ") + resolve_str("JOBA", "smith", &joba);
	actual += std::string(" ") + resolve_str("JOBA", "jones");
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	emit_retval("HOME: source=%s target=%s base=%s", home.source.c_str(),
		home.target.c_str(), home.base.c_str());
	if (actual != expected) { FAIL; }
	emit_retval("SLOTA: source=%s; JOBA: source=%s target=%s", slota.source.c_str(),
		joba.source.c_str(), joba.target.c_str());
	if (home.source != "/home/smith" || home.target != "home" || home.base != "/home") { FAIL; }
	if (slota.source != "/scratch/ep.example") { FAIL; }
	if (joba.source != "/home/smith" || joba.target != "home") { FAIL; }
	PASS;
}

#if !defined(WIN32)
//------------------------------------------------------------------------------------
static bool test_open_volume_dir_below() {
	emit_test("OpenVolumeDirBelow() refuses symbolic links below the base and non-directories");

	char tmpl[] = "/tmp/mount_volumes_test.XXXXXX";
	char *top_c = mkdtemp(tmpl);
	if ( ! top_c) { FAIL; }
	std::string top = top_c;
	std::string base = top + "/base";
	bool setup = mkdir(base.c_str(), 0755) == 0 &&
		mkdir((base + "/a").c_str(), 0755) == 0 &&
		mkdir((base + "/a/b").c_str(), 0755) == 0 &&
		symlink("a", (base + "/link").c_str()) == 0 &&
		symlink("base", (top + "/linkbase").c_str()) == 0;
	int ffd = safe_create_fail_if_exists((base + "/file").c_str(), O_WRONLY, 0644);
	if (ffd >= 0) { close(ffd); }
	if ( ! setup || ffd < 0) { FAIL; }

	emit_input_header();
	emit_param("tree", "base/{a/b, link -> a, file}, linkbase -> base");
	emit_param("cases", "base/a/b, base, base/link/b, base/link, linkbase/a/b (base linkbase), "
		"base/file, base/missing, base/a/../a (not canonical), top (above base)");
	emit_output_expected_header();
	std::string expected = "TTFFTFFFF";
	emit_retval("%s", expected.c_str());

	struct { std::string base, path; } cases[] = {
		{ base, base + "/a/b" },
		{ base, base },
		{ base, base + "/link/b" },
		{ base, base + "/link" },
		{ top + "/linkbase", top + "/linkbase/a/b" },
		{ base, base + "/file" },
		{ base, base + "/missing" },
		{ base, base + "/a/../a" },
		{ base, top },
	};
	std::string actual, errs;
	for (const auto &c: cases) {
		std::string err;
		int fd = OpenVolumeDirBelow(c.base, c.path, err);
		actual += fd >= 0 ? 'T' : 'F';
		if (fd >= 0) {
			close(fd);
		} else {
			errs += err + "; ";
		}
	}
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	emit_retval("errors: %s", errs.c_str());

	unlink((base + "/file").c_str());
	unlink((base + "/link").c_str());
	unlink((top + "/linkbase").c_str());
	rmdir((base + "/a/b").c_str());
	rmdir((base + "/a").c_str());
	rmdir(base.c_str());
	rmdir(top.c_str());

	if (actual != expected) { FAIL; }
	if (errs.find("link is a symbolic link") == std::string::npos) { FAIL; }
	if (errs.find("file is not a directory") == std::string::npos) { FAIL; }
	PASS;
}

//------------------------------------------------------------------------------------
static bool test_base_trusted() {
	emit_test("OpenVolumeBaseTrusted() refuses bases others can write, and returns the base's descriptor");

	char tmpl[] = "/tmp/mount_volumes_test.XXXXXX";
	char *top_c = mkdtemp(tmpl);
	if ( ! top_c) { FAIL; }
	std::string top = top_c;
	if (chmod(top.c_str(), 0755) != 0 ||
		mkdir((top + "/open").c_str(), 0755) != 0 || chmod((top + "/open").c_str(), 0777) != 0 ||
		mkdir((top + "/open/sub").c_str(), 0755) != 0 ||
		mkdir((top + "/sticky").c_str(), 0755) != 0 || chmod((top + "/sticky").c_str(), 01777) != 0 ||
		mkdir((top + "/ok").c_str(), 0755) != 0 || mkdir((top + "/ok/a").c_str(), 0755) != 0 ||
		symlink("a", (top + "/ok/link").c_str()) != 0) {
		FAIL;
	}

	emit_input_header();
	emit_param("trusted", "root and this process's uid");
	emit_param("cases", "top (0755), top/open (0777), top/open/sub (0755 below 0777), top/sticky (1777); "
		"then from the descriptor of top/ok: a, link, (the base itself)");
	emit_output_expected_header();
	std::string expected = "TFFF ok ELOOP ok";
	emit_retval("%s", expected.c_str());

	std::string actual, errs, err;
	for (const char *d: { "", "/open", "/open/sub", "/sticky" }) {
		int fd = OpenVolumeBaseTrusted(top + d, getuid(), getgid(), err);
		bool same = false;
		if (fd >= 0) {
			struct stat fd_st, path_st;
			same = fstat(fd, &fd_st) == 0 && stat((top + d).c_str(), &path_st) == 0 &&
				fd_st.st_dev == path_st.st_dev && fd_st.st_ino == path_st.st_ino;
			close(fd);
		} else {
			errs += err + "; ";
		}
		actual += fd >= 0 ? (same ? 'T' : 'W') : 'F';
	}

	std::string ok = top + "/ok";
	int base_fd = OpenVolumeBaseTrusted(ok, getuid(), getgid(), err);
	if (base_fd < 0) { FAIL; }
	for (const char *p: { "/a", "/link", "" }) {
		int fd = OpenVolumeDirBelow(base_fd, ok, ok + p, err);
		if (fd >= 0) {
			struct stat fd_st, path_st;
			bool same = fstat(fd, &fd_st) == 0 && stat((ok + p).c_str(), &path_st) == 0 &&
				fd_st.st_dev == path_st.st_dev && fd_st.st_ino == path_st.st_ino;
			close(fd);
			actual += same ? " ok" : " wrong-dir";
		} else {
			actual += err.find("link is a symbolic link") != std::string::npos ? " ELOOP" : " F";
			errs += err + "; ";
		}
	}
	close(base_fd);
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	emit_retval("errors: %s", errs.c_str());

	unlink((ok + "/link").c_str());
	rmdir((ok + "/a").c_str());
	rmdir(ok.c_str());
	rmdir((top + "/open/sub").c_str());
	rmdir((top + "/open").c_str());
	rmdir((top + "/sticky").c_str());
	rmdir(top.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}
#endif

//------------------------------------------------------------------------------------
bool FTEST_mount_volumes() {
	emit_function("htcondor::ParseVolumeSpec / CheckVolumePath / VolumePathWithin / "
		"VolumeParamReadsJobAd / ResolveVolume / OpenVolumeDirBelow / OpenVolumeBaseTrusted");
	emit_comment("The <PREFIX>_VOLUME_DIR_<NAME> helpers shared by Docker and VM universe.");

	FunctionDriver driver;
	driver.register_function(test_parse_volume_spec);
	driver.register_function(test_check_volume_path);
	driver.register_function(test_volume_path_within);
	driver.register_function(test_reads_job_ad);
	driver.register_function(test_resolve_volume);
#if !defined(WIN32)
	driver.register_function(test_open_volume_dir_below);
	driver.register_function(test_base_trusted);
#endif
	return driver.do_all_functions();
}
