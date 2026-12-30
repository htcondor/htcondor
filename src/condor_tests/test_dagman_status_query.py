#!/usr/bin/env pytest

#   test_dagman_status_query.py
#
#   Verifies information about a running DAG can be queried directly from DAGMan via
#   htcondor2.DAGMan.status(): the entire DAG, specific/all nodes, all nodes in specific
#   categories, and combinations of them. Node jobs can never match a slot so the DAG never progresses.

import time

from ornithology import *
import htcondor2 as htcondor
import pytest

DAG_FILENAME = "test.dag"
TIMEOUT = 300 # Only reached on failure

CATEGORY_ATTR = "DAGManNodeCategory"

# NodeStatus codes, per docs/automated-workflows/dagman-information-files.rst
STATUS_NOT_READY = 0
STATUS_READY = 1
STATUS_SUBMITTED = 3

# Node -> category
# Note: Node names are case-sensitive (D and d)
NODES = {"A": "Red", "B": "Red", "C": "Blue", "D": None, "d": None, "E": "Green", "F": "Green", "LAST": "Red"}
NUM_QUEUED = len(NODES) - 2 # All but LAST and either E or F (throttled by category)

@action
def dagman(default_condor, test_dir, path_to_python):
    with ChangeDir(test_dir):
        with open(DAG_FILENAME, "w") as f:
            for name, category in NODES.items():
                f.write(f"JOB {name} {{\n    executable = {path_to_python}\n    transfer_executable = False\n"
                        "    arguments = --version\n    requirements = False\n}\n")
                if category is not None:
                    f.write(f"CATEGORY {name} {category}\n")
            f.write("MAXJOBS Red 5\nMAXJOBS Green 1\nRETRY A 2\nPARENT A B CHILD LAST\n")

        with default_condor.use_config():
            dag = htcondor.Submit.from_dag(DAG_FILENAME)
        handle = default_condor.submit(dag)

    try:
        with default_condor.use_config():
            client = htcondor.DAGMan(handle.clusterid)
            result = None
            deadline = time.time() + TIMEOUT
            while time.time() < deadline:
                result = client.status()
                if not isinstance(result, str) and result["DAG_JobsIdle"] == NUM_QUEUED:
                    break
                time.sleep(1)
            else:
                assert False, f"DAG never reached the expected state: {result}"
            yield client
    finally:
        handle.remove()

def throttled_node(dagman) -> dict:
    # Only one of these nodes can be submitted at a time
    ready = [ad for ad in dagman.status(nodes=["E", "F"])["Nodes"].values() if ad["NodeStatusName"] == "READY"]
    assert len(ready) == 1
    return ready[0]

