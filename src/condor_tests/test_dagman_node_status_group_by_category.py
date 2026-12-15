#!/usr/bin/env pytest

#   test_dagman_node_status_group_by_category.py
#
#   Verifies DAGMan's NODE_STATUS_FILE GROUP-BY CATEGORY option:
#     1. Per-node NodeStatus ads are replaced by one CategoryStatus summary ad
#        per category (including categories only referenced by MAXJOBS) plus
#        one summary ad for nodes not assigned to any category
#     2. Every summary ad carries every counter (zero when no node is in that state)
#     3. Splice local categories are scoped (S+cat) and global (+cat) categories
#        are merged across splices
#     3b. Splice heavy DAG: nested splices (S+T+cat), MAXJOBS set within splices
#         propagates up, higher level MAXJOBS overrides splice values (both for
#         global categories and splice local categories referenced by scoped name),
#         and categories only existing within a splice are lifted into the parent
#     4. A DAG with no categories still reports its nodes (uncategorized summary)
#     5. Status file is produced and parseable (CLASSAD format)
#     6. Node jobs are submitted with My.DAGManNodeCategory set to the node's category
#     7. A running DAG with nodes in every interesting state (done, failed, futile,
#        pre script, post script, held, idle, running, unready, throttled ready)
#        is aggregated into the correct per-category counters

import os
import sys
import time
from shutil import rmtree

from ornithology import *
import htcondor2 as htcondor
import classad2

DAG_FILENAME = "test.dag"
SPLICE_FILENAME = "splice.dag"
INNER_SPLICE_FILENAME = "inner.dag"
STATUS_FILENAME = "status.out"
TIMEOUT = 120

# NodeStatus/DagStatus codes, per docs/automated-workflows/dagman-information-files.rst
STATUS_DONE = 5

# Every counter that must exist in a CategoryStatus ad
SUMMARY_COUNTERS = [
    "NodesTotal", "NodesDone", "NodesPre", "NodesQueued", "NodesPost", "NodesReady",
    "NodesUnready", "NodesFutile", "NodesFailed", "JobProcsSubmitted", "JobProcsQueued",
    "JobProcsRunning", "JobProcsIdle", "JobProcsHeld", "JobProcsCompleted", "JobProcsFailed",
]

CATEGORY_ATTR = "DAGManNodeCategory"

#-----------------------------------------------------------------------------------------
def inline_job(name: str, path_to_sleep: str) -> str:
    return f"""
JOB {name} {{
    executable = {path_to_sleep}
    arguments  = 0
    universe   = local
    log        = node.log
    queue
}}
"""

class Layout:
    """Which DAG layout to write for a case"""
    BASIC = "BASIC"          # Main DAG categories + one splice (local & global category)
    SPLICES = "SPLICES"      # Nested splices with MAXJOBS at multiple levels
    NO_CATEGORIES = "NONE"   # No categories at all

class GroupByCase:
    def __init__(self, layout: str, expected: dict, remaining: int, total: int, job_categories: dict = None):
        self.layout = layout
        self.expected = expected             # category name -> (NodesTotal, MaxNodesQueued or None)
        self.remaining = remaining           # Expected NodesTotal of the uncategorized summary ad
        self.total = total                   # Expected DagStatus NodesTotal
        self.job_categories = job_categories # DAGNodeName -> expected DAGManNodeCategory (None = unset)

CATEGORY_EXPECTED = {
    "cat-a": (2, 1),
    "cat-b": (1, None),
    "cat-empty": (0, 3),       # Only referenced by MAXJOBS
    "S+local-cat": (1, None),  # Splice local category gets splice scope prefix
    "+global": (2, 5),         # Global category shared between main DAG and splice
}

JOB_CATEGORIES_EXPECTED = {
    "A": "cat-a",
    "B": "cat-a",
    "C": "cat-b",
    "D": None,
    "E": "+global",
    "S+X": "S+local-cat",
    "S+Y": "+global",
}

# Splice focused layout (see write_splice_layout for the DAG files):
#   main DAG:  M1 (+shared), M2 (no category), SPLICE S
#              MAXJOBS +shared 4            -> overrides splice value of 2
#              MAXJOBS S+outer-local 7      -> parent sets limit on splice local category
#   S:         O1 (outer-local), O2 (+shared), O3 (outer-only), SPLICE T
#              MAXJOBS +shared 2
#              MAXJOBS outer-only 3         -> category only exists in splice
#   S+T:       I1 (inner-local), I2 (+shared), I3 (no category)
#              MAXJOBS inner-local 1        -> nested splice limit propagates to top
SPLICE_CATEGORY_EXPECTED = {
    "+shared": (3, 4),
    "S+outer-local": (1, 7),
    "S+outer-only": (1, 3),
    "S+T+inner-local": (1, 1),
}

