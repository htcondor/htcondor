#!/usr/bin/env pytest

#
# If a job's common input (transfer_common_input) and its ordinary input
# (transfer_input_files) put something at the same place in the sandbox, the
# job should run (not go on hold) and see what transfer_input_files sent.
# [HTCONDOR-4162]
#
# A collision may be explicit -- the same name at the top level of each list,
# e.g., "common/file1.txt" and "uncommon/file1.txt" -- or implicit -- one list
# names a directory with a trailing slash, which sends its contents, e.g.,
# "common/" (which contains "file1.txt") and "file1.txt".  We check each kind
# of collision for files and for directories, and implicit collisions in both
# directions.
#
# Each job's common input also includes a marker file which collides with
# nothing; if it's missing, the common files weren't mapped at all and the
# test would prove nothing.
#
# The hardlink and copy mappers handle collisions separately, so we test
# both of them.
#

import logging

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

from ornithology import (
    Condor,
    action,
    ClusterState,
    format_script,
    write_file,
)

import json
import sys


COMMON = "common\n"
UNCOMMON = "uncommon\n"
MARKER = "marker.txt"


#
# For each case: the files to create (relative to the job's initialdir) and
# their contents; the job's transfer_common_input and transfer_input_files;
# and the path in the sandbox at which they collide.
#
TEST_CASES = {
    "explicit_file": {
        "files": {
            "common/file1.txt":         COMMON,
            "uncommon/file1.txt":       UNCOMMON,
        },
        "transfer_common_input":        "common/file1.txt",
        "transfer_input_files":         "uncommon/file1.txt",
        "collision":                    "file1.txt",
    },
    "implicit_file_common": {
        "files": {
            "common/file1.txt":         COMMON,
            "file1.txt":                UNCOMMON,
        },
        "transfer_common_input":        "common/",
        "transfer_input_files":         "file1.txt",
        "collision":                    "file1.txt",
    },
    "implicit_file_uncommon": {
        "files": {
            "file1.txt":                COMMON,
            "uncommon/file1.txt":       UNCOMMON,
        },
        "transfer_common_input":        "file1.txt",
        "transfer_input_files":         "uncommon/",
        "collision":                    "file1.txt",
    },
    "explicit_dir": {
        "files": {
            "common/dir1/file1.txt":    COMMON,
            "uncommon/dir1/file1.txt":  UNCOMMON,
        },
        "transfer_common_input":        "common/dir1",
        "transfer_input_files":         "uncommon/dir1",
        "collision":                    "dir1/file1.txt",
    },
    "implicit_dir_common": {
        "files": {
            "common/dir1/file1.txt":    COMMON,
            "dir1/file1.txt":           UNCOMMON,
        },
        "transfer_common_input":        "common/",
        "transfer_input_files":         "dir1",
        "collision":                    "dir1/file1.txt",
    },
    "implicit_dir_uncommon": {
        "files": {
            "dir1/file1.txt":           COMMON,
            "uncommon/dir1/file1.txt":  UNCOMMON,
        },
        "transfer_common_input":        "dir1",
        "transfer_input_files":         "uncommon/",
        "collision":                    "dir1/file1.txt",
    },
}


MAPPERS = {
    "hardlink": {
        "FORBID_HARDLINK_MAPPING":      "FALSE",
        "STARTD_ENFORCE_DISK_LIMITS":   "FALSE",
    },
    "copy": {
        "FORBID_HARDLINK_MAPPING":      "TRUE",
    },
}


#
# Each test class (below) defines the `mapper` fixture for its configuration.
# Because a class's fixtures are torn down before the next class starts, all
# of the work for one configuration is done before any for the other.
#
# (This reduces the runtime from 60 seconds to 20.)
#
@action
def the_condor(test_dir, mapper):
    with Condor(
        local_dir=test_dir / f"{mapper}.d",
        config={
            "NUM_CPUS":         len(TEST_CASES) + 2,
            "STARTER_DEBUG":    "D_CATEGORY D_SUB_SECOND D_PID D_TEST",
            "SHADOW_DEBUG":     "D_CATEGORY D_SUB_SECOND D_PID D_FULLDEBUG",
            ** MAPPERS[mapper],
        },
    ) as the_condor:
        yield the_condor


