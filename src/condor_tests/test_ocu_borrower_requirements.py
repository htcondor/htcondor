#!/usr/bin/env pytest

# OCU borrower requirements: an OCU created with OCUBorrowerRequirements
# lends its idle claim only to other users' jobs that satisfy that
# expression (slot is MY, job is TARGET), in place of the default
# TARGET.OCUWilling.
#
#   * an OCUBorrowerRequirements that is a string literal is refused by
#     the schedd; the bindings refuse a non-string, non-ExprTree value.
#   * htcondor ocu create --borrower-requirements and
#     Schedd.create_ocu(borrower_requirements=) both set it, as does an
#     OCUBorrowerRequirements line in the CLI's request file.
#   * alice owns one 1-cpu OCU on a 4-cpu machine whose borrower
#     requirements admit only carol's jobs.
#   * bob fills the 3 non-OCU cpus with long plain jobs, then submits an
#     OCUWilling job: it is not carol's, so it must not borrow.
#   * carol submits a plain (not OCUWilling) job: it satisfies the borrower
#     requirements, so it borrows alice's idle OCU, and the OCU counts a
#     borrower activation.

import logging
import re
import time

from ornithology import *

from ocu_helpers import *

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

BORROWER_REQUIREMENTS = 'TARGET.Owner == "carol"'


@config(params={DEFAULT_PREEMPTION: DEFAULT_PREEMPTION})
def preemption(request):
	return request.param


@standup
def condor(test_dir, preemption):
	with Condor(test_dir / "condor", config=base_config(preemption)) as condor:
		yield condor


@action
def users(condor, test_dir):
	return {u: User(condor, test_dir, u) for u in ("alice", "bob", "carol")}


@action
def alice_anchor(condor, test_dir, users, path_to_sleep):
	return users["alice"].submit(sleep_job(path_to_sleep, test_dir, 1,
		log_name="alice_anchor.log", extra={"hold": "True"}))


@action
def string_reqs_result(condor, alice_anchor):
	return create_ocu(condor, "alice",
		extra={"OCUBorrowerRequirements": BORROWER_REQUIREMENTS})


def cli_create_and_remove(condor, request_file, body, args=()):
	"""Create an OCU with htcondor ocu create, read back the OCU ad the
	schedd stored, then remove the OCU.  The request asks for more cpus than
	the machine has, so the OCU never claims a slot."""
	request_file.write_text(body)
	rv = condor.run_command(["htcondor", "ocu", "create", *args, request_file.as_posix()])
	assert rv.returncode == 0, f"htcondor ocu create failed: {rv.stdout} {rv.stderr}"
	m = re.search(r"Id (\d+)", rv.stdout)
	assert m, rv.stdout
	ocu_id = int(m.group(1))
	ad = query_ocus(condor)[ocu_id]
	result = condor.get_local_schedd().remove_ocu(ocu_id)
	assert result["Result"] == 0, result
	return ad


@action
def cli_ocu(condor, test_dir, alice_anchor, string_reqs_result):
	"""OCUBorrowerRequirements from the CLI's --borrower-requirements."""
	return cli_create_and_remove(condor, test_dir / "cli_ocu.ad",
		'[ Owner = "alice"; RequestCpus = 100; RequestMemory = 64; RequestDisk = 1024 ]\n',
		args=("--borrower-requirements", BORROWER_REQUIREMENTS))


@action
def cli_file_ocu(condor, test_dir, alice_anchor, cli_ocu):
	"""OCUBorrowerRequirements from the request file itself, in the
	one-attribute-per-line form people write by hand."""
	return cli_create_and_remove(condor, test_dir / "cli_file_ocu.ad",
		"\n".join([
			'Owner = "alice"',
			"RequestCpus = 100",
			"RequestMemory = 64",
			"RequestDisk = 1024",
			f"OCUBorrowerRequirements = {BORROWER_REQUIREMENTS}",
		]) + "\n")


@action
def bindings_bad_type(condor, alice_anchor):
	request = classad.ClassAd({"Owner": "alice", "RequestCpus": 1,
		"RequestMemory": 64, "RequestDisk": 1024})
	try:
		condor.get_local_schedd().create_ocu(request, borrower_requirements=5)
	except TypeError as e:
		return e
	return None


