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


#include "condor_common.h"
#include "condor_classad.h"
#include "condor_debug.h"
#include "condor_config.h"
#include "basename.h"
#include "directory.h"
#include "condor_attributes.h"
#include "setenv.h"
#include "vm_univ_utils.h"

// Removes leading/tailing single(') or double(") quote
std::string 
delete_quotation_marks(const char *value)
{
	std::string fixedvalue;

	if( !value || (value[0] == '\0')) {
		return fixedvalue;
	}

	char *tmpvalue = strdup(value);
	char *ptr = tmpvalue;

	// Delete leading ones
	while( ( *ptr == '\"') || (*ptr == '\'' ) ) {
		*ptr = ' ';
		ptr++;
	}

	ptr = tmpvalue + strlen(tmpvalue) - 1;
	// Delete tailing ones
	while( ( ptr > tmpvalue ) && 
			( ( *ptr == '\"') || (*ptr == '\'' ) )) {
		*ptr = ' ';
		ptr--;
	}
		   
	fixedvalue = tmpvalue;
	trim(fixedvalue);
	free(tmpvalue);
	return fixedvalue;
}

// Create the list of all files in the given directory
void 
find_all_files_in_dir(const char *dirpath, std::vector<std::string> &file_list, bool use_fullname)
{
	Directory dir(dirpath);

	file_list.clear();

	const char *f = NULL;

	dir.Rewind();
	while( (f=dir.Next()) ) {

		if( dir.IsDirectory() ) {
			continue;
		}

		if( use_fullname ) {
			file_list.emplace_back(dir.GetFullPath());
		}else {
			file_list.emplace_back(f);
		}
	}
	return;
}

// This checks if filename is in the given file_list.
// If use_base is true, we will compare two files with basenames. 
bool
filelist_contains_file(const char *filename, const std::vector<std::string> &file_list, bool use_base)
{
	if( !filename ) {
		return false;
	}

	if( !use_base ) {
		return contains(file_list, filename);
	}

	const char* file_basename = condor_basename(filename);
	for (const auto& tmp_file : file_list) {
		if( strcmp(file_basename,
		           condor_basename(tmp_file.c_str())) == MATCH ) {
			return true;
		}
	}
	return false;
}

void
parse_param_string(const char *line, std::string &name, std::string &value, bool del_quotes)
{
	std::string one_line;
	size_t pos=0;

	name = "";
	value = "";

	if( !line || (line[0] == '\0') ) {
		return;
	}

	one_line = line;
	chomp(one_line);
	pos = one_line.find('=');
	if( pos == 0 || pos == std::string::npos ) {
		return;
	}

	name = one_line.substr(0, pos);
	if( pos == (one_line.length() - 1) ) {
		value = "";
	}else {
		value = one_line.substr( pos+1 );
	}

	trim(name);
	trim(value);

	if( del_quotes ) {
		value = delete_quotation_marks(value.c_str());
	}
	return;
}

bool 
create_name_for_VM(ClassAd *ad, std::string& vmname)
{
	if( !ad ) {
		return false;
	}

	int cluster_id = 0;
	if( ad->LookupInteger(ATTR_CLUSTER_ID, cluster_id) != 1 ) {
		dprintf(D_ALWAYS, "%s cannot be found in job classAd\n", 
				ATTR_CLUSTER_ID); 
		return false;
	}

	int proc_id = 0;
	if( ad->LookupInteger(ATTR_PROC_ID, proc_id) != 1 ) {
		dprintf(D_ALWAYS, "%s cannot be found in job classAd\n", 
				ATTR_PROC_ID); 
		return false;
	}

	std::string stringattr;
	if( ad->LookupString(ATTR_USER, stringattr) != 1 ) {
		dprintf(D_ALWAYS, "%s cannot be found in job classAd\n", 
				ATTR_USER); 
		return false;
	}

	// replace '@' with '_'
	size_t pos = std::string::npos;
	while( (pos = stringattr.find("@") ) != std::string::npos ) {
		stringattr[pos] = '_';
	}

	formatstr( vmname, "%s_%d.%d", stringattr.c_str(), cluster_id, proc_id );
	return true;
}

