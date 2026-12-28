#!/usr/bin/env pytest

# This test (test_dagman_recovery_fake_ids.py) verifies that DAGMan does not
# reuse fake job IDs after running in recovery mode.
#
# DAGMan writes events with fake job IDs (0.2147483647.N) for NOOP nodes and
# for nodes skipped via PRE_SKIP. All of these IDs come from one counter. When
# DAGMan recovers, it must restart that counter after the largest fake ID
# already in the nodes log. It used to count only NOOP submit events, so a log
# holding only PRE_SKIP events restarted the counter at zero. The next NOOP or
# PRE_SKIP node then reused an ID belonging to another node, which tripped an
# ASSERT in Dag::LogEventNodeLookup(). DAGMan then failed on every restart.
#
# The test hand writes the nodes log of an earlier run in which nodes A and B
# were skipped via PRE_SKIP (fake IDs 1 and 2), then runs the DAG in recovery
# mode. Nodes C (PRE_SKIP) and D (NOOP) must get new, unused fake IDs, as must
# the NOOP join node DAGMan adds for "PARENT A B CHILD C D".
#
# No node job ever runs, and the PRE script is a Python script run by the
# Python interpreter running this test, so it works on every platform.

from ornithology import *
import htcondor2 as htcondor
import re

NOOP_PROC = 2147483647
DAG_FILE = "recovery_fake_ids.dag"

# Nodes skipped via PRE_SKIP in the earlier run, by fake ID
PREVIOUS_RUN = {1: "A", 2: "B"}
SKIP_CODE = 3

#--------------------------------------------------------------------------
@action
def pre_script(test_dir):
    path = test_dir / "pre_skip.py"
    path.write_text("import sys\nsys.exit(int(sys.argv[1]))\n")
    return path


#--------------------------------------------------------------------------
@action
def submit_file(test_dir, path_to_sleep):
    path = test_dir / "job.sub"
    path.write_text(f"""
executable = {path_to_sleep}
arguments  = 0
log        = job.log
queue
""")
    return path


#--------------------------------------------------------------------------
@action
def dag_file(test_dir, submit_file, path_to_python, pre_script):
    path = test_dir / DAG_FILE
    path.write_text(f"""
JOB A {submit_file}
JOB B {submit_file}
JOB C {submit_file}
JOB D {submit_file} NOOP

SCRIPT PRE A {path_to_python} {pre_script} {SKIP_CODE}
SCRIPT PRE B {path_to_python} {pre_script} {SKIP_CODE}
SCRIPT PRE C {path_to_python} {pre_script} {SKIP_CODE}

PRE_SKIP A {SKIP_CODE}
PRE_SKIP B {SKIP_CODE}
PRE_SKIP C {SKIP_CODE}

PARENT A B CHILD C D
""")

    # The nodes log of an earlier run that was interrupted after A and B
    # were skipped, holding only PRE_SKIP events.
    events = []
    for fake_id, node in PREVIOUS_RUN.items():
        events.append(
            f"034 (000.{NOOP_PROC}.{fake_id:03d}) 2026-01-01 00:00:00 PRE script return value is PRE_SKIP value\n"
            f"    DAG Node: {node}\n"
            "...\n"
        )
    (test_dir / f"{DAG_FILE}.nodes.log").write_text("".join(events))

    return path


#--------------------------------------------------------------------------
@action
def recovery_dag(default_condor, dag_file):
    dag = htcondor.Submit.from_dag(str(dag_file), {"DoRecovery": True})
    dagman_job = default_condor.submit(dag)

    completed = dagman_job.wait(condition=ClusterState.all_complete, timeout=120)
    if not completed:
        # Without the fix DAGMan fails and the schedd restarts it, forever
        default_condor.get_local_schedd().act(htcondor.JobAction.Remove, f"ClusterId == {dagman_job.clusterid}")

    return (dagman_job, completed)


#--------------------------------------------------------------------------
@action
def dagman_exit_code(default_condor, recovery_dag):
    dagman_job, completed = recovery_dag
    if not completed:
        return None

    with default_condor.use_config():
        ads = htcondor.Schedd().history(f"ClusterId == {dagman_job.clusterid}", projection=["ExitCode"], match=1)
        for ad in ads:
            return ad.get("ExitCode")
    return None


#--------------------------------------------------------------------------
@action
def fake_ids(test_dir, recovery_dag):
    """Map each fake ID found in the nodes log to the set of nodes using it"""
    text = (test_dir / f"{DAG_FILE}.nodes.log").read_text()
    pattern = re.compile(r"^(000|034) \(0+\." + str(NOOP_PROC) + r"\.(\d+)\).*\n\s+DAG Node: (\S+)", re.MULTILINE)

    ids = {}
    for _event, fake_id, node in pattern.findall(text):
        ids.setdefault(int(fake_id), set()).add(node)
    return ids


#==========================================================================
class TestDAGManRecoveryFakeIDs:
    def test_dag_completes(self, recovery_dag):
        _job, completed = recovery_dag
        assert completed, "DAGMan did not finish (it likely failed and was restarted)"

    def test_dagman_exit_code(self, dagman_exit_code):
        assert dagman_exit_code == 0

    def test_no_assertion(self, test_dir, recovery_dag):
        with open(test_dir / f"{DAG_FILE}.dagman.out", "r") as f:
            for line in f:
                assert "Assertion ERROR" not in line, line

    def test_fake_ids_are_unique(self, fake_ids):
        for fake_id, nodes in fake_ids.items():
            assert len(nodes) == 1, f"Fake ID {fake_id} was used by more than one node: {sorted(nodes)}"

    def test_new_fake_ids_follow_previous_run(self, fake_ids):
        node_ids = {next(iter(nodes)): fake_id for fake_id, nodes in fake_ids.items()}
        # Earlier run's IDs are unchanged
        for fake_id, node in PREVIOUS_RUN.items():
            assert node_ids.get(node) == fake_id
        # C (PRE_SKIP) and D (NOOP) got new IDs after the largest earlier one
        for node in ("C", "D"):
            assert node in node_ids, f"No fake ID event found for node {node}"
            assert node_ids[node] > max(PREVIOUS_RUN), f"Node {node} reused fake ID {node_ids[node]}"
