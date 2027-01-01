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
#include "condor_config.h"
#include "condor_debug.h"
#include "stl_string_utils.h"
#include "compat_classad_util.h"
#include "mount_volumes.h"
#include "safe_open.h"
#if !defined(WIN32)
#include "safe_id_range_list.h"
#include "safe_is_path_trusted.h"
#endif

#include <memory>
#include <vector>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

namespace htcondor {

VolumeSpec
ParseVolumeSpec(std::string_view value)
{
	VolumeSpec spec;
	size_t first = value.find(':');
	if (first == std::string_view::npos) {
		spec.source = value;
		return spec;
	}
	spec.source = value.substr(0, first);
	spec.has_target = true;
	size_t second = value.find(':', first + 1);
	if (second == std::string_view::npos) {
		spec.target = value.substr(first + 1);
	} else {
		spec.target = value.substr(first + 1, second - (first + 1));
		spec.options = value.substr(second + 1);
	}
	return spec;
}

// SLOT. and JOB. are aliases of MY. (the slot ad) and TARGET. (the job
// ad), as in START_VANILLA_UNIVERSE.  MY. and TARGET. are listed too, so
// that any spelling of them comes out in upper case.
static const NOCASE_STRING_MAP &
VolumeScopeAliases()
{
	static const NOCASE_STRING_MAP aliases = {
		{ "SLOT", "MY" }, { "MY", "MY" }, { "JOB", "TARGET" }, { "TARGET", "TARGET" },
	};
	return aliases;
}

// The expression text, parsed as param_eval_string() parses it, with the
// scope aliases rewritten.  Null if text is not a valid expression.
static classad::ExprTree *
ParseVolumeExpr(const std::string &text)
{
	classad::ClassAdParser parser;
	classad::ExprTree *tree = parser.ParseExpression(text);
	if (tree) {
		RewriteAttrRefs(tree, VolumeScopeAliases());
	}
	return tree;
}

// A copy of the slot ad holding the expression text as attribute
// _condor_volume, for evaluation against the job ad, as
// param_eval_string() does.  False if text is not a valid expression.
static bool
VolumeExprAd(const std::string &text, ClassAd *slot_ad, ClassAd &ad)
{
	if (slot_ad) {
		ad = *slot_ad;
	}
	classad::ExprTree *tree = ParseVolumeExpr(text);
	return tree && ad.Insert("_condor_volume", tree);
}

bool
EvalVolumeParam(const std::string &param_name, ClassAd *slot_ad,
	ClassAd *job_ad, std::string &value)
{
	std::string raw;
	if ( ! param(raw, param_name.c_str())) {
		return false;
	}
	ClassAd ad;
	std::string evaluated;
	if (VolumeExprAd(raw, slot_ad, ad) && EvalString("_condor_volume", &ad, job_ad, evaluated)) {
		value = evaluated;
	} else {
		value = raw;
	}
	return true;
}

bool
EvalVolumeMountIf(const std::string &volume_param, ClassAd *slot_ad,
	ClassAd *job_ad)
{
	std::string mount_if = volume_param + "_MOUNT_IF";
	std::string raw;
	if ( ! param(raw, mount_if.c_str())) {
		return true;
	}
	ClassAd ad;
	bool result = false;
	if ( ! VolumeExprAd(raw, slot_ad, ad) || ! EvalBool("_condor_volume", &ad, job_ad, result)) {
		return false;
	}
	return result;
}

// Whether tree can read the job ad.  Only MY. references (SLOT. once
// rewritten) count as the slot ad's, and a MY. attribute counts as the
// job ad's if its definition does.  Everything else counts as the job
// ad's: an unscoped or TARGET. reference, a reference in any other scope
// (including nested and absolute ones), and a call to eval().
static bool
ReadsJobAd(const classad::ExprTree *tree, const ClassAd &slot_ad, int depth)
{
	if ( ! tree) {
		return false;
	}
	if (depth > 20) {
		return true;
	}
	std::unique_ptr<classad::ExprTree> copy(tree->Copy());
	RewriteAttrRefs(copy.get(), VolumeScopeAliases());
	std::string text;
	ExprTreeToString(copy.get(), text);

	// eval() reads the attributes a string names.  Any "eval(" counts,
	// even in a string literal.
	std::string lower = text;
	lower_case(lower);
	if (lower.find("eval(") != std::string::npos) {
		return true;
	}

	// Unscoped references go in both sets.
	classad::References my_refs, job_refs;
	GetAttrRefsOfScopesOrUnscoped(copy.get(), my_refs, "MY", job_refs, "TARGET");
	if ( ! job_refs.empty()) {
		return true;
	}
	classad::References attrs, scopes;
	if (IsValidClassAdExpression(text.c_str(), &attrs, &scopes) == ExpressionKind::None) {
		return true;
	}
	for (const auto &scope: scopes) {
		if (strcasecmp(scope.c_str(), "MY") != 0) {
			return true;
		}
	}
	for (const auto &attr: my_refs) {
		if (ReadsJobAd(slot_ad.Lookup(attr), slot_ad, depth + 1)) {
			return true;
		}
	}
	return false;
}

bool
VolumeParamReadsJobAd(const std::string &param_name, const ClassAd &slot_ad)
{
	std::string raw;
	if ( ! param(raw, param_name.c_str())) {
		return false;
	}
	std::unique_ptr<classad::ExprTree> tree(ParseVolumeExpr(raw));
	if ( ! tree) {
		return false;
	}
	return ReadsJobAd(tree.get(), slot_ad, 0);
}

static void
split_components(std::string_view path, std::vector<std::string_view> &comps)
{
	comps.clear();
	size_t at = 1; // past the leading '/'
	while (at <= path.size()) {
		size_t slash = path.find('/', at);
		if (slash == std::string_view::npos) {
			slash = path.size();
		}
		comps.push_back(path.substr(at, slash - at));
		at = slash + 1;
	}
}

bool
CheckVolumePath(std::string_view path, std::string &err)
{
	if (path.empty() || path[0] != '/') {
		formatstr(err, "'%.*s' is not an absolute path", (int)path.size(), path.data());
		return false;
	}
	if (path.size() > PATH_MAX) {
		formatstr(err, "path is longer than %d bytes", (int)PATH_MAX);
		return false;
	}
	if (path.find('\0') != std::string_view::npos) {
		err = "path contains a NUL byte";
		return false;
	}
	if (path == "/") {
		return true;
	}
	std::vector<std::string_view> comps;
	split_components(path, comps);
	for (const auto &comp: comps) {
		if (comp.empty() || comp == "." || comp == "..") {
			formatstr(err, "'%.*s' has an empty, '.' or '..' component",
				(int)path.size(), path.data());
			return false;
		}
	}
	return true;
}

bool
VolumePathWithin(std::string_view path, std::string_view base)
{
	if (base == "/") {
		return true;
	}
	if (path == "/") {
		return false;
	}
	std::vector<std::string_view> path_comps, base_comps;
	split_components(path, path_comps);
	split_components(base, base_comps);
	if (base_comps.size() > path_comps.size()) {
		return false;
	}
	for (size_t i = 0; i < base_comps.size(); ++i) {
		if (base_comps[i] != path_comps[i]) {
			return false;
		}
	}
	return true;
}

// Sets err for a failed safe_open*_dir_below(): what is the base or the
// component of path that failed.
static void
DirBelowError(const std::string &path, size_t bad, const std::string &what_base,
	int open_errno, std::string &err)
{
	std::string what = what_base;
	if (bad > 0 && bad != (size_t)-1) {
		size_t end = path.find('/', bad);
		what = path.substr(0, end);
	}
	switch (open_errno) {
	case ELOOP:
		formatstr(err, "%s is a symbolic link", what.c_str());
		break;
	case ENOTDIR:
		formatstr(err, "%s is not a directory", what.c_str());
		break;
	default:
		formatstr(err, "cannot open %s: %s", what.c_str(), strerror(open_errno));
		break;
	}
}

int
OpenVolumeDirBelow(const std::string &base, const std::string &path,
	std::string &err)
{
	if ( ! CheckVolumePath(base, err) || ! CheckVolumePath(path, err)) {
		return -1;
	}
	if ( ! VolumePathWithin(path, base)) {
		formatstr(err, "%s is not below %s", path.c_str(), base.c_str());
		return -1;
	}

	size_t bad = 0;
	int fd = safe_open_dir_below(base.c_str(), path.c_str(), 0, &bad);
	if (fd < 0) {
		DirBelowError(path, bad, base, errno, err);
	}
	return fd;
}

int
OpenVolumeDirBelow(int base_fd, const std::string &base, const std::string &path,
	std::string &err)
{
	if ( ! CheckVolumePath(base, err) || ! CheckVolumePath(path, err)) {
		return -1;
	}
	if ( ! VolumePathWithin(path, base)) {
		formatstr(err, "%s is not below %s", path.c_str(), base.c_str());
		return -1;
	}

	// The part of path below base.
	std::string rel;
	if (path.size() > base.size()) {
		rel = path.substr(base == "/" ? 1 : base.size() + 1);
	}
	size_t bad = (size_t)-1;
	int fd = safe_openat_dir_below(base_fd, rel.c_str(), 0, &bad);
	if (fd < 0) {
		size_t at = bad == (size_t)-1 ? 0 : path.size() - rel.size() + bad;
		DirBelowError(path, at, base, errno, err);
	}
	return fd;
}

#if !defined(WIN32)
int
OpenVolumeBaseTrusted(const std::string &base, uid_t trusted_uid,
	gid_t trusted_gid, std::string &err)
{
	if ( ! CheckVolumePath(base, err)) {
		return -1;
	}

	// The base itself may be a symbolic link, which the trust check
	// follows too.
	int fd = open(base.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) {
		formatstr(err, "cannot open %s: %s", base.c_str(), strerror(errno));
		return -1;
	}

	safe_id_range_list uids, gids;
	safe_init_id_range_list(&uids);
	safe_init_id_range_list(&gids);
	safe_add_id_to_list(&uids, trusted_uid);
	safe_add_id_to_list(&gids, 0);
	safe_add_id_to_list(&gids, trusted_gid);
	int trust = safe_is_path_trusted(base.c_str(), &uids, &gids);
	int trust_errno = errno;
	safe_destroy_id_range_list(&uids);
	safe_destroy_id_range_list(&gids);

	switch (trust) {
	case SAFE_PATH_TRUSTED:
	case SAFE_PATH_TRUSTED_CONFIDENTIAL:
		break;
	case SAFE_PATH_TRUSTED_STICKY_DIR:
		formatstr(err, "%s is a sticky directory that other users can write", base.c_str());
		close(fd);
		return -1;
	case SAFE_PATH_UNTRUSTED:
		formatstr(err, "%s, or a directory above it, can be written by a user "
			"other than root and uid %d", base.c_str(), (int)trusted_uid);
		close(fd);
		return -1;
	default:
		formatstr(err, "cannot check %s: %s", base.c_str(), strerror(trust_errno));
		close(fd);
		return -1;
	}

	// Only trusted users can change the path now, so if it still names
	// the directory opened above, the descriptor is the trusted one.
	struct stat fd_st, path_st;
	if (fstat(fd, &fd_st) != 0 || stat(base.c_str(), &path_st) != 0 ||
		fd_st.st_dev != path_st.st_dev || fd_st.st_ino != path_st.st_ino) {
		formatstr(err, "%s changed while it was checked", base.c_str());
		close(fd);
		return -1;
	}
	return fd;
}
#endif

VolumeResolution
ResolveVolume(const std::string &prefix, const std::string &name,
	ClassAd *slot_ad, ClassAd *job_ad, ResolvedVolume &vol, std::string &err)
{
	std::string param_name = prefix + "_VOLUME_DIR_" + name;
	std::string base_param = param_name + "_BASE";
	vol = ResolvedVolume();
	vol.name = name;

	std::string value;
	if ( ! EvalVolumeParam(param_name, slot_ad, job_ad, value)) {
		formatstr(err, "%s is not defined", param_name.c_str());
		return VolumeResolution::Undefined;
	}
	if ( ! EvalVolumeMountIf(param_name, slot_ad, job_ad)) {
		return VolumeResolution::Skip;
	}

	ClassAd empty_ad;
	const ClassAd &slot = slot_ad ? *slot_ad : empty_ad;
	std::string base;
	bool has_base = EvalVolumeParam(base_param, slot_ad, job_ad, base);
	if ( ! has_base && VolumeParamReadsJobAd(param_name, slot)) {
		formatstr(err, "%s refers to the job ad, so %s must be set",
			param_name.c_str(), base_param.c_str());
		return VolumeResolution::Refused;
	}
	if (has_base && VolumeParamReadsJobAd(base_param, slot)) {
		formatstr(err, "%s must not refer to the job ad", base_param.c_str());
		return VolumeResolution::Refused;
	}

	VolumeSpec spec = ParseVolumeSpec(value);
	vol.source = spec.source;
	vol.target = spec.target;
	vol.options = spec.options;

	std::string why;
	if ( ! CheckVolumePath(vol.source, why)) {
		formatstr(err, "source: %s", why.c_str());
		return VolumeResolution::Refused;
	}
	if (has_base) {
		// Allow a trailing slash on the base.
		while (base.size() > 1 && base.back() == '/') {
			base.pop_back();
		}
		if ( ! CheckVolumePath(base, why)) {
			formatstr(err, "%s: %s", base_param.c_str(), why.c_str());
			return VolumeResolution::Refused;
		}
		if ( ! VolumePathWithin(vol.source, base)) {
			formatstr(err, "source %s is not below %s %s", vol.source.c_str(),
				base_param.c_str(), base.c_str());
			return VolumeResolution::Refused;
		}
		vol.base = base;
	} else {
		vol.base = vol.source;
	}
	return VolumeResolution::Mount;
}

} // namespace htcondor
