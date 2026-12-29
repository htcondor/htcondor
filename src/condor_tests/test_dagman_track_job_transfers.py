#!/usr/bin/env pytest

#   test_dagman_track_job_transfers.py
#
#   Verifies DAGMan tracks job file transfers as distinct job states
#   (DAGMAN_TRACK_JOB_TRANSFERS):
#     1. Replay a hand-crafted nodes.log in recovery mode with one node parked in
#        every interesting state, so each state can be checked without racing real
#        file transfers. Checks the node status file, the DAGMan job ad, and the
#        idle count used for the MaxIdle throttle (transferring jobs are not idle).
#        The log refers to real (held) placeholder jobs, since DAGMan aborts after
#        recovery if the jobs in the log are not in the queue.
#     2. The same log with tracking disabled reports the original idle/running states,
#        and leaves out the transfer counts entirely (0 must mean none are transferring)
#     3. A real job writes file transfer events to the nodes.log only when tracking is
#        enabled, and those events never show up in the job state log

import os
import re
import time
from shutil import rmtree

from ornithology import *
import htcondor2 as htcondor
import classad2

DAG_FILENAME = "test.dag"
CONFIG_FILENAME = "dag.config"
STATUS_FILENAME = "status.out"
JOBSTATE_FILENAME = "jobstate.log"
TIMEOUT = 300 # Only reached on failure, so be generous for slow (emulated) platforms

# Jobs explicitly run this script with the python executable so the test works on Windows
JOB_SCRIPT = "job.py"
JOB_SCRIPT_CONTENTS = """
import time
with open("input.txt") as f:
    print(f.read())
time.sleep(1)
"""

TRANSFER_STATES = ["TransferringInput", "TransferringOutput"]
STATES = ["Idle", "Held", "Running"] + TRANSFER_STATES

# Nodes (see NODES) with a transfer waiting in the transfer queue. These are also counted
# as transferring input/output
QUEUED_NODES = {"IN_QUEUE", "OUT_QUEUE"}

#-----------------------------------------------------------------------------------------
# Event log text (following the event header) for each event used in the replayed log
HOST = "<192.0.2.101:9618?addrs=192.0.2.101-9618&alias=ep1.example.com>"
USAGE = "\t\tUsr 0 00:00:00, Sys 0 00:00:00  -  "

EVENTS = {
    "EXECUTE": ("001", f"Job executing on host: {HOST}\n"),
    "EVICTED": ("004", "Job was evicted.\n\t(0) CPU times\n"
                       f"{USAGE}Run Remote Usage\n{USAGE}Run Local Usage\n"
                       "\t0  -  Run Bytes Sent By Job\n\t0  -  Run Bytes Received By Job\n"),
    "TERMINATED": ("005", "Job terminated.\n\t(1) Normal termination (return value 0)\n"
                          f"{USAGE}Run Remote Usage\n{USAGE}Run Local Usage\n"
                          f"{USAGE}Total Remote Usage\n{USAGE}Total Local Usage\n"
                          "\t0  -  Run Bytes Sent By Job\n\t0  -  Run Bytes Received By Job\n"
                          "\t0  -  Total Bytes Sent By Job\n\t0  -  Total Bytes Received By Job\n"),
    "ABORTED": ("009", "Job was aborted.\n\tvia condor_rm\n"),
    "SUSPENDED": ("010", "Job was suspended.\n\tNumber of processes actually suspended: 1\n"),
    "UNSUSPENDED": ("011", "Job was unsuspended.\n"),
    "RELEASED": ("013", "Job was released.\n\tvia condor_release\n"),
    "HELD": ("012", "Job was held.\n\tTransfer input files failure\n\tCode 13 Subcode 2\n"),
    "IN_QUEUED": ("040", f"Entered queue to transfer input files\n\tTransferring to host: {HOST}\n"),
    "IN_STARTED": ("040", "Started transferring input files\n\tSeconds spent in queue: 5\n"),
    "IN_FINISHED": ("040", "Finished transferring input files\n"),
    "OUT_QUEUED": ("040", "Entered queue to transfer output files\n"),
    "OUT_STARTED": ("040", "Started transferring output files\n\tSeconds spent in queue: 5\n"),
    "OUT_FINISHED": ("040", "Finished transferring output files\n"),
    "CIF_STARTED": ("047", "Common files event: TransferStarted\n\tStarted transferring common files\n"
                           "\tSlotName: slot1_1@ep1.example.com\n"),
    "CIF_FINISHED": ("047", "Common files event: TransferFinished\n\tFinished transferring common files\n"),
    "CIF_WAIT": ("047", "Common files event: WaitStarted\n"
                        "\tStarted waiting for previous job to transfer common files\n"),
}

INPUT = ["IN_QUEUED", "IN_STARTED", "IN_FINISHED"]
OUTPUT = ["OUT_QUEUED", "OUT_STARTED", "OUT_FINISHED"]