bool
vm_gahp_insert_classad_line(ClassAd &ad, const std::string &line)
{
	return ad.Insert(line);
}

void
vm_gahp_classad_lines(const ClassAd &job_ad, const ClassAd &starter_attrs,
	bool send_all, std::vector<std::string> &lines)
{
	// With send_all false, the job attributes the VM GAHP uses.
	static const char * const prefixes[] = {
		"JobVM", "VMPARAM", ATTR_CLUSTER_ID, ATTR_PROC_ID, ATTR_USER,
		ATTR_ORIG_JOB_IWD, ATTR_JOB_ARGUMENTS1, ATTR_JOB_ARGUMENTS2,
		ATTR_TRANSFER_INTERMEDIATE_FILES, ATTR_TRANSFER_INPUT_FILES,
	};

	lines.clear();
	std::string line;
	for (const auto &[name, expr]: job_ad) {
		if (starter_attrs.Lookup(name) || strncasecmp(name.c_str(), "VM_VOLUME_", 10) == 0) {
			continue;
		}
		bool wanted = send_all;
		for (size_t i = 0; ! wanted && i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) {
			wanted = strncasecmp(name.c_str(), prefixes[i], strlen(prefixes[i])) == 0;
		}
		if ( ! wanted) {
			continue;
		}
		formatstr(line, "%s = %s", name.c_str(), ExprTreeToString(expr));
		lines.push_back(line);
	}
	for (const auto &[name, expr]: starter_attrs) {
		formatstr(line, "%s = %s", name.c_str(), ExprTreeToString(expr));
		lines.push_back(line);
	}
}

static bool
parse_virtiofs_id(const char *text, unsigned long &id)
{
	if ( ! text || ! isdigit((unsigned char)text[0])) {
		return false;
	}
	char *end = nullptr;
	errno = 0;
	unsigned long long value = strtoull(text, &end, 10);
	if (errno != 0 || *end != '\0' || value > 4294967294ULL) {
		return false;
	}
	id = (unsigned long)value;
	return true;
}

static bool
virtiofs_arg_value(const char *arg, const char *prefix, const char *&value)
{
	size_t n = strlen(prefix);
	if (strncmp(arg, prefix, n) == 0) {
		value = arg + n;
		return true;
	}
	return false;
}

void
add_virtiofs_translation(std::vector<std::string> &args, const char *opt,
	unsigned long n, unsigned long h)
{
	const unsigned long long last = 4294967295ULL;
	std::string hs = std::to_string(h);
	if (n > 0) {
		args.emplace_back(opt);
		args.emplace_back("squash-guest:0:" + hs + ":" + std::to_string(n));
	}
	args.emplace_back(opt);
	args.emplace_back("map:" + std::to_string(n) + ":" + hs + ":1");
	if ((unsigned long long)n + 1 < last) {
		args.emplace_back(opt);
		args.emplace_back("squash-guest:" + std::to_string(n + 1) + ":" + hs + ":" +
			std::to_string(last - ((unsigned long long)n + 1)));
	}
}