SPLICE_JOB_CATEGORIES_EXPECTED = {
    "M1": "+shared",
    "M2": None,
    "S+O1": "S+outer-local",
    "S+O2": "+shared",
    "S+O3": "S+outer-only",
    "S+T+I1": "S+T+inner-local",
    "S+T+I2": "+shared",
    "S+T+I3": None,
}

TEST_CASES = {
    "CATEGORIES": GroupByCase(Layout.BASIC, CATEGORY_EXPECTED, 1, 7, JOB_CATEGORIES_EXPECTED),
    "SPLICES": GroupByCase(Layout.SPLICES, SPLICE_CATEGORY_EXPECTED, 2, 8, SPLICE_JOB_CATEGORIES_EXPECTED),
    # Regression: grouping a DAG without any categories must still report its nodes
    "NO_CATEGORIES": GroupByCase(Layout.NO_CATEGORIES, {}, 2, 2),
}

#-----------------------------------------------------------------------------------------
def write_splice_layout(path_to_sleep: str) -> str:
    inner = "".join(inline_job(n, path_to_sleep) for n in ["I1", "I2", "I3"])
    inner += """
CATEGORY I1 inner-local
CATEGORY I2 +shared
MAXJOBS inner-local 1
"""
    with open(INNER_SPLICE_FILENAME, "w") as f:
        f.write(inner)

    outer = "".join(inline_job(n, path_to_sleep) for n in ["O1", "O2", "O3"])
    outer += f"""
SPLICE T {INNER_SPLICE_FILENAME}
CATEGORY O1 outer-local
CATEGORY O2 +shared
CATEGORY O3 outer-only
MAXJOBS +shared 2
MAXJOBS outer-only 3
"""
    with open(SPLICE_FILENAME, "w") as f:
        f.write(outer)

    contents = "".join(inline_job(n, path_to_sleep) for n in ["M1", "M2"])
    contents += f"""
SPLICE S {SPLICE_FILENAME}
PARENT M1 CHILD S
CATEGORY M1 +shared
MAXJOBS +shared 4
MAXJOBS S+outer-local 7
"""
    return contents

def write_dag_files(case: GroupByCase, path_to_sleep: str) -> str:
    if case.layout == Layout.SPLICES:
        contents = write_splice_layout(path_to_sleep)
    elif case.layout == Layout.BASIC:
        splice = inline_job("X", path_to_sleep) + inline_job("Y", path_to_sleep) + """
CATEGORY X local-cat
CATEGORY Y +global
"""
        with open(SPLICE_FILENAME, "w") as f:
            f.write(splice)

        contents = "".join(inline_job(n, path_to_sleep) for n in ["A", "B", "C", "D", "E"])
        contents += f"""
SPLICE S {SPLICE_FILENAME}
PARENT A CHILD B
CATEGORY A cat-a
CATEGORY B cat-a
CATEGORY C cat-b
CATEGORY E +global
MAXJOBS cat-a 1
MAXJOBS cat-empty 3
MAXJOBS +global 5
"""
    else:
        contents = inline_job("A", path_to_sleep) + inline_job("B", path_to_sleep) + "PARENT A CHILD B\n"

    contents += f"NODE_STATUS_FILE {STATUS_FILENAME} 1 ALWAYS-UPDATE GROUP-BY CATEGORY\n"

    with open(DAG_FILENAME, "w") as f:
        f.write(contents)

    return DAG_FILENAME

#-----------------------------------------------------------------------------------------
def read_status_ads(path):
    with open(path, "r") as f:
        return list(classad2.parseAds(f))

#-----------------------------------------------------------------------------------------
@action
def run_dags(default_condor, test_dir, path_to_sleep):
    assert path_to_sleep is not None

    handles = dict()

    for name, case in TEST_CASES.items():
        case_dir = test_dir / name
        if case_dir.exists():
            rmtree(case_dir)
        os.mkdir(case_dir)

        with ChangeDir(name):
            dag_file = write_dag_files(case, path_to_sleep)

            with default_condor.use_config():
                dag = htcondor.Submit.from_dag(dag_file)

            handles[name] = default_condor.submit(dag)

    yield handles

