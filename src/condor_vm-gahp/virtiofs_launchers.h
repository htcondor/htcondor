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

#ifndef VIRTIOFS_LAUNCHERS_H
#define VIRTIOFS_LAUNCHERS_H

#include "condor_classad.h"

#include <string>

struct VirtiofsLauncherConfig {
	std::string launcher;       // VM_VIRTIOFS_LAUNCHER
	std::string virtiofsd;      // VM_VIRTIOFSD
	std::string workdir;        // the VM's working directory
	std::string fallback_root = "/run/condor-vm";
	uid_t job_uid = 0;
	gid_t job_gid = 0;
	uid_t condor_uid = 0;
	gid_t condor_gid = 0;
};

// Whether this VM GAHP can export directories to vm_type guests over
// virtiofs: vm_type is kvm, VM_ENABLE_VOLUMES is true, the VM GAHP can
// switch to the job's user, VM_VIRTIOFSD and VM_VIRTIOFS_LAUNCHER are
// executable, a process without privileges can create user namespaces,
// and libvirt is 11.0.0 or later.  If not, says why in why.
bool VirtiofsAvailable(const std::string &vm_type, std::string &why);

// For the directories the starter exports to a kvm guest over virtiofs
// (VM_VOLUME_COUNT and VM_VOLUME_<i>_TAG, _SOURCE, _BASE and _READONLY
// in job_ad), writes the wrapper scripts libvirt runs in place of
// virtiofsd, each running the launcher as the job's user on one volume,
// and appends to ad_lines the attributes that tell the XML helper script
// about them:
//
//   VMPARAM_VM_Volume_<i>_Launcher  the wrapper for volume i
//   VMPARAM_VM_Volume_Idmap_UID     the uid and gid guest root maps to,
//   VMPARAM_VM_Volume_Idmap_GID     or "" if the job sets VMVolumeGuestUID
//
// The wrappers go in virtiofs/, a directory that belongs to root and
// that only root can write, made in the htcondor/ directory beside the
// working directory when no user other than root and the condor user
// can write it or any directory above it, and otherwise in a new
// directory below fallback_root, which must also belong to root and be
// writable only by root.  Must be called as root.  Appends
// nothing if there are no volumes.  Returns false with err set on any
// error, and sets refused if the job ad or a volume's directory is the
// cause: a bad VMVolumeGuestUID or VMVolumeGuestGID, a bad tag, source
// or base, a base that users other than root and the condor user can
// change (except the working directory, exported as itself),
// or a source the job's user cannot open below its base without a
// symbolic link.
bool PrepareVirtiofsLaunchers(const ClassAd &job_ad, const VirtiofsLauncherConfig &cfg,
	std::string &ad_lines, std::string &err, bool &refused);

#endif
