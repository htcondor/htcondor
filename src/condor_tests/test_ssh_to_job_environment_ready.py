#!/usr/bin/env pytest

#
# The starter must refuse condor_ssh_to_job (and peek) until the job's
# environment is completely set up, because guidance from the AP may cause
# the starter to (re)transfer files after the input transfer completes.
#
# These tests use the shadow's --use-guidance-in-job-ad testing hook, which
# answers each RTYPE_JOB_ENVIRONMENT guidance request with the next element
# of the job's _condor_guidance_test_case list.
#

import logging
import subprocess
import time

import pytest

import htcondor2
from htcondor2 import (
    JobEventType,
)

from ornithology import (
    action,
    Condor,
    DaemonLog,
)

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)


NOT_READY_MESSAGE = "the job execution environment is not yet ready"

# How long the starter waits after the input transfer finishes but before
# it asks the AP for guidance again.  This must be long enough for us to
# notice the window opening and run condor_ssh_to_job.
WINDOW_SECONDS = 60

# N.B.: The typo "RetryReqest" matches COMMAND_RETRY_REQUEST in guidance.h.
WINDOW_GUIDANCE = (
    f'{{ [ Command = "RetryReqest"; RetryDelay = {WINDOW_SECONDS}; ],'
    ' [ Command = "CarryOn"; ] }'
)

START_JOB_GUIDANCE = '{ [ Command = "StartJob"; ] }'


@action
def path_to_shadow_wrapper(test_dir):
    return test_dir / "shadow_wrapper"


@action
def the_condor(test_dir, path_to_shadow_wrapper):
    with Condor(
        local_dir=test_dir / "condor",
        config={
            "SHADOW":                       path_to_shadow_wrapper.as_posix(),
            "SHADOW_DEBUG":                 "D_FULLDEBUG",
            "STARTD_ENVIRONMENT":           ";http_proxy=;https_proxy=",

            # Each job needs a fresh shadow, so that it starts at the
            # beginning of its own guidance list.
            "SHADOW_WORKLIFE":              0,

            # So that each test job gets its own starter log.
            "STARTER_LOG_NAME_APPEND":      "JobID",
        },
    ) as the_condor:
        SBIN = htcondor2.param["SBIN"]
        path_to_shadow_wrapper.write_text(
            "#!/bin/bash\n"
            f'exec {SBIN}/condor_shadow --use-guidance-in-job-ad "$@"' "\n"
        )
        path_to_shadow_wrapper.chmod(0o755)

        yield the_condor


@action
def the_input_file(test_dir):
    path = test_dir / "input.txt"
    path.write_text("input\n")
    return path


@action
def the_job_description(test_dir, path_to_sleep):
    return {
        "executable":               path_to_sleep,
        "transfer_executable":      True,
        "should_transfer_files":    True,
        "universe":                 "vanilla",
        "arguments":                600,
        "log":                      f'{(test_dir / "job.log").as_posix()}.$(CLUSTER)',
        "starter_debug":            "D_FULLDEBUG",
        "request_cpus":             1,
        "request_memory":           1,
    }


def starter_log_for(test_dir, handle, timeout=120):
    path = test_dir / "condor" / "log" / f"StarterLog.{handle.clusterid}.0"
    deadline = time.time() + timeout
    while not path.exists():
        assert time.time() < deadline, f"{path} never appeared"
        time.sleep(1)
    return DaemonLog(path).open()


def wait_for_execute_event(handle, timeout=120):
    deadline = time.time() + timeout
    while time.time() < deadline:
        list(handle.event_log.read_events())
        if handle.event_log.filter(lambda e: e.type == JobEventType.EXECUTE):
            return True
        time.sleep(1)
    return False


def ssh_to_job(condor, handle):
    # Deliberately not -auto-retry: we want to see a refusal, not wait it out.
    return condor.run_command(
        ['condor_ssh_to_job', f'{handle.clusterid}.0', '/bin/true'],
        timeout=60,
    )


# The startd only learns the starter's address from the starter's periodic
# updates, which begin after the job is spawned, so the first few attempts
# after the job starts will fail in the schedd.  If the starter never marks
# the job environment ready, condor_ssh_to_job retries forever; we return
# None in that case.
SSH_RETRY_TIMEOUT = 90

def ssh_to_job_with_retry(condor, handle):
    try:
        return condor.run_command(
            ['condor_ssh_to_job', '-auto-retry', f'{handle.clusterid}.0', '/bin/true'],
            timeout=SSH_RETRY_TIMEOUT,
        )
    except subprocess.TimeoutExpired:
        return None