class ReplayNode:
    """Events following the submit event, and the state the job should then be in
    with tracking enabled/disabled (None = job left the queue)"""
    def __init__(self, events: list, tracked: str, untracked: str):
        self.events = events
        self.tracked = tracked
        self.untracked = untracked

NODES = {
    "IDLE":            ReplayNode([], "Idle", "Idle"),
    "IN_QUEUE":        ReplayNode(["IN_QUEUED"], "TransferringInput", "Idle"),
    "IN_ACTIVE":       ReplayNode(["IN_QUEUED", "IN_STARTED"], "TransferringInput", "Idle"),
    # Transferring until another event says otherwise
    "IN_DONE":         ReplayNode(INPUT, "TransferringInput", "Idle"),
    # The started event can be skipped for short transfers (must not still be queued)
    "IN_NO_START":     ReplayNode(["IN_QUEUED", "IN_FINISHED"], "TransferringInput", "Idle"),
    "RUN":             ReplayNode(INPUT + ["EXECUTE"], "Running", "Running"),
    "OUT_QUEUE":       ReplayNode(INPUT + ["EXECUTE", "OUT_QUEUED"], "TransferringOutput", "Running"),
    "OUT_ACTIVE":      ReplayNode(INPUT + ["EXECUTE", "OUT_QUEUED", "OUT_STARTED"], "TransferringOutput", "Running"),
    # Self-checkpointing jobs keep running after transferring output
    "CHECKPOINT":      ReplayNode(INPUT + ["EXECUTE"] + OUTPUT, "Running", "Running"),
    # Interrupted transfers never write a finished event
    "IN_QUEUE_EVICT":  ReplayNode(["IN_QUEUED", "EVICTED"], "Idle", "Idle"),
    "IN_EVICT":        ReplayNode(["IN_QUEUED", "IN_STARTED", "EVICTED"], "Idle", "Idle"),
    "IN_HOLD":         ReplayNode(["IN_QUEUED", "IN_STARTED", "HELD"], "Held", "Held"),
    "HOLD_RELEASE":    ReplayNode(["IN_QUEUED", "IN_STARTED", "HELD", "RELEASED"], "Idle", "Idle"),
    "HOLD_RERUN":      ReplayNode(["IN_STARTED", "HELD", "RELEASED"] + INPUT + ["EXECUTE"], "Running", "Running"),
    # Only a release or exit ends a hold
    "HOLD_LATE":       ReplayNode(["IN_STARTED", "HELD", "IN_FINISHED", "EXECUTE", "OUT_STARTED"], "Held", "Held"),
    "HOLD_ABORT":      ReplayNode(["IN_STARTED", "HELD", "ABORTED"], None, None),
    "SUSPEND":         ReplayNode(INPUT + ["EXECUTE", "SUSPENDED"], "Idle", "Idle"),
    "SUSPEND_RESUME":  ReplayNode(INPUT + ["EXECUTE", "SUSPENDED", "UNSUSPENDED"], "Running", "Running"),
    # Suspended jobs can transfer output when evicted
    "SUSPEND_OUT":     ReplayNode(INPUT + ["EXECUTE", "SUSPENDED", "OUT_STARTED"], "TransferringOutput", "Idle"),
    "SUSPEND_EVICT":   ReplayNode(INPUT + ["EXECUTE", "SUSPENDED"] + OUTPUT + ["EVICTED"], "Idle", "Idle"),
    "OUT_EVICT":       ReplayNode(INPUT + ["EXECUTE", "OUT_STARTED", "EVICTED"], "Idle", "Idle"),
    "OUT_EVICT_RERUN": ReplayNode(INPUT + ["EXECUTE", "OUT_STARTED", "EVICTED", "IN_STARTED"], "TransferringInput", "Idle"),
    # Common input files
    "CIF_ACTIVE":      ReplayNode(["CIF_STARTED"], "TransferringInput", "Idle"),
    "CIF_DONE":        ReplayNode(["CIF_STARTED", "CIF_FINISHED"], "TransferringInput", "Idle"),
    "CIF_WAITING":     ReplayNode(INPUT + ["CIF_WAIT"], "TransferringInput", "Idle"),
    # Waiting on multiple sets of common files, and transferred one of them itself
    "CIF_WAIT_MORE":   ReplayNode(INPUT + ["CIF_WAIT", "CIF_STARTED", "CIF_FINISHED"], "TransferringInput", "Idle"),
    "CIF_WAIT_RUN":    ReplayNode(INPUT + ["CIF_WAIT", "EXECUTE"], "Running", "Running"),
    "CIF_WAIT_EVICT":  ReplayNode(INPUT + ["CIF_WAIT", "EVICTED"], "Idle", "Idle"),
    "DONE":            ReplayNode(INPUT + ["EXECUTE"] + OUTPUT + ["TERMINATED"], None, None),
    # Terminated without a transfer finished event, followed by a late transfer event
    "DONE_LATE":       ReplayNode(INPUT + ["EXECUTE", "OUT_STARTED", "TERMINATED", "OUT_FINISHED", "OUT_STARTED"], None, None),
}

