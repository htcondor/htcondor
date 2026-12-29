/***************************************************************
 *
 * Copyright (C) 1990-2007, Condor Team, Computer Sciences Department,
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


#ifndef VM_UNIV_UTILS_H
#define VM_UNIV_UTILS_H

#include "condor_common.h"
#include "condor_classad.h"

// Removes leading/tailing single(') or double(") quote
std::string delete_quotation_marks(const char *value);

// Create the list of all files in the directory 'dirpath'
void find_all_files_in_dir(const char *dirpath, std::vector<std::string> &file_list, bool use_fullname);

// Checks if filename is in the given file_list.
// If use_base is true, we will compare two files with basenames. 
bool filelist_contains_file(const char *filename, const std::vector<std::string> &file_list, bool use_base);

// Parse the string like "Name = Value" or "Name=Value"
void parse_param_string(const char *line, std::string &name, std::string &value, bool del_quotes);

// Create name for virtual machine
// name consists of user + cluster id + proc id
bool create_name_for_VM(ClassAd *ad, std::string& vmname);

// Adds one "name = value" line that the starter sent to the VM GAHP's
// copy of the job ad.  A later line replaces an earlier one of the same
// name.  Returns false if the line is not a valid attribute.
bool vm_gahp_insert_classad_line(ClassAd &ad, const std::string &line);

// The "name = value" lines the starter sends the VM GAHP for a job: the
// job ad's attributes (with send_all false, only those the VM GAHP uses),
// then starter_attrs.  A job attribute whose name starter_attrs also has
// is left out, so the VM GAHP gets the starter's value, and so is any job
// attribute whose name begins with VM_VOLUME_, which only the starter sets.
void vm_gahp_classad_lines(const ClassAd &job_ad, const ClassAd &starter_attrs,
	bool send_all, std::vector<std::string> &lines);

// The arguments of condor_virtiofs_launcher, which libvirt runs (through
// a wrapper the VM GAHP writes) in place of virtiofsd:
//
//   --uid=U --gid=G --base=DIR --virtiofsd=PATH
//   [--trusted-uid=C --trusted-gid=D] [--guest-uid=N [--guest-gid=M]]
//   -- <virtiofsd arguments from libvirt>
struct VirtiofsLauncherArgs {
	unsigned long uid = 0;
	unsigned long gid = 0;
	std::string base;
	std::string virtiofsd;
	bool have_trusted = false;
	unsigned long trusted_uid = 0;
	unsigned long trusted_gid = 0;
	bool have_guest = false;
	unsigned long guest_uid = 0;
	unsigned long guest_gid = 0;
	// The virtiofsd command line: virtiofsd itself, the arguments from
	// libvirt, and the --translate-uid/--translate-gid arguments for
	// guest_uid and guest_gid.  The entry at shared_dir_at is left empty
	// for the --shared-dir argument.
	std::vector<std::string> virtiofsd_args;
	std::string shared_dir;
	size_t shared_dir_at = 0;
	// libvirt's --print-capabilities query, with no directory.
	bool query = false;
};

// Parses the launcher's arguments (argv[0] is the program).  Returns 0 on
// success, 2 for a usage error, or 1 for arguments the launcher refuses
// (uid or gid 0, the trusted ids equal to the job's, a virtiofsd sandbox
// other than namespace, -o options, no --shared-dir), with err set.
int parse_virtiofs_launcher_args(int argc, const char *const argv[],
	VirtiofsLauncherArgs &args, std::string &err);

// Appends the virtiofsd arguments with which guest id n reads and writes
// as host id h, and every other guest id is squashed to h.  opt is
// --translate-uid or --translate-gid.
void add_virtiofs_translation(std::vector<std::string> &args, const char *opt,
	unsigned long n, unsigned long h);

#endif /* VM_UNIV_UTILS_H */