#-----------------------------------------------------------------------------------------
@action(params={name: name for name in TEST_CASES})
def group_case_name(request) -> str:
    return request.param

@action
def group_case(group_case_name) -> GroupByCase:
    return TEST_CASES[group_case_name]

@action
def dag_handle(group_case_name, run_dags):
    handle = run_dags[group_case_name]
    assert handle.wait(condition=ClusterState.all_complete, timeout=TIMEOUT)
    return handle

@action
def status_ads(group_case_name, group_case, dag_handle):
    with ChangeDir(group_case_name):
        ads = read_status_ads(STATUS_FILENAME)

    by_type = {}
    for ad in ads:
        by_type.setdefault(ad.get("MyType"), []).append(ad)

    return by_type

@action
def category_ads(status_ads):
    """Split CategoryStatus ads into (named category ads, uncategorized ads)"""
    named = {}
    uncategorized = []
    for ad in status_ads.get("CategoryStatus", []):
        if CATEGORY_ATTR in ad:
            assert ad[CATEGORY_ATTR] not in named, f"Duplicate summary ad for category {ad[CATEGORY_ATTR]}"
            named[ad[CATEGORY_ATTR]] = ad
        else:
            uncategorized.append(ad)
    return named, uncategorized

#===========================================================================================
class TestDAGManNodeStatusGroupByCategory:
    def test_dag_status_and_end_ads(self, status_ads, group_case):
        assert len(status_ads.get("DagStatus", [])) == 1
        assert len(status_ads.get("StatusEnd", [])) == 1

        dag_ad = status_ads["DagStatus"][0]
        assert dag_ad["DagStatus"] == STATUS_DONE
        assert dag_ad["NodesTotal"] == group_case.total
        assert dag_ad["NodesDone"] == group_case.total
        assert dag_ad["NodesFailed"] == 0

    def test_no_per_node_ads(self, status_ads):
        # Grouping replaces per-node NodeStatus ads with summaries
        assert "NodeStatus" not in status_ads

    def test_all_summary_counters_present(self, status_ads):
        ads = status_ads.get("CategoryStatus", [])
        assert len(ads) > 0
        for ad in ads:
            for attr in SUMMARY_COUNTERS:
                assert attr in ad, f"CategoryStatus ad missing {attr}: {ad}"

    def test_category_summaries(self, category_ads, group_case):
        named, _ = category_ads
        assert set(named.keys()) == set(group_case.expected.keys())

        for name, (total, limit) in group_case.expected.items():
            ad = named[name]
            assert ad["NodesTotal"] == total
            assert ad["NodesDone"] == total
            assert ad["NodesFailed"] == 0
            if limit is None:
                assert "MaxNodesQueued" not in ad
            else:
                assert ad["MaxNodesQueued"] == limit

    def test_uncategorized_summary(self, category_ads, group_case):
        _, uncategorized = category_ads
        assert len(uncategorized) == 1

        ad = uncategorized[0]
        assert ad["NodesTotal"] == group_case.remaining
        assert ad["NodesDone"] == group_case.remaining

    def test_summaries_account_for_all_nodes(self, status_ads, group_case):
        summed = sum(ad["NodesTotal"] for ad in status_ads.get("CategoryStatus", []))
        assert summed == status_ads["DagStatus"][0]["NodesTotal"] == group_case.total

    def test_node_job_category_attr(self, default_condor, group_case, dag_handle):
        if group_case.job_categories is None:
            return

        schedd = default_condor.get_local_schedd()

        # Wait 45 seconds for all history records
        ads = []
        start = time.time()
        while time.time() - start <= 45:
            ads = schedd.history(
                constraint=f"DAGManJobId == {dag_handle.clusterid}",
                projection=["DAGNodeName", CATEGORY_ATTR],
            )

            # Expected number of ads found so break and verify results
            if len(ads) == len(group_case.job_categories):
                break

        found = {ad["DAGNodeName"]: ad.get(CATEGORY_ATTR) for ad in ads}
        assert found == group_case.job_categories


#===========================================================================================
# All interesting states: one category per node state so each summary can be
# checked exactly. The DAG never completes on its own; the status file is polled
# until DAGMan reports every state at once, then the DAG is removed.
ALL_STATES_DIR = "ALL_STATES"
LONG_SLEEP = 600

