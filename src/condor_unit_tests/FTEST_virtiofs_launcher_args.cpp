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


// TEST: parse_virtiofs_launcher_args() and add_virtiofs_translation()

#include "condor_common.h"
#include "condor_debug.h"
#include "function_test_driver.h"
#include "unit_test_utils.h"
#include "emit.h"
#include "vm_univ_utils.h"

#include <string>
#include <vector>

// rc, then the virtiofsd command line with the --shared-dir slot as
// "[DIR]", or "error" with rc != 0.
static std::string
run(std::vector<const char *> argv)
{
	argv.insert(argv.begin(), "condor_virtiofs_launcher");
	VirtiofsLauncherArgs args;
	std::string err;
	int rc = parse_virtiofs_launcher_args((int)argv.size(), argv.data(), args, err);
	std::string out = std::to_string(rc);
	if (rc != 0) {
		return out;
	}
	for (size_t i = 0; i < args.virtiofsd_args.size(); ++i) {
		out += ' ';
		out += (i == args.shared_dir_at && ! args.query) ? "[" + args.shared_dir + "]" : args.virtiofsd_args[i];
	}
	return out;
}

#define IDS "--uid=1000", "--gid=1001", "--base=/b", "--virtiofsd=/v"

static bool test_launcher_args() {
	emit_test("parse_virtiofs_launcher_args() rewrites libvirt's virtiofsd arguments and refuses others");
	struct { const char *what; std::vector<const char *> argv; const char *expected; } cases[] = {
		{ "shared dir, separate value", { IDS, "--", "--fd=3", "--shared-dir", "/b/x", "--uid-map=:0:1000:1:" },
			"0 /v --fd=3 [/b/x] --uid-map=:0:1000:1:" },
		{ "shared dir, = form, read-only", { IDS, "--", "--fd=3", "--shared-dir=/b/x", "--readonly" },
			"0 /v --fd=3 [/b/x] --readonly" },
		{ "capabilities query", { IDS, "--", "--print-capabilities" }, "0 /v --print-capabilities" },
		{ "sandbox namespace", { IDS, "--", "--fd=3", "--sandbox", "namespace", "--shared-dir=/b" },
			"0 /v --fd=3 --sandbox=namespace [/b]" },
		{ "guest uid 2000", { IDS, "--guest-uid=2000", "--", "--fd=3", "--shared-dir=/b" },
			"0 /v --fd=3 [/b] "
			"--translate-uid squash-guest:0:1000:2000 --translate-uid map:2000:1000:1 "
			"--translate-uid squash-guest:2001:1000:4294965294 "
			"--translate-gid squash-guest:0:1001:2000 --translate-gid map:2000:1001:1 "
			"--translate-gid squash-guest:2001:1001:4294965294" },
		{ "guest uid 0, gid 5", { IDS, "--guest-uid=0", "--guest-gid=5", "--", "--fd=3", "--shared-dir=/b" },
			"0 /v --fd=3 [/b] "
			"--translate-uid map:0:1000:1 --translate-uid squash-guest:1:1000:4294967294 "
			"--translate-gid squash-guest:0:1001:5 --translate-gid map:5:1001:1 "
			"--translate-gid squash-guest:6:1001:4294967289" },
		{ "trusted ids", { IDS, "--trusted-uid=99", "--trusted-gid=98", "--", "--fd=3", "--shared-dir=/b" },
			"0 /v --fd=3 [/b]" },
		{ "uid 0", { "--uid=0", "--gid=1001", "--base=/b", "--virtiofsd=/v", "--", "--shared-dir=/b" }, "1" },
		{ "gid 0", { "--uid=1000", "--gid=0", "--base=/b", "--virtiofsd=/v", "--", "--shared-dir=/b" }, "1" },
		{ "trusted uid is the job's", { IDS, "--trusted-uid=1000", "--trusted-gid=98", "--", "--shared-dir=/b" }, "1" },
		{ "sandbox none", { IDS, "--", "--fd=3", "--sandbox=none", "--shared-dir=/b" }, "1" },
		{ "-o option", { IDS, "--", "--fd=3", "-o", "allow_root", "--shared-dir=/b" }, "1" },
		{ "no shared dir", { IDS, "--", "--fd=3" }, "1" },
		{ "two shared dirs", { IDS, "--", "--shared-dir=/b", "--shared-dir=/b/x" }, "1" },
		{ "relative virtiofsd", { "--uid=1000", "--gid=1001", "--base=/b", "--virtiofsd=v", "--", "--shared-dir=/b" }, "1" },
		{ "missing gid", { "--uid=1000", "--base=/b", "--virtiofsd=/v", "--", "--shared-dir=/b" }, "2" },
		{ "guest gid alone", { IDS, "--guest-gid=5", "--", "--shared-dir=/b" }, "2" },
		{ "trusted uid alone", { IDS, "--trusted-uid=99", "--", "--shared-dir=/b" }, "2" },
		{ "uid not a number", { "--uid=10x", "--gid=1001", "--base=/b", "--virtiofsd=/v", "--", "--shared-dir=/b" }, "2" },
		{ "unknown option", { IDS, "--frob", "--", "--shared-dir=/b" }, "2" },
	};

	emit_input_header();
	emit_param("cases", "%d argument lists", (int)(sizeof(cases) / sizeof(cases[0])));
	emit_output_expected_header();
	emit_retval("each case's rc and virtiofsd command line as listed in the test");
	bool ok = true;
	std::string failures;
	for (const auto &c: cases) {
		std::string actual = run(c.argv);
		if (actual != c.expected) {
			ok = false;
			failures += std::string(c.what) + ": got '" + actual + "', expected '" + c.expected + "'; ";
		}
	}
	emit_output_actual_header();
	emit_retval("%s", ok ? "all as expected" : failures.c_str());
	if ( ! ok) { FAIL; }
	PASS;
}

bool FTEST_virtiofs_launcher_args() {
	emit_function("parse_virtiofs_launcher_args(argc, argv, args, err)");
	emit_comment("The arguments condor_virtiofs_launcher takes, and the virtiofsd command line it builds.");

	FunctionDriver driver;
	driver.register_function(test_launcher_args);
	return driver.do_all_functions();
}
