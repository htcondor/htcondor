#!/usr/bin/env pytest

# OCU time limits (OCUTimeLimit on the OCU create request).
#
#   * an OCUTimeLimit that isn't a positive integer is refused by the
#     schedd, and by the python bindings' create_ocu(time_limit=).
#   * a job that runs on the OCU's claim longer than the limit is evicted,
#     no sooner than the limit, and the eviction is counted on the OCU
#     as OCUTimeLimitEvictions.
#   * the OCU keeps its claim across the eviction, and the evicted job
#     (the only one that wants the OCU) is matched to it again.

import logging

from ornithology import *

import htcondor2 as htcondor

from ocu_helpers import *

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

# Long enough that, even on a loaded machine, the job gets from shadow
# start to executing well inside the limit.
TIME_LIMIT = 30


@config(params={DEFAULT_PREEMPTION: DEFAULT_PREEMPTION})
def preemption(request):
	return request.param


@standup
def condor(test_dir, preemption):
	config = base_config(preemption)
	config["NUM_CPUS"] = "2"
	with Condor(test_dir / "condor", config=config) as condor:
		yield condor


@action
def alice(condor, test_dir, path_to_sleep):
	"""Make alice a known user: run one job that leaves the queue."""
	user = User(condor, test_dir, "alice")
	cluster = user.submit(sleep_job(path_to_sleep, test_dir, 1,
		log_name="alice_first.log", extra={"leave_in_queue": "False"}))
	schedd = condor.get_local_schedd()
	wait_for(lambda: len(schedd.query(constraint=f"ClusterId == {cluster}")) == 0,
		timeout=120, what="alice's first job to leave the queue")
	return user


@action
def bad_limit_results(condor, alice):
	return {v: create_ocu(condor, "alice", extra={"OCUTimeLimit": v})
		for v in (0, -5, "fifteen")}


@action
def bindings_bad_limit(condor, alice):
	schedd = condor.get_local_schedd()
	request = classad.ClassAd({"Owner": "alice", "RequestCpus": 1,
		"RequestMemory": 64, "RequestDisk": 1024})
	try:
		schedd.create_ocu(request, time_limit=0)
	except ValueError as e:
		return e
	return None


@action
def the_ocu(condor, alice, bad_limit_results, bindings_bad_limit):
	schedd = condor.get_local_schedd()
	request = classad.ClassAd({"Owner": "alice", "RequestCpus": 1,
		"RequestMemory": 64, "RequestDisk": 1024})
	result = schedd.create_ocu(request, time_limit=TIME_LIMIT)
	logger.info(f"create_ocu(time_limit={TIME_LIMIT}) -> {result}")
	assert result["Result"] == 0, result
	# create_ocu must not have changed the caller's ad
	assert "OCUTimeLimit" not in request
	ocu_id = int(result["OCUId"])
	wait_ocus_state(condor, [ocu_id], "I", timeout=90)
	return ocu_id


@action
def long_job(condor, test_dir, path_to_sleep, alice, the_ocu):
	log = test_dir / "alice_long.log"
	cluster = alice.submit(sleep_job(path_to_sleep, test_dir, 600,
		log_name=log.name, extra={"+OCUWanted": "true"}))

	schedd = condor.get_local_schedd()
	projection = ["JobStatus", "NumShadowStarts", "JobLastStartDate", "MachineAttrOCU0"]

	def restarted():
		ads = schedd.query(constraint=f"ClusterId == {cluster}", projection=projection)
		return ads and ads[0].get("NumShadowStarts", 0) >= 2 and ads[0]["JobStatus"] == 2 and ads[0]

	ad = wait_for(restarted, timeout=300,
		what="the long job to be evicted and run again on the OCU")
	ocus = query_ocus(condor)
	schedd.act(htcondor.JobAction.Remove, f"ClusterId == {cluster}")

	evictions = [event.timestamp
		for event in htcondor.JobEventLog(log.as_posix()).events(stop_after=0)
		if event.type == htcondor.JobEventType.JOB_EVICTED]

	# The limit is measured from when the run's shadow started
	# (JobCurrentStartDate), not from the execute event, which can be
	# seconds later on a slow machine.  In this snapshot of the ad, run
	# number NumShadowStarts is executing, so JobLastStartDate is when the
	# run before it started, and that run ended with eviction number
	# NumShadowStarts - 1.
	prev_run = int(ad["NumShadowStarts"]) - 1
	return {"job": ad, "ocus": ocus, "evictions": evictions,
		"prev_start": ad.get("JobLastStartDate"),
		"prev_eviction": evictions[prev_run - 1] if len(evictions) >= prev_run else None}


class TestOCUTimeLimit:
	def test_bad_limit_refused(self, bad_limit_results):
		for value, result in bad_limit_results.items():
			assert result["Result"] != 0, (value, result)

	def test_bad_limit_refused_by_bindings(self, bindings_bad_limit):
		assert isinstance(bindings_bad_limit, ValueError)

	def test_ocu_has_time_limit(self, condor, the_ocu):
		assert query_ocus(condor)[the_ocu].get("OCUTimeLimit") == TIME_LIMIT

	def test_job_evicted_after_limit(self, long_job):
		assert long_job["prev_eviction"], long_job
		assert long_job["prev_start"], long_job
		ran = long_job["prev_eviction"] - long_job["prev_start"]
		# The schedd checks at the deadline; allow a little slop the
		# other way for event timestamps' one-second resolution.
		assert ran >= TIME_LIMIT - 1, (ran, long_job)

	def test_eviction_counted(self, long_job, the_ocu):
		assert long_job["ocus"][the_ocu].get("OCUTimeLimitEvictions", 0) >= 1, long_job["ocus"][the_ocu]

	def test_ocu_keeps_claim_and_job_rematches(self, long_job, the_ocu):
		assert long_job["ocus"][the_ocu].get("OCUState") in ("I", "R"), long_job["ocus"][the_ocu]
		assert long_job["job"].get("MachineAttrOCU0") is True, long_job["job"]