@action
def report_script(test_dir):
    # Print {relative path: [contents, link count]} for every .txt file
    # in the sandbox.
    script_path = test_dir / "report_sandbox.py"
    write_file(script_path, format_script(
    f"""
        #!{sys.executable}
        import json, os
        report = {{}}
        for root, dirs, files in os.walk("."):
            for f in files:
                if f.endswith(".txt"):
                    path = os.path.normpath(os.path.join(root, f))
                    with open(path) as fd:
                        report[path] = [fd.read(), os.lstat(path).st_nlink]
        print(json.dumps(report))
    """
    ))
    return script_path


def make_user_dir(path, case):
    for name, contents in case["files"].items():
        (path / name).parent.mkdir(parents=True, exist_ok=True)
        (path / name).write_text(contents)
    (path / MARKER).write_text(COMMON)


@action
def reports(the_condor, test_dir, mapper, report_script):
    # Submit every case before waiting on any of them.
    handles = {}
    for name, case in TEST_CASES.items():
        user_dir = test_dir / "user" / mapper / name
        make_user_dir(user_dir, case)

        log_base = test_dir / f"{mapper}-{name}"
        handles[name] = the_condor.submit(
            description={
                "universe":                 "vanilla",
                "executable":               report_script.as_posix(),
                "transfer_executable":      True,
                "should_transfer_files":    "YES",
                "initialdir":               user_dir.as_posix(),
                "transfer_common_input":    f"{case['transfer_common_input']}, {MARKER}",
                "transfer_input_files":     case["transfer_input_files"],
                "request_cpus":             1,
                "request_memory":           1,
                # The staged catalog's (quantized) size comes out of the
                # prompting job's disk request, so leave some room.
                "request_disk":             "10M",
                "log":                      f"{log_base}.log",
                "output":                   f"{log_base}.out",
                "error":                    f"{log_base}.err",
            },
            count=1,
        )

    completed = {}
    for name, handle in handles.items():
        completed[name] = handle.wait(
            condition=ClusterState.all_complete,
            fail_condition=ClusterState.any_held,
            timeout=300,
        )

    results = {}
    for name in TEST_CASES:
        report = None
        if completed[name]:
            report = json.loads((test_dir / f"{mapper}-{name}.out").read_text())
        logger.debug(f"{mapper}-{name}: {report}")
        results[name] = report
    return results


@action(params={name: name for name in TEST_CASES})
def case_name(request):
    return request.param


@action
def report(reports, case_name):
    return reports[case_name]


class CIFUncommonWinsTests:

    def test_job_completed(self, report):
        # Held (or timed out) jobs don't have a report.
        assert report is not None

    def test_common_files_were_mapped(self, report, mapper):
        assert MARKER in report
        assert report[MARKER][0] == COMMON
        if mapper == "hardlink":
            # A link count of 1 would mean the marker wasn't mapped.
            assert report[MARKER][1] >= 2

    def test_job_saw_uncommon_file(self, report, case_name):
        collision = TEST_CASES[case_name]["collision"]
        assert collision in report
        assert report[collision][0] == UNCOMMON
        # The uncommon file was transferred, not mapped.
        assert report[collision][1] == 1

    def test_sandbox_layout(self, report, case_name):
        collision = TEST_CASES[case_name]["collision"]
        assert set(report) == {collision, MARKER}


class TestCIFUncommonWinsHardlink(CIFUncommonWinsTests):

    @action
    def mapper(self):
        return "hardlink"


class TestCIFUncommonWinsCopy(CIFUncommonWinsTests):

    @action
    def mapper(self):
        return "copy"
