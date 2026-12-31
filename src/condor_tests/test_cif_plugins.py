#!/usr/bin/env pytest

import logging

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

import os

from ornithology import (
    Condor,
    action,
    ClusterState,
)


@action
def user_dir(test_dir):
    the_user_dir = test_dir / "user"
    the_user_dir.mkdir(exist_ok=True)
    return the_user_dir


@action
def the_condor(test_dir, path_to_null_plugin):
    local_dir = test_dir / "one_cif_job.d"

    with Condor(
        local_dir=local_dir,
        config={
            "LVM_HIDE_MOUNT":               "AUTO",
            "STARTER_NESTED_SCRATCH":       True,
            "STARTER_DEBUG":    "D_CATEGORY D_SUB_SECOND D_PID D_TEST",
            "SHADOW_DEBUG":     "D_CATEGORY D_SUB_SECOND D_PID D_TEST",
            "SCHEDD_DEBUG":     "D_CATEGORY D_SUB_SECOND D_PID D_TEST",
            # Disable the debug plug-in.
            "FILETRANSFER_PLUGINS":         f"{path_to_null_plugin}",
        },
    ) as the_condor:
        yield the_condor


@action
def completed_cif_job(
    the_condor, path_to_sleep, path_to_debug_plugin, user_dir
):
    os.chdir(user_dir.as_posix())
    (user_dir / "input.txt").write_text("input line\n" );

    job_description = {
        "universe":                 "vanilla",
        "executable":               path_to_sleep,
        "arguments":                "5",
        "transfer_executable":      True,
        "should_transfer_files":    True,
        "require_common_files":     True,

        "log":                      "one_cif_job.log",
        "output":                   "one_cif_job.output",
        "error":                    "one_cif_job.error",

        "request_cpus":             1,
        "request_memory":           1,

        "transfer_plugins":         f"debug={path_to_debug_plugin}",
        "transfer_input_files":     "input.txt,debug://sleep/2",
        "transfer_common_input":    "debug://sleep/1",

        "leave_in_queue":           True,
    }

    job_handle = the_condor.submit(
        description=job_description,
        count=1,
    )

    assert job_handle.wait(
        timeout=60,
        condition=ClusterState.all_complete,
    )

    return job_handle


class TestCIFPlugins:

    def test_one_cif_job(self, completed_cif_job):
        # If the job ran to completion, we succeeded.
        pass