# category -> expected non-zero counters (every other counter must be 0)
ALL_STATES_EXPECTED = {
    "cat-done":    {"NodesTotal": 1, "NodesDone": 1, "JobProcsSubmitted": 1, "JobProcsCompleted": 1},
    "cat-failed":  {"NodesTotal": 1, "NodesFailed": 1, "JobProcsSubmitted": 1, "JobProcsFailed": 1},
    "cat-futile":  {"NodesTotal": 1, "NodesFutile": 1},
    "cat-pre":     {"NodesTotal": 1, "NodesPre": 1},
    "cat-post":    {"NodesTotal": 1, "NodesPost": 1, "JobProcsSubmitted": 1, "JobProcsCompleted": 1},
    "cat-held":    {"NodesTotal": 1, "NodesQueued": 1, "JobProcsSubmitted": 1, "JobProcsQueued": 1, "JobProcsHeld": 1},
    "cat-idle":    {"NodesTotal": 1, "NodesQueued": 1, "JobProcsSubmitted": 1, "JobProcsQueued": 1, "JobProcsIdle": 1},
    "cat-running": {"NodesTotal": 1, "NodesQueued": 1, "JobProcsSubmitted": 1, "JobProcsQueued": 1, "JobProcsRunning": 1},
    "cat-unready": {"NodesTotal": 1, "NodesUnready": 1},
    # MAXJOBS 1 with two runnable nodes: one queued/running, other ready but throttled
    "cat-ready":   {"NodesTotal": 2, "NodesQueued": 1, "NodesReady": 1, "JobProcsSubmitted": 1, "JobProcsQueued": 1, "JobProcsRunning": 1},
}
ALL_STATES_UNCATEGORIZED = {"NodesTotal": 1, "NodesDone": 1, "JobProcsSubmitted": 1, "JobProcsCompleted": 1}

# Node counters that must sum across all summaries to the DagStatus ad values
DAG_CONSISTENT_COUNTERS = ["NodesTotal", "NodesDone", "NodesPre", "NodesPost", "NodesFailed", "NodesFutile"]

def expected_ad_values(nonzero: dict) -> dict:
    return {attr: nonzero.get(attr, 0) for attr in SUMMARY_COUNTERS}

def write_all_states_dag(path_to_sleep: str) -> str:
    # Invoke the sleep script via the python interpreter for all node jobs and scripts
    # rather than executing path_to_sleep directly. On Windows path_to_sleep is a .cmd
    # wrapper (the original .py is removed) that does not propagate python's exit code,
    # but the wrapper is also valid python source
    script_cmd = f"{sys.executable} {path_to_sleep}"

    def job(name, args="0", universe="local", extra=""):
        return f"""
JOB {name} {{
    executable = {sys.executable}
    arguments  = {path_to_sleep} {args}
    universe   = {universe}
    log        = node.log
    {extra}
    queue
}}
"""
    contents = "".join([
        job("DONE"),
        job("UNCATEGORIZED"),
        job("FAILED", args="bad_input"),        # Non-zero exit -> node failure
        job("FUTILE"),                          # Child of FAILED
        job("PRE"),                             # PRE script never finishes
        job("POST"),                            # POST script never finishes
        # Note: submitting with hold = true writes no hold event (DAGMan would see the job
        #       as idle), so hold the job when it exits to get a real ULOG_JOB_HELD event
        job("HELD", extra="on_exit_hold = true"),
        job("IDLE", args=str(LONG_SLEEP), universe="vanilla", extra="requirements = false"),
        job("RUNNING", args=str(LONG_SLEEP)),
        job("UNREADY"),                         # Child of RUNNING
        job("READY1", args=str(LONG_SLEEP)),
        job("READY2", args=str(LONG_SLEEP)),
    ])
    contents += f"""
PARENT FAILED CHILD FUTILE
PARENT RUNNING CHILD UNREADY
SCRIPT PRE PRE {script_cmd} {LONG_SLEEP}
SCRIPT POST POST {script_cmd} {LONG_SLEEP}
CATEGORY DONE cat-done
CATEGORY FAILED cat-failed
CATEGORY FUTILE cat-futile
CATEGORY PRE cat-pre
CATEGORY POST cat-post
CATEGORY HELD cat-held
CATEGORY IDLE cat-idle
CATEGORY RUNNING cat-running
CATEGORY UNREADY cat-unready
CATEGORY READY1 cat-ready
CATEGORY READY2 cat-ready
MAXJOBS cat-ready 1
NODE_STATUS_FILE {STATUS_FILENAME} 1 ALWAYS-UPDATE GROUP-BY CATEGORY
"""
    with open(DAG_FILENAME, "w") as f:
        f.write(contents)
    return DAG_FILENAME