#===========================================================================================
class TestDAGManStatusQuery:
    def test_dag(self, dagman):
        for result in [dagman.status(), dagman.status(dag=True)]:
            assert result["DAG_NodesTotal"] == len(NODES)
            assert result["DAG_NodesJoin"] == 0
            assert result["DAG_NodesQueued"] == NUM_QUEUED
            assert result["DAG_NodesUnready"] == 1
            assert result["DAG_NodesReady"] == 1
            assert "DAG_Paused" not in result # Only set when paused
            assert result["DAG_JobsSubmitted"] == NUM_QUEUED
            assert result["DAG_JobsIdle"] == NUM_QUEUED
            assert result["DAG_JobsHeld"] == 0
            for attr in ["Nodes", "Result", "Trusted", "Secret"]:
                assert attr not in result

    def test_all_nodes(self, dagman):
        result = dagman.status(nodes=True)
        assert "DAG_NodesTotal" not in result
        assert "UnknownNodes" not in result
        nodes = result["Nodes"]
        assert list(nodes) == list(NODES)
        throttled = throttled_node(dagman)["Node"]
        for name, ad in nodes.items():
            queued = 0 if name in ["LAST", throttled] else 1
            status, status_name = (STATUS_SUBMITTED, "SUBMITTED")
            if name == "LAST":
                status, status_name = (STATUS_NOT_READY, "NOT_READY")
            elif name == throttled:
                status, status_name = (STATUS_READY, "READY")
            assert ad["Node"] == name
            assert ad["NodeStatus"] == status
            assert ad["NodeStatusName"] == status_name
            assert ad.get("WaitingParents") == (2 if name == "LAST" else None) # Only set when waiting
            assert ("WaitReason" in ad) != bool(queued)
            assert ad["JobProcsQueued"] == queued
            assert ad["JobProcsIdle"] == queued
            assert ad["NodeType"] == "JOB"
            assert ad.get(CATEGORY_ATTR) == NODES[name]
            # Only set for nodes with retries
            assert ad.get("RetryCount") == (0 if name == "A" else None)
            assert ad.get("RetryMax") == (2 if name == "A" else None)
            assert ("ClusterId" in ad) == bool(queued)
            assert ("LastEventTime" in ad) == bool(queued)
            assert "ReturnValue" not in ad # No node has finished
        # Every submitted node has its own job
        assert len({ad["ClusterId"] for ad in nodes.values() if "ClusterId" in ad}) == NUM_QUEUED

    @pytest.mark.parametrize("request_names, expected", [
        ("B", ["B"]),
        (["B"], ["B"]),
        (["D", "A"], ["D", "A"]),
        (["d", "D"], ["d", "D"]),
        (("LAST",), ["LAST"]),
        ((name for name in ["D", "A"]), ["D", "A"]),
        ([], []),
    ])
    def test_specific_nodes(self, dagman, request_names, expected):
        result = dagman.status(nodes=request_names)
        assert "DAG_NodesTotal" not in result
        assert list(result["Nodes"]) == expected

    @pytest.mark.parametrize("request_names, expected", [
        ("Red", ["A", "B", "LAST"]),
        (["Blue"], ["C"]),
        (["Blue", "Red"], ["C", "A", "B", "LAST"]),
    ])
    def test_categories(self, dagman, request_names, expected):
        result = dagman.status(categories=request_names)
        assert "DAG_NodesTotal" not in result
        assert "UnknownCategories" not in result
        assert list(result["Nodes"]) == expected
        for ad in result["Nodes"].values():
            assert ad[CATEGORY_ATTR] == NODES[ad["Node"]]

    def test_combination(self, dagman):
        result = dagman.status(dag=True, nodes=["D", "B"], categories=["Red"])
        assert result["DAG_NodesTotal"] == len(NODES)
        assert list(result["Nodes"]) == ["D", "B", "A", "LAST"]

    def test_wait_reason(self, dagman):
        assert dagman.status(nodes="LAST")["Nodes"]["LAST"]["WaitReason"] == "Waiting on 2 parents"
        assert throttled_node(dagman)["WaitReason"] == "Category Green limit (1) reached"

    def test_paused(self, dagman):
        success, msg = dagman.halt(pause=True)
        assert success, msg
        try:
            assert dagman.status()["DAG_Paused"] is True
            assert throttled_node(dagman)["WaitReason"] == "DAG is paused"
        finally:
            success, msg = dagman.resume()
        assert success, msg
        assert "DAG_Paused" not in dagman.status()

    def test_throttles(self, dagman):
        original = dagman.status()["DAGMan_MaxJobs"]
        assert not isinstance(dagman.throttle(max_nodes=NUM_QUEUED), str)
        try:
            assert dagman.status()["DAGMan_MaxJobs"] == NUM_QUEUED
            assert throttled_node(dagman)["WaitReason"] == f"MaxJobs limit ({NUM_QUEUED}) reached"
        finally:
            dagman.throttle(max_nodes=original)
        assert dagman.status()["DAGMan_MaxJobs"] == original

    def test_unknown_names(self, dagman):
        result = dagman.status(nodes=["DNE", "A", "DNE2", "DNE", "A"], categories=["Nope", "Blue"])
        assert list(result["Nodes"]) == ["A", "C"]
        assert result["UnknownNodes"] == ["DNE", "DNE2"]
        assert result["UnknownCategories"] == ["Nope"]

    def test_invalid_names(self, dagman):
        with pytest.raises(TypeError):
            dagman.status(nodes=[1, 2])
        for names in ["A,B", ["A,B"]]:
            with pytest.raises(ValueError):
                dagman.status(nodes=names)
            with pytest.raises(ValueError):
                dagman.status(categories=names)

#===========================================================================================
# Situations where DAGMan's internal state needs to be translated for users
EDGE_DAG_FILENAME = "edge.dag"
EDGE_FILES = {
    "exit.py": "import sys\nsys.exit(int(sys.argv[1]))\n",
    "post.py": """
import os, time
deadline = time.time() + 300
while not os.path.exists("post.go") and time.time() < deadline:
    time.sleep(0.1)
open("post.done", "w").close()
""",
    # Fail nodes on first submit failure
    "dagman.config": "DAGMAN_MAX_JOB_SUBMIT_ATTEMPTS = 1\n",
}

def wait_for(condition, msg):
    deadline = time.time() + TIMEOUT
    while time.time() < deadline:
        if condition():
            return
        time.sleep(1)
    assert False, msg

