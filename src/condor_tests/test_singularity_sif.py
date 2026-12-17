#!/usr/bin/env pytest


# Test that we can run simple container universe
# jobs with a real singularity, assuming it
# is installed and works

# Test plan is
# If we can run singularity build on an empty directory and get
# a sif file without an error, assume that we can run singularity
# jobs.  If not, skip the test.

# Then, stand up a condor with SINGULARITY_BIND_EXPR set to all
# the /bin, /usr/bin and /lib directories from the host, so that
# we can run any binary from the host inside the container without
# worrying about also copying in shared libraries, helper files,
# config files etc.

# The first test is to just cat /singularity, which is a file which 
# will only exist inside the container. If that exits zero,
# assume success.

import logging
import os,re,sys,shutil
import pytest
from pathlib import Path

from ornithology import *

from libcontainer import (
    SingularityIsWorthy,
    UserNamespacesFunctional,
    SingularityIsWorking,
    make_empty_sif,
)

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

@standup
def sif_file_fixture():
    return make_empty_sif("empty.sif")

# Setup a personal condor 
@standup
def condor(test_dir):
    # Bind all the hosts's bin and lib dirs into the container, so can run /bin/cat and similar commands
    # without building a large container with lots of shared libraries
    with Condor(test_dir / "condor", config={
        "SINGULARITY_BIND_EXPR": "\"/bin:/bin /usr:/usr /lib:/lib /lib64:/lib64\"",
        "SINGULARITY_TEST_SANDBOX_TIMEOUT":              "50",
        "SINGULARITY": "/usr/bin/singularity"
        }) as condor:
        yield condor

# Setup a personal condor with SINGULARITY_TARGET_DIR set
@standup
def condor_with_td(test_dir):
    with Condor(test_dir / "condor_td", config={
        "SINGULARITY_BIND_EXPR": "\"/bin:/bin /usr:/usr /lib:/lib /lib64:/lib64\"",
        "SINGULARITY":           "/usr/bin/singularity",
        "SINGULARITY_TARGET_DIR": "/td"}) as condor_with_td:
        yield condor_with_td

# The actual job will cat a file
# The actual job will cat a file
@action
def test_job_hash():
    return {
            "universe": "container",
            "container_image": "empty.sif",
            "executable": "/bin/cat",
            "arguments": "/singularity",
            "should_transfer_files": "yes",
            "when_to_transfer_output": "on_exit",
            "output": "output",
            "error": "error",
            "log": "log",
            "leave_in_queue": "True"
            }

@action
def completed_test_job(condor, test_job_hash):

    ctj = condor.submit(
        {**test_job_hash}, count=1
    )

    assert ctj.wait(
        condition=ClusterState.all_terminal,
        timeout=300,
        verbose=True,
        fail_condition=ClusterState.any_held,
    )

    return ctj.query()[0]

@action
def test_job_hash_with_xfer():
    return {
            "universe": "container",
            "container_image": "empty.sif",
            "executable": "/bin/cp",
            "arguments": "an_input_file an_output_file",
            "transfer_input_files": "an_input_file",
            "should_transfer_files": "yes",
            "when_to_transfer_output": "on_exit",
            "transfer_executable": "False",
            "output": "output",
            "error": "error",
            "log": "log_td",
            "leave_in_queue": "True"
            }
# Test that file xfer works with SINGULARITY_TARGET_DIR
@action
def completed_test_job_with_xfer(condor_with_td, test_job_hash_with_xfer):

    with open("an_input_file", "w") as f:
        f.write("This is the input file\n")

    ctj_td = condor_with_td.submit(
        {**test_job_hash_with_xfer}, count=1
    )

    assert ctj_td.wait(
        condition=ClusterState.all_terminal,
        timeout=300,
        verbose=True,
        fail_condition=ClusterState.any_held,
    )
    return ctj_td.query()[0]


@action
def ssh_job_hash():
    return {
            "universe": "container",
            "container_image": "empty.sif",
            "executable": "/bin/sleep",
            "arguments": "600",
            "should_transfer_files": "yes",
            "when_to_transfer_output": "on_exit",
            "output": "ssh_output",
            "error": "ssh_error",
            "log": "ssh_log",
            }

@action
def running_ssh_job(condor, ssh_job_hash):
    job = condor.submit(ssh_job_hash, count=1)
    assert job.wait(
        condition=ClusterState.all_running,
        timeout=300,
        verbose=True,
        fail_condition=ClusterState.any_held,
    )
    return job

@action
def ssh_to_container_job(condor, running_ssh_job):
    cp = condor.run_command(['condor_ssh_to_job', '-auto-retry', f'{running_ssh_job.clusterid}.0', '/bin/echo', 'hello_from_container'])
    return cp

# The exit code of the command run inside the container should make it
# all the way back to condor_ssh_to_job
@action
def ssh_false_to_container_job(condor, running_ssh_job):
    cp = condor.run_command(['condor_ssh_to_job', '-auto-retry', f'{running_ssh_job.clusterid}.0', '/bin/false'])
    return cp

#
# Jobs that do not use file transfer, where the container image must be
# used in place (not transferred), whether it is named by a relative or an
# absolute path.  The personal condor's AP and EP share a FileSystemDomain,
# so should_transfer_files = IF_NEEDED also results in no transfer.
#
NO_XFER_CASES = {
    # absolute path to an image outside the job's iwd
    "stf_no_absolute": {"stf": "NO", "image": "abs", "initialdir": None},
    # relative path, iwd is the submit directory
    "stf_no_relative": {"stf": "NO", "image": "rel", "initialdir": None},
    # relative path, resolved against initialdir
    "stf_no_relative_initialdir": {"stf": "NO", "image": "rel", "initialdir": "idir"},
    # IF_NEEDED, but no transfer happens because the FileSystemDomains match
    "if_needed_absolute": {"stf": "IF_NEEDED", "image": "abs", "initialdir": None},
}


