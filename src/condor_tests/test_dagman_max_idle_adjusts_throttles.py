#!/usr/bin/env pytest

# Verify a non-default DAGMAN_MAX_JOBS_IDLE only auto-adjusts DAGMAN_MAX_SUBMITS_PER_INTERVAL
# and DAGMAN_USER_LOG_SCAN_INTERVAL when they are not explicitly set (even to the default)

from ornithology import *
import htcondor2

CASES = {
    "UNSET": ("", ["DAGMAN_MAX_SUBMITS_PER_INTERVAL has been changed to 1"]),
    "EXPLICIT": ("DAGMAN_MAX_SUBMITS_PER_INTERVAL = 100\n",
                 ["your DAGMAN_MAX_SUBMITS_PER_INTERVAL setting of 100 may interfere"]),
}

@action(params={name: name for name in CASES})
def dag_case(default_condor, test_dir, path_to_sleep, request):
    dag = test_dir / f"{request.param}.dag"
    conf = test_dir / f"{request.param}.conf"
    conf.write_text("DAGMAN_MAX_JOBS_IDLE = 10\n" + CASES[request.param][0])
    dag.write_text(f"CONFIG {conf}\nJOB A @=desc\nexecutable = {path_to_sleep}\narguments = 0\n@desc\n")
    assert default_condor.submit(htcondor2.Submit.from_dag(str(dag))).wait(condition=ClusterState.all_complete, timeout=120)
    return request.param, (test_dir / f"{dag.name}.dagman.out").read_text()

class TestDAGManMaxIdleAdjustsThrottles:
    def test_adjustment(self, dag_case):
        case, out = dag_case
        for expected in CASES[case][1]:
            assert expected in out
