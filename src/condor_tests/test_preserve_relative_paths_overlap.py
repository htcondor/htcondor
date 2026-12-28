#!/usr/bin/env pytest

#
# HTCONDOR-4132: with preserve_relative_paths = TRUE, listing overlapping
# entries in transfer_input_files (e.g., "a, a/b") put the job on hold
# (code 13) because the starter was told to create directories at bogus
# paths such as "a/b//a/b/c/d".  Orderings that didn't hold left a stray
# empty directory at the top of the sandbox (e.g., "c" for "a, a/b/c").
#
# Each test case transfers an overlapping list from the same input tree;
# the job lists its sandbox, and we check that it is exactly the expected
# tree, with nothing missing and nothing extra.
#

import logging
from pathlib import Path

from ornithology import (
    action,
    ClusterState,
)

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)


# Every input tree contains a/x and a/b/c/d/f.
ALL_OF_A = ["a", "a/x", "a/b", "a/b/c", "a/b/c/d", "a/b/c/d/f"]
ALL_OF_A_B = ["a", "a/b", "a/b/c", "a/b/c/d", "a/b/c/d/f"]

TEST_CASES = {
    "a":                    ("a",                   ALL_OF_A),
    "a,a/b":                ("a, a/b",              ALL_OF_A),
    "a/b,a":                ("a/b, a",              ALL_OF_A),
    "a,a/b,a/b/c":          ("a, a/b, a/b/c",       ALL_OF_A),
    "a,a/b/c":              ("a, a/b/c",            ALL_OF_A),
    "a/b,a/b/c":            ("a/b, a/b/c",          ALL_OF_A_B),
    "a/b/c/d/f,a/b":        ("a/b/c/d/f, a/b",      ALL_OF_A_B),
}

SCRIPT_NAME = "list_sandbox.sh"

# Each test case gets its own initialdir under test_dir.
def iwd_for(test_dir, name):
    return test_dir / name.replace("/", "_").replace(",", "__")


# Names the starter (or the job itself) puts in the sandbox's top level.
def is_bookkeeping(top):
    return top.startswith(("_condor_", ".")) or top in ("tmp", "var", SCRIPT_NAME)


@action
def the_condor(default_condor):
    return default_condor


@action
def the_script(test_dir):
    script = test_dir / SCRIPT_NAME
    script.write_text(
        "#!/bin/sh\n"
        "find . -mindepth 1 | sort\n"
    )
    script.chmod(0o755)
    return script


@action
def the_job_handles(test_dir, the_condor, the_script):
    job_handles = {}

    for name, (input_files, _) in TEST_CASES.items():
        iwd = iwd_for(test_dir, name)
        (iwd / "a/b/c/d").mkdir(parents=True)
        (iwd / "a/x").write_text("x\n")
        (iwd / "a/b/c/d/f").write_text("f\n")

        job_handles[name] = the_condor.submit(
            description={
                # Leave terminal jobs in the queue so we can look at them.
                "LeaveJobInQueue":          "true",

                "executable":               the_script.as_posix(),
                "initialdir":               iwd.as_posix(),
                "output":                   "out",
                "error":                    "err",
                "log":                      "log",

                "should_transfer_files":    "YES",
                "when_to_transfer_output":  "ON_EXIT",
                "preserve_relative_paths":  "TRUE",
                "transfer_input_files":     input_files,
            },
            count=1,
        )

    yield job_handles

    for job_handle in job_handles.values():
        job_handle.remove()


@action(params={name: name for name in TEST_CASES})
def a_test_case(request, test_dir, the_job_handles):
    name = request.param
    return (iwd_for(test_dir, name), TEST_CASES[name][1], the_job_handles[name])


@action
def the_sandbox_listing(a_test_case):
    iwd, _, job_handle = a_test_case

    # Judge the outcome from the job event log, which is what wait() reads.
    # Don't check JobStatus in the queue: the shadow writes the terminate
    # event before the schedd has processed the shadow's exit, so a query
    # right after the wait can still see JobStatus == 2.
    completed = job_handle.wait(
        condition=ClusterState.all_complete,
        fail_condition=ClusterState.any_held,
        timeout=120,
    )
    if not completed:
        ads = job_handle.query(projection=["JobStatus", "HoldReason"])
        assert False, f"Job did not complete: {ads}"

    listing = (Path(iwd) / "out").read_text().split()
    return sorted(
        entry[2:] for entry in listing
        if not is_bookkeeping(entry[2:].split("/")[0])
    )


class TestPreserveRelativePathsOverlap:

    def test_sandbox_is_exactly_the_input_tree(self, a_test_case, the_sandbox_listing):
        _, expected, _ = a_test_case
        assert the_sandbox_listing == sorted(expected)