def starter_refused_as_not_ready(starter_log):
    return any(
        NOT_READY_MESSAGE in line.message
        for line in starter_log.read()
    )


#
# Uncommon innput transfer succeeds, then the AP tells the starter to wait
# before asking again.  This simulates any of the random tasks, but most
# prominently, common input transfer, that could take place before we start
# the job.  During this interval, unless we add guidance saying otherwise,
# we shouldn't allow ssh-to-job.
#

@action
def the_window_job(the_condor, the_job_description, the_input_file):
    handle = the_condor.submit(
        description={
            ** the_job_description,
            "transfer_input_files":         the_input_file.as_posix(),
            "+_condor_guidance_test_case":  WINDOW_GUIDANCE,
        },
        count=1,
    )
    yield handle
    handle.remove()


@action
def the_window_job_starter_log(test_dir, the_window_job):
    return starter_log_for(test_dir, the_window_job)


@action
def ssh_during_window(the_condor, the_window_job, the_window_job_starter_log):
    # The first RTYPE_JOB_ENVIRONMENT request is only made after the
    # input transfer succeeds; its reply opens the window.
    assert the_window_job_starter_log.wait(
        timeout=120,
        condition=lambda line: "Received the following guidance: 'RetryReqest'" in line.message,
    )

    rv = ssh_to_job(the_condor, the_window_job)

    # Make sure we actually tried during the window.
    assert not any(
        "Carrying on according to guidance..." in line.message
        for line in the_window_job_starter_log.read()
    ), f"window closed before ssh attempt; increase WINDOW_SECONDS (now {WINDOW_SECONDS})"

    return rv


@action
def ssh_after_window(the_condor, the_window_job, the_window_job_starter_log):
    assert wait_for_execute_event(the_window_job, timeout=WINDOW_SECONDS + 120)
    rv = ssh_to_job_with_retry(the_condor, the_window_job)
    return (rv, starter_refused_as_not_ready(the_window_job_starter_log))


#
# Input transfer fails, but the AP tells the starter to start the job
# anyway.  This path never calls Starter::jobEnvironmentReady(), so
# ssh-to-job had not previously been permitted.
#

@action
def the_start_job_job(the_condor, the_job_description):
    handle = the_condor.submit(
        description={
            ** the_job_description,
            "transfer_input_files":         "http://nonexistent.invalid/example",
            "+_condor_guidance_test_case":  START_JOB_GUIDANCE,
        },
        count=1,
    )
    yield handle
    handle.remove()


@action
def the_start_job_job_starter_log(test_dir, the_start_job_job):
    return starter_log_for(test_dir, the_start_job_job)


@action
def ssh_after_start_job(the_condor, the_start_job_job, the_start_job_job_starter_log):
    assert the_start_job_job_starter_log.wait(
        timeout=120,
        condition=lambda line: "Starting job as guided..." in line.message,
    )
    assert wait_for_execute_event(the_start_job_job)
    rv = ssh_to_job_with_retry(the_condor, the_start_job_job)
    return (rv, starter_refused_as_not_ready(the_start_job_job_starter_log))


class TestSSHToJobEnvironmentReady:

    @pytest.mark.skip(reason=
        "Unreachable end-to-end: the startd doesn't know the starter's "
        "address until the starter's first periodic update, which happens "
        "only after the job is spawned, so the schedd can't route "
        "condor_ssh_to_job to the starter during the window."
    )
    def test_ssh_refused_before_guidance_completes(self, ssh_during_window):
        assert ssh_during_window.returncode != 0
        assert NOT_READY_MESSAGE in ssh_during_window.stderr

    def test_ssh_accepted_after_guidance_completes(self, ssh_after_window):
        (rv, refused_as_not_ready) = ssh_after_window
        assert rv is not None, f"condor_ssh_to_job still retrying after {SSH_RETRY_TIMEOUT} seconds"
        assert rv.returncode == 0, rv.stderr
        assert not refused_as_not_ready

    def test_ssh_accepted_after_start_job_guidance(self, ssh_after_start_job):
        (rv, refused_as_not_ready) = ssh_after_start_job
        assert rv is not None, f"condor_ssh_to_job still retrying after {SSH_RETRY_TIMEOUT} seconds"
        assert rv.returncode == 0, rv.stderr
        assert not refused_as_not_ready