# Counters that define the DAG has settled into its final steady state. Only these
# are polled on so an unexpected value in any other counter fails a specific
# assertion below rather than timing out the wait.
SETTLE_COUNTERS = [
    "NodesTotal", "NodesDone", "NodesPre", "NodesQueued", "NodesPost", "NodesReady",
    "NodesUnready", "NodesFutile", "NodesFailed", "JobProcsRunning", "JobProcsIdle", "JobProcsHeld",
]

def all_states_reached(by_type: dict) -> bool:
    named = {}
    uncategorized = []
    for ad in by_type.get("CategoryStatus", []):
        if CATEGORY_ATTR in ad:
            named[ad[CATEGORY_ATTR]] = ad
        else:
            uncategorized.append(ad)

    if set(named.keys()) != set(ALL_STATES_EXPECTED.keys()) or len(uncategorized) != 1:
        return False

    def settled(ad, nonzero):
        return all(ad.get(attr) == nonzero.get(attr, 0) for attr in SETTLE_COUNTERS)

    if not all(settled(named[name], nonzero) for name, nonzero in ALL_STATES_EXPECTED.items()):
        return False

    return settled(uncategorized[0], ALL_STATES_UNCATEGORIZED)

@action
def all_states_snapshot(default_condor, test_dir, path_to_sleep):
    """Submit the all-states DAG, wait until the status file shows every state, and
    return that snapshot (dict MyType -> [ads]) before removing the DAG"""
    case_dir = test_dir / ALL_STATES_DIR
    if case_dir.exists():
        rmtree(case_dir)
    os.mkdir(case_dir)

    with ChangeDir(ALL_STATES_DIR):
        dag_file = write_all_states_dag(path_to_sleep)
        with default_condor.use_config():
            dag = htcondor.Submit.from_dag(dag_file)
        handle = default_condor.submit(dag)

        snapshot = None
        last_seen = None
        deadline = time.time() + TIMEOUT
        try:
            while time.time() < deadline:
                if os.path.exists(STATUS_FILENAME):
                    by_type = {}
                    for ad in read_status_ads(STATUS_FILENAME):
                        by_type.setdefault(ad.get("MyType"), []).append(ad)
                    last_seen = by_type
                    if all_states_reached(by_type):
                        snapshot = by_type
                        break
                time.sleep(1)
        finally:
            # DAG never completes on its own: remove it (DAGMan cleans up node jobs/scripts)
            handle.remove()

    assert snapshot is not None, f"DAG never reached all states. Last status file contents: {last_seen}"
    return snapshot

class TestDAGManNodeStatusGroupByCategoryAllStates:
    def test_no_per_node_ads(self, all_states_snapshot):
        assert "NodeStatus" not in all_states_snapshot

    def test_category_counters(self, all_states_snapshot):
        named = {ad[CATEGORY_ATTR]: ad for ad in all_states_snapshot["CategoryStatus"] if CATEGORY_ATTR in ad}
        assert set(named.keys()) == set(ALL_STATES_EXPECTED.keys())

        for name, nonzero in ALL_STATES_EXPECTED.items():
            ad = named[name]
            actual = {attr: ad[attr] for attr in SUMMARY_COUNTERS}
            assert actual == expected_ad_values(nonzero), f"Category {name} counters mismatch"

        assert named["cat-ready"]["MaxNodesQueued"] == 1
        for name in ALL_STATES_EXPECTED:
            if name != "cat-ready":
                assert "MaxNodesQueued" not in named[name]

    def test_uncategorized_counters(self, all_states_snapshot):
        uncategorized = [ad for ad in all_states_snapshot["CategoryStatus"] if CATEGORY_ATTR not in ad]
        assert len(uncategorized) == 1

        actual = {attr: uncategorized[0][attr] for attr in SUMMARY_COUNTERS}
        assert actual == expected_ad_values(ALL_STATES_UNCATEGORIZED)

    def test_summaries_match_dag_status(self, all_states_snapshot):
        dag_ad = all_states_snapshot["DagStatus"][0]
        summaries = all_states_snapshot["CategoryStatus"]
        for attr in DAG_CONSISTENT_COUNTERS:
            assert sum(ad[attr] for ad in summaries) == dag_ad[attr], f"{attr} summaries do not sum to DagStatus value"
