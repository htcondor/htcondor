#!/usr/bin/env pytest

#
# When a job with OtherJobRemoveRequirements leaves the queue, the schedd
# removes the jobs of the same owner that match it.
#
# To act as several users in a personal condor, we authenticate with CLAIMTOBE
# and choose who we claim to be with SEC_CLAIMTOBE_USER.
#

import logging
import os
import subprocess
import time

from ornithology import Condor, standup, write_file

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

HELD = ["5"]
SUPER = "superuser"
MATCH_ALL = 'My.OtherJobRemoveRequirements = "true"'


@standup
def condor(test_dir):
    with Condor(
        local_dir=test_dir / "condor",
        config={
            # No job in this test needs to run
            "DAEMON_LIST": "MASTER COLLECTOR SCHEDD",
            "SEC_DEFAULT_AUTHENTICATION_METHODS": "FS, CLAIMTOBE",
            "SEC_CLAIMTOBE_INCLUDE_DOMAIN": "FALSE",
            "ALLOW_WRITE": "*",
            "ALLOW_READ": "*",
            "QUEUE_SUPER_USERS": f"$(QUEUE_SUPER_USERS) {SUPER}",
            "PERIODIC_EXPR_INTERVAL": "2",
            "SCHEDD_DEBUG": "D_FULLDEBUG",
        },
    ) as condor:
        yield condor


def run_as(condor, user, *args):
    with condor.use_config():
        env = {
            **os.environ,
            "_CONDOR_SEC_CLIENT_AUTHENTICATION_METHODS": "CLAIMTOBE",
            "_CONDOR_SEC_CLAIMTOBE_USER": user,
        }
        cp = subprocess.run(
            [str(a) for a in args],
            env=env,
            universal_newlines=True,  # Python 3.6 does not have text=
            timeout=60,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
    logger.debug("%s: %s -> %d\n%s", user, args, cp.returncode, cp.stdout)
    return cp


submit_count = 0


def submit(condor, test_dir, user, extra=""):
    """Submit a held job, return its cluster id"""
    global submit_count
    submit_count += 1
    path = test_dir / f"job_{submit_count}.sub"
    write_file(path, f"executable = /bin/sleep\narguments = 1\nhold = true\n{extra}\nqueue\n")
    cp = run_as(condor, user, "condor_submit", "-terse", path)
    assert cp.returncode == 0, cp.stdout
    return int(cp.stdout.strip().splitlines()[-1].split(".")[0])


def query(condor, cluster, attr="JobStatus"):
    cp = run_as(condor, SUPER, "condor_q", "-all", cluster, "-af", attr)
    assert cp.returncode == 0, cp.stdout
    return cp.stdout.split()


def wait_gone(condor, cluster, timeout=60):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if not query(condor, cluster):
            return True
        time.sleep(0.25)
    return False


def rm(condor, user, cluster):
    assert run_as(condor, user, "condor_rm", cluster).returncode == 0
    assert wait_gone(condor, cluster)


class TestOtherJobRemoveRequirements:
    def test_users_are_distinct(self, condor, test_dir):
        # The other tests depend on this
        job = submit(condor, test_dir, "bob")
        assert query(condor, job, "Owner") == ["bob"]
        run_as(condor, "alice", "condor_rm", job)
        assert query(condor, job) == HELD

    def test_trigger_removed(self, condor, test_dir):
        other = submit(condor, test_dir, "bob")
        mine = submit(condor, test_dir, "alice")
        rm(condor, "alice", submit(condor, test_dir, "alice", MATCH_ALL))
        assert wait_gone(condor, mine)
        assert query(condor, other) == HELD

    def test_trigger_completes(self, condor, test_dir):
        other = submit(condor, test_dir, "bob")
        mine = submit(condor, test_dir, "alice")
        trigger = submit(condor, test_dir, "alice", f"hold = false\nnoop_job = true\nuniverse = local\n{MATCH_ALL}")
        assert wait_gone(condor, trigger)
        assert wait_gone(condor, mine)
        assert query(condor, other) == HELD

    def test_superuser(self, condor, test_dir):
        other = submit(condor, test_dir, "bob")
        mine = submit(condor, test_dir, SUPER)
        rm(condor, SUPER, submit(condor, test_dir, SUPER, MATCH_ALL))
        assert wait_gone(condor, mine)
        assert query(condor, other) == HELD

    def test_invalid_constraint(self, condor, test_dir):
        other = submit(condor, test_dir, "bob")
        mine = submit(condor, test_dir, "alice")
        line = 'My.OtherJobRemoveRequirements = "true )"'
        rm(condor, "alice", submit(condor, test_dir, "alice", line))
        assert query(condor, other) == HELD
        assert query(condor, mine) == HELD

    def test_dagman_constraint(self, condor, test_dir):
        # What condor_submit_dag writes
        line = 'My.OtherJobRemoveRequirements = "DAGManJobId =?= $(Cluster)"'
        dag = submit(condor, test_dir, "daguser", line)
        node = submit(condor, test_dir, "daguser", f"dagman_job_id = {dag}")
        unrelated = submit(condor, test_dir, "daguser")
        other = submit(condor, test_dir, "bob", f"dagman_job_id = {dag}")
        rm(condor, "daguser", dag)
        assert wait_gone(condor, node)
        assert query(condor, unrelated) == HELD
        assert query(condor, other) == HELD

    def test_already_removed_jobs_are_skipped(self, condor, test_dir):
        # leave_in_queue keeps both jobs around, so that they can match each other
        extra = f"leave_in_queue = true\n{MATCH_ALL}"
        first = submit(condor, test_dir, "cycle", extra)
        second = submit(condor, test_dir, "cycle", extra)
        assert run_as(condor, "cycle", "condor_rm", first).returncode == 0

        def fired():
            log = condor.schedd_log.path.read_text()
            return [log.count(f"fired because job ({c}.0) was removed\n") for c in (first, second)]

        deadline = time.time() + 60
        while 0 in fired() and time.time() < deadline:
            time.sleep(0.25)
        time.sleep(5)
        assert fired() == [1, 1]
        assert query(condor, first) == ["3"]
        assert query(condor, second) == ["3"]
        # The second job matches the first, but must not overwrite its RemoveReason
        assert "condor_rm" in query(condor, first, "RemoveReason")
        assert "OtherJobRemoveRequirements" in " ".join(query(condor, second, "RemoveReason"))