int
parse_virtiofs_launcher_args(int argc, const char *const argv[],
	VirtiofsLauncherArgs &args, std::string &err)
{
	args = VirtiofsLauncherArgs();
	bool have_uid = false, have_gid = false, have_guest_gid = false;
	bool have_trusted_uid = false, have_trusted_gid = false;

	int i = 1;
	for (; i < argc; ++i) {
		const char *arg = argv[i];
		const char *val = nullptr;
		bool ok = true;
		if (strcmp(arg, "--") == 0) {
			++i;
			break;
		} else if (virtiofs_arg_value(arg, "--uid=", val)) {
			ok = have_uid = parse_virtiofs_id(val, args.uid);
		} else if (virtiofs_arg_value(arg, "--gid=", val)) {
			ok = have_gid = parse_virtiofs_id(val, args.gid);
		} else if (virtiofs_arg_value(arg, "--trusted-uid=", val)) {
			ok = have_trusted_uid = parse_virtiofs_id(val, args.trusted_uid);
		} else if (virtiofs_arg_value(arg, "--trusted-gid=", val)) {
			ok = have_trusted_gid = parse_virtiofs_id(val, args.trusted_gid);
		} else if (virtiofs_arg_value(arg, "--guest-uid=", val)) {
			ok = args.have_guest = parse_virtiofs_id(val, args.guest_uid);
		} else if (virtiofs_arg_value(arg, "--guest-gid=", val)) {
			ok = have_guest_gid = parse_virtiofs_id(val, args.guest_gid);
		} else if (virtiofs_arg_value(arg, "--base=", val)) {
			args.base = val;
		} else if (virtiofs_arg_value(arg, "--virtiofsd=", val)) {
			args.virtiofsd = val;
		} else {
			ok = false;
		}
		if ( ! ok) {
			formatstr(err, "bad argument %s", arg);
			return 2;
		}
	}
	if ( ! have_uid || ! have_gid || args.base.empty() || args.virtiofsd.empty() ||
		(have_guest_gid && ! args.have_guest) || have_trusted_uid != have_trusted_gid) {
		err = "missing or inconsistent arguments";
		return 2;
	}
	if (args.uid == 0 || args.gid == 0) {
		formatstr(err, "refusing to run virtiofsd as uid %lu gid %lu", args.uid, args.gid);
		return 1;
	}
	if (args.virtiofsd[0] != '/') {
		err = "--virtiofsd must be an absolute path";
		return 1;
	}
	args.have_trusted = have_trusted_uid;
	if (args.have_trusted && (args.trusted_uid == args.uid || args.trusted_gid == args.gid)) {
		err = "the trusted uid and gid must not be the job's";
		return 1;
	}
	if ( ! have_guest_gid) {
		args.guest_gid = args.guest_uid;
	}

	// The arguments libvirt gives virtiofsd, with --shared-dir set aside.
	args.virtiofsd_args.push_back(args.virtiofsd);
	for (; i < argc; ++i) {
		const char *arg = argv[i];
		const char *val = nullptr;
		if (strcmp(arg, "--shared-dir") == 0 || virtiofs_arg_value(arg, "--shared-dir=", val)) {
			if ( ! val) {
				if (i + 1 >= argc) {
					err = "--shared-dir has no value";
					return 2;
				}
				val = argv[++i];
			}
			if ( ! args.shared_dir.empty()) {
				err = "--shared-dir given more than once";
				return 1;
			}
			args.shared_dir = val;
			args.shared_dir_at = args.virtiofsd_args.size();
			args.virtiofsd_args.emplace_back();
		} else if (strcmp(arg, "--sandbox") == 0 || virtiofs_arg_value(arg, "--sandbox=", val)) {
			if ( ! val) {
				if (i + 1 >= argc) {
					err = "--sandbox has no value";
					return 2;
				}
				val = argv[++i];
			}
			if (strcmp(val, "namespace") != 0) {
				formatstr(err, "refusing virtiofsd sandbox %s", val);
				return 1;
			}
			args.virtiofsd_args.emplace_back("--sandbox=namespace");
		} else if (strncmp(arg, "-o", 2) == 0) {
			formatstr(err, "refusing virtiofsd argument %s", arg);
			return 1;
		} else {
			args.virtiofsd_args.emplace_back(arg);
		}
	}
	args.query = args.virtiofsd_args.size() == 2 && args.virtiofsd_args[1] == "--print-capabilities";
	if (args.shared_dir.empty() && ! args.query) {
		err = "no --shared-dir";
		return 1;
	}
	if (args.have_guest && ! args.query) {
		add_virtiofs_translation(args.virtiofsd_args, "--translate-uid", args.guest_uid, args.uid);
		add_virtiofs_translation(args.virtiofsd_args, "--translate-gid", args.guest_gid, args.gid);
	}
	return 0;
}