def write_nodes_log(path: str, clusters: dict) -> None:
    second = 0
    with open(path, "w") as f:
        for name, node in NODES.items():
            cluster = clusters[name]
            events = [("000", f"Job submitted from host: {HOST}\n    DAG Node: {name}\n")]
            events += [EVENTS[e] for e in node.events]
            for number, body in events:
                stamp = f"2024-01-01 00:{second // 60:02}:{second % 60:02}"
                f.write(f"{number} ({cluster}.000.000) {stamp} {body}...\n")
                second += 1

#-----------------------------------------------------------------------------------------
def make_case_dir(path):
    if path.exists():
        rmtree(path)
    os.mkdir(path)

def write_config(tracking: bool) -> None:
    with open(CONFIG_FILENAME, "w") as f:
        f.write(f"DAGMAN_TRACK_JOB_TRANSFERS = {tracking}\n")
        f.write("DAGMAN_QUEUE_UPDATE_INTERVAL = 1\n")
        f.write("DAGMAN_USER_LOG_SCAN_INTERVAL = 1\n")

def read_status_ads(path) -> list:
    with open(path, "r") as f:
        return list(classad2.parseAds(f))

@action(params={"TRACKED": True, "UNTRACKED": False})
def tracking(request) -> bool:
    return request.param

#-----------------------------------------------------------------------------------------
@action
def replayed_dag(default_condor, test_dir, path_to_python, tracking):
    """Status file ads and DAGMan job ad for a DAG recovered from the hand-crafted log"""
    case_dir = test_dir / f"replay-{tracking}"
    make_case_dir(case_dir)

    with ChangeDir(case_dir):
        write_config(tracking)

        with open(DAG_FILENAME, "w") as f:
            f.write(f"CONFIG {CONFIG_FILENAME}\n")
            f.write(f"NODE_STATUS_FILE {STATUS_FILENAME} 1 ALWAYS-UPDATE\n")
            for name in NODES:
                f.write(f"JOB {name} {{\n    executable = {path_to_python}\n    arguments = --version\n}}\n")

        with default_condor.use_config():
            dag = htcondor.Submit.from_dag(DAG_FILENAME, {"DoRecov": True})
        # The placeholder jobs need to know the DAGMan job's id, and DAGMan needs their
        # ids to be in the nodes.log, so keep DAGMan from starting until both are done
        dag["hold"] = "True"
        handle = default_condor.submit(dag)

        placeholders = {}
        status_ads = None
        job_ad = None
        try:
            for name in NODES:
                placeholders[name] = default_condor.submit({
                    "executable": path_to_python,
                    "transfer_executable": "False",
                    "arguments": "--version",
                    "hold": "True",
                    "My.DAGManJobId": str(handle.clusterid),
                })
            write_nodes_log(f"{DAG_FILENAME}.nodes.log", {name: job.clusterid for name, job in placeholders.items()})
            handle.release()

            # The placeholder jobs never finish, so take a snapshot and then remove the DAG
            deadline = time.time() + TIMEOUT
            while time.time() < deadline and (status_ads is None or job_ad is None):
                time.sleep(1)
                try:
                    status_ads = read_status_ads(STATUS_FILENAME)
                except OSError:
                    pass # Not written yet, or being replaced by DAGMan (Windows)
                ads = handle.query(projection=["DAG_InRecovery", "DAG_JobsSubmitted", "DAG_JobsTransferQueued"] + [f"DAG_Jobs{s}" for s in STATES])
                if ads and ads[0].get("DAG_JobsSubmitted", 0) == len(NODES) and not ads[0].get("DAG_InRecovery", True):
                    job_ad = ads[0]
        finally:
            handle.remove()
            for job in placeholders.values():
                job.remove()

    assert status_ads is not None, "DAGMan never wrote the node status file"
    assert job_ad is not None, "DAGMan never updated its job ad after recovery"
    return status_ads, job_ad

@action
def expected_states(tracking) -> dict:
    return {name: node.tracked if tracking else node.untracked for name, node in NODES.items()}

@action
def reported_states(tracking) -> list:
    """States expected to have a count reported"""
    return STATES if tracking else [s for s in STATES if s not in TRANSFER_STATES]

@action
def expected_totals(expected_states, reported_states) -> dict:
    return {state: list(expected_states.values()).count(state) for state in reported_states}

