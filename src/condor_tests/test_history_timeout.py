#!/usr/bin/env pytest

#   ====test_history_timeout====
#   Regression tests for condor_history -timeout and the Python bindings
#   history timeout parameter.
#
#   Covers:
#       - condor_history and Python bindings argument validation
#       - The daemon passes -timeout to the history helper only when the
#         query has a time limit
#       - A queued query whose time limit passes is answered as timed out
#         (condor_history exit code 124, Python TimeoutError)
#       - The client gives up on an unresponsive daemon shortly after the
#         time limit (condor_history exit code 124, Python TimeoutError)
#       - A query whose time limit passes during the scan returns the jobs
#         found so far
#
#   The history helper is replaced with a wrapper that sleeps for a
#   configurable time before running condor_history, and only one helper may
#   run at a time, to make the timing deterministic.

from ornithology import *

import json
import re
import shlex
import shutil
import subprocess
import sys
import time

import pytest

import classad2 as classad
import htcondor2 as htcondor

#===============================================================================================
SCHEDD_NAME = "TIMEOUT_SCHEDD@"
PROJECTION = ["ClusterId", "ProcId"]
ALL_JOBS = {f"{c}.0" for c in range(1, 6)}

EXIT_QUERY_TIMED_OUT = 124

# For scans that time out part way through: at SLOW_EVAL_SECS or more per job, reading
# every job takes far longer than SCAN_TIMEOUT, yet many are read before it passes
SCAN_TIMEOUT = 5
SLOW_EVAL_SECS = 0.05
NUM_SCAN_JOBS = 2000

#===============================================================================================
def write_history(path, clusters):
    offset = 0
    with open(path, "w") as f:
        for i, cluster in enumerate(clusters):
            ad = classad.ClassAd({
                "ClusterId": cluster,
                "ProcId": 0,
                "Owner": "alice",
                "QDate": 1000 + i,
                "CompletionDate": 1060 + i,
                "JobStatus": 4,
                "Cmd": "/bin/true",
            })
            # History files use the old ClassAd syntax
            record = ad.printOld()
            record += (f"*** Offset = {offset} ClusterId = {cluster} ProcId = 0 "
                       f"Owner = \"alice\" CompletionDate = {1060 + i}\n")
            f.write(record)
            offset += len(record)


def job_ids(ads):
    return {f"{ad['ClusterId']}.{ad['ProcId']}" for ad in ads}


def parse_job_ids(stdout):
    return {".".join(line.split()) for line in stdout.splitlines() if line.strip()}


def helper_invocations(log):
    """Return the history helper command lines logged (D_FULLDEBUG) by the daemon"""
    return [line.split("invoking", 1)[1] for line in log.splitlines() if "invoking" in line]


def helper_timeout_arg(log):
    """Return the -timeout value of the one history helper invocation in log (None if not passed)"""
    invocations = helper_invocations(log)
    assert len(invocations) == 1, invocations
    m = re.search(r"(?:^|\s)-timeout\s+(\d+)(?:\s|$)", invocations[0])
    return int(m[1]) if m else None


def wait_for(predicate, timeout=60):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate():
            return True
        time.sleep(0.25)
    return False


class LogWatcher:
    """Read only the daemon log text written after mark() was called"""

    def __init__(self, path):
        self.path = path
        self.offset = 0

    def mark(self):
        self.offset = self.path.stat().st_size

    def new_text(self):
        with self.path.open("r", errors="replace") as f:
            f.seek(self.offset)
            return f.read()

#===============================================================================================
@standup
def helper_delay_file(test_dir):
    path = test_dir / "helper_delay"
    path.write_text("0")
    return path


@standup
def helper_markers(test_dir):
    """Directory holding one marker file per running history helper"""
    path = test_dir / "running_helpers"
    path.mkdir()
    return path


