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


// TEST: vm_gahp_classad_lines(), the lines the starter sends the VM GAHP,
// read back with vm_gahp_insert_classad_line(), as the VM GAHP reads them

#include "condor_common.h"
#include "condor_debug.h"
#include "function_test_driver.h"
#include "unit_test_utils.h"
#include "emit.h"
#include "vm_univ_utils.h"

#include <algorithm>
#include <string>
#include <vector>

// Feeds the lines, in order, to the VM GAHP's vm_gahp_insert_classad_line().
static std::string
gahp_value(const std::vector<std::string> &lines, const char *attr, size_t &count)
{
	ClassAd ad;
	count = 0;
	for (const auto &line: lines) {
		if ( ! vm_gahp_insert_classad_line(ad, line)) {
			return "(bad line: " + line + ")";
		}
		std::string name = line.substr(0, line.find(' '));
		if (strcasecmp(name.c_str(), attr) == 0) {
			++count;
		}
	}
	std::string value;
	ad.LookupString(attr, value);
	return value;
}

static bool test_starter_attr_takes_precedence(bool send_all) {
	emit_test(send_all ? "The starter's VM_WORKING_DIR takes precedence over the job ad's (send all)"
		: "The starter's VM_WORKING_DIR takes precedence over the job ad's (send some)");
	ClassAd job, starter;
	job.Assign("VM_WORKING_DIR", "/from/job");
	job.Assign("vm_working_dir_other", "x");
	job.Assign("JobVMType", "kvm");
	job.Assign("Owner", "smith");
	starter.Assign("VM_WORKING_DIR", "/from/starter");
	emit_input_header();
	emit_param("job ad", "VM_WORKING_DIR = \"/from/job\", JobVMType, Owner");
	emit_param("starter attributes", "VM_WORKING_DIR = \"/from/starter\"");
	emit_param("send_all", "%s", send_all ? "true" : "false");
	emit_output_expected_header();
	std::string expected = std::string("/from/starter once, JobVMType=kvm, Owner ") + (send_all ? "sent" : "not sent");
	emit_retval("%s", expected.c_str());

	std::vector<std::string> lines;
	vm_gahp_classad_lines(job, starter, send_all, lines);
	size_t n = 0, n_owner = 0, n_type = 0;
	std::string value = gahp_value(lines, "VM_WORKING_DIR", n);
	std::string type = gahp_value(lines, "JobVMType", n_type);
	gahp_value(lines, "Owner", n_owner);
	std::string actual = value + (n == 1 ? " once" : " " + std::to_string(n) + " times") +
		", JobVMType=" + type + ", Owner " + (n_owner ? "sent" : "not sent");
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}

static bool test_send_all() { return test_starter_attr_takes_precedence(true); }
static bool test_send_some() { return test_starter_attr_takes_precedence(false); }

static bool test_no_job_vm_volume_attrs() {
	emit_test("Job attributes that begin with VM_VOLUME_ are not sent (send all)");
	ClassAd job, starter;
	job.Assign("VM_VOLUME_0_PLUGIN_MOUNTPOINT", "/from/job");
	job.Assign("vm_volume_1_source", "/from/job");
	job.Assign("VM_VOLUMES", "kept");
	job.Assign("JobVMType", "kvm");
	starter.Assign("VM_VOLUME_COUNT", 0);
	emit_input_header();
	emit_param("job ad", "VM_VOLUME_0_PLUGIN_MOUNTPOINT, vm_volume_1_source, VM_VOLUMES, JobVMType");
	emit_param("starter attributes", "VM_VOLUME_COUNT = 0");
	emit_param("send_all", "true");
	emit_output_expected_header();
	const char *expected = "JobVMType = \"kvm\"|VM_VOLUMES = \"kept\"|VM_VOLUME_COUNT = 0|";
	emit_retval("%s", expected);

	std::vector<std::string> lines;
	vm_gahp_classad_lines(job, starter, true, lines);
	std::sort(lines.begin(), lines.end() - 1);
	std::string actual;
	for (const auto &line: lines) {
		actual += line + "|";
	}
	emit_output_actual_header();
	emit_retval("%s", actual.c_str());
	if (actual != expected) { FAIL; }
	PASS;
}

bool FTEST_vm_gahp_classad_lines() {
	emit_function("vm_gahp_classad_lines(job_ad, starter_attrs, send_all, lines)");
	emit_comment("The job ad and the starter's own attributes, as sent to the VM GAHP.");

	FunctionDriver driver;
	driver.register_function(test_send_all);
	driver.register_function(test_send_some);
	driver.register_function(test_no_job_vm_volume_attrs);
	return driver.do_all_functions();
}