#-----------------------------------------------------------------------------------------
@action
def completed_dag_dir(default_condor, test_dir, path_to_python, tracking):
    """Directory of a completed DAG that ran a real job which transferred files"""
    case_dir = test_dir / f"real-{tracking}"
    make_case_dir(case_dir)

    with ChangeDir(case_dir):
        write_config(tracking)
        with open("input.txt", "w") as f:
            f.write("some input\n")
        with open(JOB_SCRIPT, "w") as f:
            f.write(JOB_SCRIPT_CONTENTS)

        with open(DAG_FILENAME, "w") as f:
            f.write(f"""
CONFIG {CONFIG_FILENAME}
JOBSTATE_LOG {JOBSTATE_FILENAME}
JOB A {{
    executable = {path_to_python}
    arguments  = {JOB_SCRIPT}
    transfer_executable     = False
    output     = job.out
    error      = job.err
    transfer_input_files    = {JOB_SCRIPT}, input.txt
    should_transfer_files   = YES
    when_to_transfer_output = ON_EXIT
}}
""")

        with default_condor.use_config():
            dag = htcondor.Submit.from_dag(DAG_FILENAME)
        handle = default_condor.submit(dag)
        assert handle.wait(condition=ClusterState.all_complete, timeout=TIMEOUT)

    return case_dir

#===========================================================================================
class TestDAGManTrackJobTransfers:
    def test_node_states(self, replayed_dag, expected_states, reported_states):
        status_ads, _ = replayed_dag
        found = {}
        for ad in status_ads:
            if ad.get("MyType") == "NodeStatus":
                # Every queued job must be in exactly one state
                counts = {s: ad[f"JobProcs{s}"] for s in STATES if f"JobProcs{s}" in ad}
                assert list(counts) == reported_states
                assert sum(counts.values()) == ad["JobProcsQueued"]
                found[ad["Node"]] = next((s for s, count in counts.items() if count == 1), None)

        assert found == expected_states

    def test_dag_status_totals(self, replayed_dag, expected_totals):
        status_ads, _ = replayed_dag
        dag_ad = next(ad for ad in status_ads if ad.get("MyType") == "DagStatus")
        assert {s: dag_ad[f"JobProcs{s}"] for s in STATES if f"JobProcs{s}" in dag_ad} == expected_totals

    def test_job_ad_totals(self, replayed_dag, expected_totals):
        _, job_ad = replayed_dag
        assert {s: job_ad[f"DAG_Jobs{s}"] for s in STATES if f"DAG_Jobs{s}" in job_ad} == expected_totals

    def test_queued_transfers(self, replayed_dag, tracking):
        status_ads, job_ad = replayed_dag
        dag_ad = next(ad for ad in status_ads if ad.get("MyType") == "DagStatus")
        node_ads = [ad for ad in status_ads if ad.get("MyType") == "NodeStatus"]
        if tracking:
            assert {ad["Node"] for ad in node_ads if ad["JobProcsTransferQueued"] == 1} == QUEUED_NODES
            assert dag_ad["JobProcsTransferQueued"] == len(QUEUED_NODES)
            assert job_ad["DAG_JobsTransferQueued"] == len(QUEUED_NODES)
        else:
            assert all("JobProcsTransferQueued" not in ad for ad in node_ads + [dag_ad])
            assert "DAG_JobsTransferQueued" not in job_ad

    def test_throttled_idle_count(self, replayed_dag, test_dir, tracking, expected_totals):
        """Only idle and held jobs count towards MaxIdle (not jobs transferring files)"""
        out = (test_dir / f"replay-{tracking}" / f"{DAG_FILENAME}.dagman.out").read_text()
        idle_counts = re.findall(r"Number of idle job procs: (-?\d+)", out)
        assert idle_counts
        assert int(idle_counts[-1]) == expected_totals["Idle"] + expected_totals["Held"]

    def test_no_count_warnings(self, replayed_dag, test_dir, tracking):
        """Internal idle count (used for MaxIdle) must agree with the counted states"""
        out = (test_dir / f"replay-{tracking}" / f"{DAG_FILENAME}.dagman.out").read_text()
        assert "is not equivalent to" not in out
        assert "are not equivalent to" not in out
        assert "unexpected job state" not in out

    def test_nodes_log_events(self, completed_dag_dir, tracking):
        with htcondor.JobEventLog(str(completed_dag_dir / f"{DAG_FILENAME}.nodes.log")) as log:
            types = [event.type for event in log.events(stop_after=0)]

        assert htcondor.JobEventType.JOB_TERMINATED in types
        assert (htcondor.JobEventType.FILE_TRANSFER in types) == tracking

    def test_jobstate_log_has_no_transfer_events(self, completed_dag_dir):
        contents = (completed_dag_dir / JOBSTATE_FILENAME).read_text()
        assert "JOB_TERMINATED" in contents
        assert "FILE_TRANSFER" not in contents
