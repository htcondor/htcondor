#!/usr/bin/env pytest

import logging

from htcondor2 import JobEventType

from ornithology import (
    config,
    standup,
    action,
    write_file,
    parse_submit_result,
    JobID,
    SetAttribute,
    SetJobStatus,
    JobStatus,
    ClusterState,
    in_order,
)


logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)


@action
def submit_sleep_job_cmd(test_dir, default_condor, path_to_sleep):
    sub_description = """
        executable = {exe}
        arguments = 1
        
        queue
    """.format(
        exe=path_to_sleep
    )
    submit_file = write_file(test_dir / "submit" / "job.sub", sub_description)

    return default_condor.run_command(["condor_submit", submit_file])


@action
def finished_sleep_jobid(default_condor, submit_sleep_job_cmd):
    clusterid, num_procs = parse_submit_result(submit_sleep_job_cmd)

    jobid = JobID(clusterid, 0)

    default_condor.job_queue.wait_for_events(
        expected_events={jobid: [SetJobStatus(JobStatus.COMPLETED)]},
        unexpected_events={jobid: {SetJobStatus(JobStatus.HELD)}},
    )

    return jobid


@action
def job_queue_events_for_sleep_job(default_condor, finished_sleep_jobid):
    return default_condor.job_queue.by_jobid[finished_sleep_jobid]


@action
def finished_noop_job(test_dir, default_condor, path_to_sleep):
    job = default_condor.submit(
        {
            "executable": path_to_sleep,
            "arguments": "1",
            "noop_job": "true",
            "noop_job_exit_code": "17",
            "log": (test_dir / "noop_job.log").as_posix(),
        }
    )
    assert job.wait(condition=ClusterState.all_complete, timeout=60)

    return job


class TestCanRunSleepJob:
    def test_submit_cmd_succeeded(self, submit_sleep_job_cmd):
        assert submit_sleep_job_cmd.returncode == 0

    def test_only_one_proc(self, submit_sleep_job_cmd):
        _, num_procs = parse_submit_result(submit_sleep_job_cmd)
        assert num_procs == 1

    def test_job_queue_events_in_correct_order(self, job_queue_events_for_sleep_job):
        assert in_order(
            job_queue_events_for_sleep_job,
            [
                SetJobStatus(JobStatus.IDLE),
                SetJobStatus(JobStatus.RUNNING),
                SetJobStatus(JobStatus.COMPLETED),
            ],
        )

    def test_job_executed_successfully(self, job_queue_events_for_sleep_job):
        assert SetAttribute("ExitCode", "0") in job_queue_events_for_sleep_job


class TestNoopJob:
    # The schedd must complete a noop job itself, without ever running it
    def test_noop_job_completes_without_running(self, finished_noop_job):
        events = finished_noop_job.event_log.events
        assert [e.type for e in events] == [
            JobEventType.SUBMIT,
            JobEventType.JOB_TERMINATED,
        ]
        assert events[-1]["ReturnValue"] == 17