# Run by the history helper launcher: sleep, then run condor_history with the same arguments
SLOW_HELPER_SCRIPT = """
import os, subprocess, sys, time
from pathlib import Path

marker = Path({markers!r}) / f"helper.{{os.getpid()}}"
marker.touch()
try:
    time.sleep(float(Path({delay_file!r}).read_text()))
    # condor_history needs the client socket inherited from the daemon: do not close it
    rc = subprocess.run([{real_helper!r}, *sys.argv[1:]], close_fds=False).returncode
finally:
    marker.unlink()
sys.exit(rc)
"""


@standup
def slow_helper(test_dir, helper_delay_file, helper_markers):
    real_helper = shutil.which("condor_history")
    assert real_helper is not None
    script = test_dir / "slow_history.py"
    script.write_text(SLOW_HELPER_SCRIPT.format(
        markers=str(helper_markers), delay_file=str(helper_delay_file), real_helper=real_helper,
    ))

    # HISTORY_HELPER is only a path, with no way to give arguments to an interpreter,
    # so a minimal launcher runs the script with the Python running this test.
    # Its path must not contain "_helper": the daemon would pass it the obsolete helper arguments
    if sys.platform == "win32":
        path = test_dir / "slow_history_wrapper.bat"
        path.write_text(f'@"{sys.executable}" "{script}" %*\n')
    else:
        path = test_dir / "slow_history_wrapper.sh"
        path.write_text(f'#!/bin/sh\nexec {shlex.quote(sys.executable)} {shlex.quote(str(script))} "$@"\n')
        path.chmod(0o755)
    return path


@standup
def condor(test_dir, slow_helper):
    with Condor(
        local_dir=test_dir / "condor",
        config={
            "SCHEDD_NAME": SCHEDD_NAME,
            # Needed to verify the arguments passed to the history helper
            "SCHEDD_DEBUG": "D_FULLDEBUG",
            "HISTORY_HELPER": str(slow_helper),
            # Later queries wait in the queue while a helper runs
            "HISTORY_HELPER_MAX_CONCURRENCY": 1,
        },
    ) as condor:
        yield condor


@action
def history_file(condor):
    p = condor.run_command(["condor_config_val", "HISTORY"])
    assert p.returncode == 0
    write_history(p.stdout.strip(), sorted(int(j.split(".")[0]) for j in ALL_JOBS))
    return p.stdout.strip()


@action
def schedd(condor, history_file):
    with condor.use_config():
        return htcondor.Schedd()


@action
def schedd_log(condor):
    return LogWatcher(condor.schedd_log.path)


@action
def large_history_file(history_file):
    """Replace the history file with one holding NUM_SCAN_JOBS jobs"""
    write_history(history_file, range(1, NUM_SCAN_JOBS + 1))
    return history_file


@action
def slow_constraint():
    """A constraint which is true for every job, but takes at least SLOW_EVAL_SECS to
    evaluate on this machine. Each replaceAll() doubles the length of the string, and so
    roughly doubles the time. It has no characters special to cmd.exe (such as >), since
    it is passed through a .bat file on Windows"""
    text = '"aaaaaaaa"'
    for _ in range(22):
        text = f'replaceAll("a", {text}, "aa")'
        constraint = f"isString({text})"
        expr = classad.ExprTree(constraint)
        times = []
        for _ in range(3):
            start = time.perf_counter()
            assert expr.eval() is True
            times.append(time.perf_counter() - start)
        # The fastest, so that a hiccup does not make the constraint look slow enough
        if min(times) >= SLOW_EVAL_SECS:
            return constraint
    pytest.fail("Could not make a slow enough constraint")


@pytest.fixture
def helper_delay(helper_delay_file, helper_markers):
    """Set how long the history helper sleeps before running. Afterwards, reset it
    to 0 and wait for slow helpers to exit, so later queries are not queued behind them"""
    def set_delay(secs):
        helper_delay_file.write_text(str(secs))
    yield set_delay
    helper_delay_file.write_text("0")
    assert wait_for(lambda: not any(helper_markers.iterdir()))
    # Let the daemon reap the helper and free its slot
    time.sleep(1)