@action
def the_ocu(condor, alice_anchor, string_reqs_result, cli_ocu, cli_file_ocu, bindings_bad_type):
	set_priority_factor(condor, "alice", 1000000)
	schedd = condor.get_local_schedd()
	request = classad.ClassAd({"Owner": "alice", "RequestCpus": 1,
		"RequestMemory": 64, "RequestDisk": 1024})
	# The bindings take a string and parse it into an expression.
	result = schedd.create_ocu(request, borrower_requirements=BORROWER_REQUIREMENTS)
	logger.info(f"create_ocu(borrower_requirements={BORROWER_REQUIREMENTS!r}) -> {result}")
	assert result["Result"] == 0, result
	# create_ocu must not have changed the caller's ad
	assert "OCUBorrowerRequirements" not in request
	ocu_id = int(result["OCUId"])
	wait_ocus_state(condor, [ocu_id], "I")
	return ocu_id


@action
def ocu_slot_name(condor, the_ocu):
	return list(wait_ocu_slots(condor, 1).keys())[0]


@action
def bob_fill(condor, test_dir, users, path_to_sleep, ocu_slot_name):
	cluster = users["bob"].submit(sleep_job(path_to_sleep, test_dir, 3600,
		log_name="bob_fill.log"), count=3)
	wait_cluster(condor, cluster, {2}, timeout=120)
	return cluster


@action
def bob_willing(condor, test_dir, users, path_to_sleep, bob_fill):
	cluster = users["bob"].submit(sleep_job(path_to_sleep, test_dir, 3600,
		log_name="bob_willing.log", extra={"+OCUWilling": "true"}))
	# Several negotiation cycles (every 2s) in which bob's willing job is
	# the only thing that could use alice's idle OCU.
	time.sleep(10)
	return cluster


@action
def carol_borrower(condor, test_dir, users, path_to_sleep, bob_willing):
	cluster = users["carol"].submit(sleep_job(path_to_sleep, test_dir, 3600,
		log_name="carol_borrower.log"))
	try:
		ads = wait_for(lambda: [ad for ad in job_ads(condor, cluster)
				if ad["JobStatus"] == 2 and ad.get("RemoteHost")],
			timeout=90, what="carol's job running")
	except AssertionError:
		return job_ads(condor, cluster)[0]
	return ads[0]


class TestOCUBorrowerRequirements:
	def test_string_borrower_requirements_refused(self, string_reqs_result):
		assert string_reqs_result["Result"] != 0, string_reqs_result
		assert "OCUBorrowerRequirements" in string_reqs_result.get("ErrorString", "")

	def test_bindings_reject_bad_type(self, bindings_bad_type):
		assert bindings_bad_type is not None, "create_ocu accepted borrower_requirements=5"

	def test_cli_sets_borrower_requirements(self, cli_ocu):
		assert str(cli_ocu.lookup("OCUBorrowerRequirements")) == BORROWER_REQUIREMENTS, cli_ocu

	def test_cli_request_file_sets_borrower_requirements(self, cli_file_ocu):
		assert str(cli_file_ocu.lookup("OCUBorrowerRequirements")) == BORROWER_REQUIREMENTS, cli_file_ocu

	def test_ocu_keeps_borrower_requirements(self, condor, the_ocu):
		ad = query_ocus(condor)[the_ocu]
		assert str(ad.lookup("OCUBorrowerRequirements")) == BORROWER_REQUIREMENTS, ad

	def test_willing_non_friend_does_not_borrow(self, condor, bob_willing, carol_borrower, ocu_slot_name):
		ad = job_ads(condor, bob_willing)[0]
		assert ad["JobStatus"] == 1, f"bob's OCUWilling job should be idle: {ad}"
		assert ran_on(ad) != ocu_slot_name, ad

	def test_friend_borrows_idle_ocu(self, carol_borrower, ocu_slot_name):
		assert carol_borrower["JobStatus"] == 2, f"carol's job never ran: {carol_borrower}"
		assert carol_borrower.get("RemoteHost") == ocu_slot_name, carol_borrower
		assert carol_borrower.get("MachineAttrOCU0") is True, carol_borrower

	def test_friend_counted_as_borrower(self, condor, carol_borrower, the_ocu):
		ad = query_ocus(condor)[the_ocu]
		assert ad.get("OCUBorrowerActivations", 0) >= 1, ad
		assert ad.get("OCUOwnerActivations", 0) == 0, ad