@standup
def no_xfer_images(test_dir):
    # An image outside of any job's iwd, for the absolute path cases
    abs_sif = make_empty_sif(test_dir / "images" / "abs.sif")
    if abs_sif is None:
        return None
    # The same image in the submit dir and in the initialdir, for the
    # relative cases
    shutil.copyfile(abs_sif, test_dir / "rel.sif")
    (test_dir / "idir").mkdir(exist_ok=True)
    shutil.copyfile(abs_sif, test_dir / "idir" / "rel.sif")
    return {"abs": abs_sif, "rel": "rel.sif"}


@action(params={name: name for name in NO_XFER_CASES})
def no_xfer_case(request):
    return request.param, NO_XFER_CASES[request.param]


@action
def no_xfer_job(condor, test_dir, no_xfer_images, no_xfer_case):
    assert no_xfer_images is not None, "could not build a sif image"
    name, case = no_xfer_case
    iwd = test_dir if case["initialdir"] is None else test_dir / case["initialdir"]
    image = no_xfer_images[case["image"]]
    expected_image = image if os.path.isabs(image) else iwd / image

    job = {
        "universe": "container",
        "container_image": str(image),
        "executable": "/bin/true",
        "transfer_executable": "false",
        "should_transfer_files": case["stf"],
        "output": f"{name}.out",
        "error": f"{name}.err",
        "log": f"{name}.log",
        "leave_in_queue": "True",
    }
    if case["initialdir"] is not None:
        job["initialdir"] = str(iwd)

    try:
        handle = condor.submit(job, count=1)
    except Exception as e:
        return {"submit_error": str(e)}

    # These jobs take seconds.  A job whose image cannot be found never
    # terminates (it is rematched forever), so don't wait long for it.
    handle.wait(
        condition=ClusterState.all_terminal,
        timeout=60,
        verbose=True,
        fail_condition=ClusterState.any_held,
    )
    err = iwd / f"{name}.err"
    return {
        "submit_error": None,
        "ad": handle.query()[0],
        "stderr": err.read_text() if err.exists() else "",
        "exec_line": starter_exec_line(condor, handle.clusterid),
        "expected_image": str(expected_image),
    }


def starter_exec_line(condor, clusterid):
    # Find the starter that ran job <clusterid>.0, then return the command
    # line it logged when it exec'd singularity.  We can't ask the job what
    # image it ran: an unprivileged apptainer that can't mount a SIF unpacks
    # it into a temporary sandbox in the scratch dir, and reports that
    # sandbox as APPTAINER_CONTAINER.
    start_re = re.compile(r"\(pid:(\d+)\).*job with ID: {}\.0$".format(clusterid))
    for log in sorted(condor.log_dir.glob("StarterLog*")):
        lines = log.read_text().splitlines()
        pid = None
        for line in lines:
            m = start_re.search(line)
            if m is not None:
                pid = m.group(1)
                break
        if pid is None:
            continue
        for line in lines:
            if f"(pid:{pid})" in line and "About to exec " in line:
                return line
    return None


@pytest.mark.skipif(not SingularityIsWorthy(), reason="No worthy Singularity/Apptainer found")
@pytest.mark.skipif(not UserNamespacesFunctional(), reason="User namespaces not working -- some limit hit?")
@pytest.mark.skipif(not SingularityIsWorking(), reason="Singularity doesn't seem to be working")
class TestSingularitySIF:
    def test_container_uni(self, sif_file_fixture, completed_test_job):
            assert completed_test_job['ExitCode'] == 0
    def test_container_uni_with_xfer(self, completed_test_job_with_xfer):
            assert completed_test_job_with_xfer['ExitCode'] == 0
    def test_ssh_to_container_job(self, sif_file_fixture, ssh_to_container_job):
            assert ssh_to_container_job.returncode == 0
            assert "hello_from_container" in ssh_to_container_job.stdout
    def test_ssh_to_container_job_exit_code(self, sif_file_fixture, ssh_false_to_container_job):
            assert ssh_false_to_container_job.returncode == 1


@pytest.mark.skipif(not SingularityIsWorthy(), reason="No worthy Singularity/Apptainer found")
@pytest.mark.skipif(not UserNamespacesFunctional(), reason="User namespaces not working -- some limit hit?")
@pytest.mark.skipif(not SingularityIsWorking(), reason="Singularity doesn't seem to be working")
class TestSingularitySIFNoFileTransfer:
    def test_submit_succeeds(self, no_xfer_job):
        assert no_xfer_job["submit_error"] is None, no_xfer_job["submit_error"]

    def test_job_exits_zero(self, no_xfer_job):
        assert no_xfer_job["submit_error"] is None
        assert no_xfer_job["ad"]["ExitCode"] == 0, no_xfer_job["stderr"]

    def test_image_used_in_place(self, no_xfer_job):
        # The container must be run from its original location, not from
        # a transferred copy in the scratch directory.
        assert no_xfer_job["submit_error"] is None
        exec_line = no_xfer_job["exec_line"]
        assert exec_line is not None, "no 'About to exec' line in the StarterLog"
        # Look for the image as a whole argument, not for what precedes it:
        # "-C" is only passed when PID namespaces work, and admins can add
        # SINGULARITY_EXTRA_ARGUMENTS before the image.
        assert no_xfer_job["expected_image"] in exec_line.split(), exec_line