@pytest.fixture
def busy_helper(condor, history_file, schedd_log, helper_delay):
    """Occupy the only history helper slot with a slow query; yields once its helper is running"""
    helper_delay(12)
    schedd_log.mark()
    with condor.use_config():
        blocker = subprocess.Popen(
            ["condor_history", "-name", SCHEDD_NAME, "-af", "ClusterId"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
    try:
        assert wait_for(lambda: helper_invocations(schedd_log.new_text()))
        schedd_log.mark()
        yield blocker
    finally:
        blocker.wait(timeout=60)

#===============================================================================================
INVALID_CLI_CASES = {
    "missing_value" : ["-timeout"],
    "not_a_number"  : ["-timeout", "soon"],
    "trailing_junk" : ["-timeout", "5s"],
    "negative"      : ["-timeout", "-5"],
    "above_int_max" : ["-timeout", "2147483648"],
    "too_large"     : ["-timeout", "99999999999999"],
}

@action(params={name: name for name in INVALID_CLI_CASES})
def invalid_cli_case(request):
    return INVALID_CLI_CASES[request.param]

#===============================================================================================
class TestArgumentValidation:

    def test_condor_history_rejects_bad_timeout(self, condor, history_file, invalid_cli_case):
        p = condor.run_command(["condor_history", "-local", *invalid_cli_case])
        assert p.returncode == 1
        assert "-timeout requires a non-negative number" in p.stderr

    @pytest.mark.parametrize("args", [
        ["-userlog", "job.log", "-timeout", "5"],
        ["-timeout", "5", "-userlog", "job.log"],
    ], ids=["userlog_first", "timeout_first"])
    def test_condor_history_rejects_userlog_with_timeout(self, condor, args):
        p = condor.run_command(["condor_history", *args])
        assert p.returncode == 1
        assert "-userlog and -timeout cannot be used together" in p.stderr

    @pytest.mark.parametrize("timeout, error", [(-1, ValueError), (2**31, ValueError), (10**30, ValueError), ("5", TypeError), (2.5, TypeError), (True, TypeError)])
    def test_python_rejects_bad_timeout(self, condor, schedd, timeout, error):
        with condor.use_config():
            with pytest.raises(error):
                schedd.history(projection=PROJECTION, timeout=timeout)


class TestHelperArguments:
    """-timeout is passed to the history helper only when the query has a time limit"""

    def test_local_timeout_complete_results(self, condor, history_file):
        p = condor.run_command(["condor_history", "-local", "-timeout", "60", "-af", "ClusterId", "ProcId"])
        assert p.returncode == 0
        assert parse_job_ids(p.stdout) == ALL_JOBS

    def test_remote_timeout_passed(self, condor, history_file, schedd_log):
        schedd_log.mark()
        p = condor.run_command(["condor_history", "-name", SCHEDD_NAME, "-timeout", "60", "-af", "ClusterId", "ProcId"])
        assert p.returncode == 0
        assert parse_job_ids(p.stdout) == ALL_JOBS
        assert 0 < helper_timeout_arg(schedd_log.new_text()) <= 60

    def test_remote_no_timeout_not_passed(self, condor, history_file, schedd_log):
        schedd_log.mark()
        p = condor.run_command(["condor_history", "-name", SCHEDD_NAME, "-af", "ClusterId", "ProcId"])
        assert p.returncode == 0
        assert helper_timeout_arg(schedd_log.new_text()) is None

    def test_remote_zero_timeout_not_passed(self, condor, history_file, schedd_log):
        schedd_log.mark()
        p = condor.run_command(["condor_history", "-name", SCHEDD_NAME, "-timeout", "0", "-af", "ClusterId", "ProcId"])
        assert p.returncode == 0
        assert helper_timeout_arg(schedd_log.new_text()) is None

    def test_python_timeout_passed(self, condor, schedd, schedd_log):
        schedd_log.mark()
        with condor.use_config():
            ads = schedd.history(projection=PROJECTION, timeout=60)
        assert job_ids(ads) == ALL_JOBS
        assert 0 < helper_timeout_arg(schedd_log.new_text()) <= 60

    def test_python_no_timeout_not_passed(self, condor, schedd, schedd_log):
        schedd_log.mark()
        with condor.use_config():
            ads = schedd.history(projection=PROJECTION)
        assert job_ids(ads) == ALL_JOBS
        assert helper_timeout_arg(schedd_log.new_text()) is None


class TestQueuedTimeout:
    """A query whose time limit passes while queued is answered as timed out"""

    def test_condor_history_queued_timeout(self, condor, schedd_log, busy_helper):
        p = condor.run_command(["condor_history", "-name", SCHEDD_NAME, "-timeout", "2", "-af", "ClusterId", "ProcId"])
        # Answered when the time limit passed, not when the helper slot freed up
        assert busy_helper.poll() is None
        assert p.returncode == EXIT_QUERY_TIMED_OUT
        # Answered by the daemon, not abandoned by the client (which prints a different message)
        assert "reached its time limit; results are incomplete" in p.stderr
        assert p.stdout.strip() == ""
        log = schedd_log.new_text()
        assert "reached its time limit while queued" in log
        assert helper_invocations(log) == []

    def test_python_queued_timeout(self, condor, schedd, schedd_log, busy_helper):
        with condor.use_config():
            with pytest.raises(TimeoutError, match="timed out") as exc_info:
                schedd.history(projection=PROJECTION, timeout=2)
        assert exc_info.value.partial_results == []
        assert "reached its time limit while queued" in schedd_log.new_text()


class TestUnresponsiveDaemon:
    """The client gives up shortly after the time limit if the daemon never answers"""

    def test_condor_history_gives_up(self, condor, history_file, helper_delay):
        helper_delay(12)
        start = time.time()
        p = condor.run_command(["condor_history", "-name", SCHEDD_NAME, "-timeout", "1", "-json"])
        elapsed = time.time() - start
        assert p.returncode == EXIT_QUERY_TIMED_OUT
        assert "Timed out waiting for remote schedd" in p.stderr
        # The output is still well formed
        assert json.loads(p.stdout) == []
        assert elapsed < 12

    def test_python_gives_up(self, condor, schedd, helper_delay):
        helper_delay(12)
        start = time.time()
        with condor.use_config():
            with pytest.raises(TimeoutError, match="timed out") as exc_info:
                schedd.history(projection=PROJECTION, timeout=1)
        assert exc_info.value.partial_results == []
        assert time.time() - start < 12


class TestPartialResults:
    """A query whose time limit passes during the scan returns the jobs found so far"""

    @staticmethod
    def check_partial(clusters):
        # How many jobs are found depends on the speed of the machine, but they
        # must be the most recent ones, newest first, without any gaps
        assert 0 < len(clusters) < NUM_SCAN_JOBS
        assert clusters == list(range(NUM_SCAN_JOBS, NUM_SCAN_JOBS - len(clusters), -1))

    @pytest.mark.parametrize("source", [["-local"], ["-name", SCHEDD_NAME]], ids=["local", "remote"])
    def test_condor_history_partial_results(self, condor, large_history_file, slow_constraint, source):
        p = condor.run_command(["condor_history", *source, "-timeout", str(SCAN_TIMEOUT),
                                "-constraint", slow_constraint, "-af", "ClusterId"])
        assert p.returncode == EXIT_QUERY_TIMED_OUT
        assert "reached its time limit; results are incomplete" in p.stderr
        self.check_partial([int(line) for line in p.stdout.split()])

    def test_python_partial_results(self, condor, schedd, large_history_file, slow_constraint):
        with condor.use_config():
            with pytest.raises(TimeoutError, match="timed out") as exc_info:
                schedd.history(constraint=slow_constraint, projection=PROJECTION, timeout=SCAN_TIMEOUT)
        self.check_partial([ad["ClusterId"] for ad in exc_info.value.partial_results])