@action
def edge_dagman(default_condor, test_dir, path_to_python):
    def node(cmd, name, submit):
        return f"{cmd} {name} {{\n    executable = {path_to_python}\n    transfer_executable = False\n{submit}}}\n"

    never_runs = "    arguments = --version\n    requirements = False\n"
    def exits(code):
        return f"    universe = local\n    arguments = exit.py {code}\n"

    dag_dir = test_dir / "edge"
    dag_dir.mkdir()
    with ChangeDir(dag_dir):
        for name, contents in EDGE_FILES.items():
            with open(name, "w") as f:
                f.write(contents)
        with open("splice.dag", "w") as f:
            for name in ["P1", "P2", "KID1", "KID2"]:
                f.write(node("JOB", name, never_runs))
            f.write("PARENT P1 P2 CHILD KID1 KID2\n")
        with open(EDGE_DAG_FILENAME, "w") as f:
            f.write("CONFIG dagman.config\n")
            f.write(node("SERVICE", "MONITOR", never_runs))
            # Multiple parents with multiple children makes an internal join node
            for name in ["P1", "P2", "P3", "KID1", "KID2"]:
                f.write(node("JOB", name, never_runs))
            f.write("PARENT P1 P2 P3 CHILD KID1 KID2\n")
            f.write("PARENT P1 CHILD KID1\n")
            # Also has a join node
            f.write("SPLICE S splice.dag\n")
            # PRE script succeeds, but the job can't be submitted
            f.write("JOB BAD does_not_exist.sub\n")
            f.write(f"SCRIPT PRE BAD {path_to_python} exit.py 0\n")
            # Job fails, and then PRE script is deferred for the retry
            f.write(node("JOB", "RETRIED", exits(1)))
            f.write(f"SCRIPT DEFER 1 3600 PRE RETRIED {path_to_python} exit.py $RETRY\nRETRY RETRIED 1\n")
            # POST script runs until told to stop
            f.write(node("JOB", "POST", exits(0)))
            f.write(f"SCRIPT POST POST {path_to_python} post.py\n")
            # Nodes marked as DONE that never run (rescue files use the DONE command)
            f.write("JOB DONE_INLINE does_not_exist.sub DONE\n")
            f.write("JOB DONE_CMD does_not_exist.sub\nDONE DONE_CMD\n")

        with default_condor.use_config():
            dag = htcondor.Submit.from_dag(EDGE_DAG_FILENAME)
        handle = default_condor.submit(dag)

    try:
        with default_condor.use_config():
            client = htcondor.DAGMan(handle.clusterid)
            expected = {"MONITOR": "SUBMITTED", "P1": "SUBMITTED", "P2": "SUBMITTED", "P3": "SUBMITTED",
                        "BAD": "ERROR", "RETRIED": "PRERUN", "POST": "POSTRUN"}
            state = {}
            def ready():
                result = client.status(nodes=expected)
                if isinstance(result, str):
                    return False
                state.update({name: ad["NodeStatusName"] for name, ad in result["Nodes"].items()})
                # RETRIED also has a PRE script for the first attempt
                return state == expected and "deferred" in result["Nodes"]["RETRIED"].get("WaitReason", "")
            wait_for(ready, f"DAG never reached the expected state: {state}")
            yield client, dag_dir
    finally:
        (dag_dir / "post.go").touch() # Don't leave script running
        handle.remove()

class TestDAGManStatusQueryEdgeCases:
    def test_service_node(self, edge_dagman):
        client, _ = edge_dagman
        nodes = client.status(nodes=True)["Nodes"]
        assert nodes["MONITOR"]["NodeType"] == "SERVICE"

    @pytest.mark.parametrize("name, parents", [
        ("KID1", 2), # Join node and P1 directly
        ("KID2", 1), # Join node only (not the 3 parents it joins)
    ])
    def test_join_node(self, edge_dagman, name, parents):
        client, _ = edge_dagman
        ad = client.status(nodes=name)["Nodes"][name]
        assert ad["WaitingParents"] == parents
        assert ad["WaitReason"] == f"Waiting on {parents} parent{'' if parents == 1 else 's'}"

    def test_num_join_nodes(self, edge_dagman):
        client, _ = edge_dagman
        assert client.status()["DAG_NodesJoin"] == 2 # One in the DAG and one in the splice

    def test_submit_failure(self, edge_dagman):
        client, _ = edge_dagman
        ad = client.status(nodes="BAD")["Nodes"]["BAD"]
        assert ad["ErrorMsg"] == "Job submit failed"
        assert "ReturnValue" not in ad
        assert "ClusterId" not in ad

    @pytest.mark.parametrize("name", ["DONE_INLINE", "DONE_CMD"])
    def test_marked_done(self, edge_dagman, name):
        client, _ = edge_dagman
        ad = client.status(nodes=name)["Nodes"][name]
        assert ad["NodeStatusName"] == "DONE"
        assert "ReturnValue" not in ad

    def test_retry(self, edge_dagman):
        client, _ = edge_dagman
        ad = client.status(nodes="RETRIED")["Nodes"]["RETRIED"]
        assert ad["RetryCount"] == 1
        assert ad["WaitReason"].startswith("PRE script deferred for ")
        assert "ClusterId" not in ad # Of the previous attempt

    def test_finished_script(self, edge_dagman):
        client, dag_dir = edge_dagman
        # Running
        ad = client.status(nodes="POST")["Nodes"]["POST"]
        assert "WaitReason" not in ad
        assert ad["ClusterId"] > 0

        # Finished, but DAGMan doesn't read the event while paused
        success, msg = client.halt(pause=True)
        assert success, msg
        try:
            (dag_dir / "post.go").touch()
            wait_for((dag_dir / "post.done").exists, "POST script never finished")
            time.sleep(2) # Let DAGMan reap the script
            ad = client.status(nodes="POST")["Nodes"]["POST"]
            assert ad["NodeStatusName"] == "POSTRUN"
            assert "WaitReason" not in ad
        finally:
            success, msg = client.resume()
        assert success, msg
