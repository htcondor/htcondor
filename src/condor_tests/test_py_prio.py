#!/usr/bin/env pytest

import htcondor2

import logging

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

from ornithology import (
    action,
    ClusterState,
    Condor,
)


@action
def job_submitted(default_condor, test_dir):
    job_description = {
        "shell":            "sleep 180",
        "request_CPUs":     1,
        "request_memory":   1,
        "request_disk":     1,
        "log":              test_dir / "job_submitted.log",
    }

    job_handle = default_condor.submit(
        description=job_description,
        count=1
    )

    # Make sure the accountant has something to work with.
    job_handle.wait(
        timeout=120,
        condition=ClusterState.all_running,
        fail_condition=ClusterState.any_terminal,
    )

    return job_handle

class TestPyPrio:

    def test_all_attributes(self, default_condor, job_submitted):
        with default_condor.use_config():
            n = htcondor2.Negotiator()
        r = n.getPriorities()

        missing = 0
        present = 0
        for ad in r:
            print(ad)
            floor = ad.get('Floor', "None")
            if floor == "None":
                missing += 1
            elif floor is not None:
                present += 1

        assert missing >= 1
        assert present >= 1

    def test_all_ads(self, default_condor, job_submitted):
        with default_condor.use_config():
            n = htcondor2.Negotiator()
        n.setPriority("user0@foo.org", 100)
        n.setPriority("user1@foo.org", 100)
        n.setPriority("user2@foo.org", 100)
        n.setPriority("user3@foo.org", 100)
        n.setPriority("user4@foo.org", 100)
        n.setPriority("user5@foo.org", 100)
        n.setPriority("user6@foo.org", 100)
        n.setPriority("user7@foo.org", 100)
        n.setPriority("user8@foo.org", 100)
        n.setPriority("user9@foo.org", 100)
        r = n.getPriorities()

        bad_name_cnt = 0
        for ad in r:
            print(ad)
            bad_name = ad.get('Name1', "None")
            if bad_name != "None":
                bad_name_cnt += 1

        # Ensure we've decoded the negotiator's single big ugly ad into
        # the appropriate per-user ads. We should see 12 ads, none with
        # attribute names that end in a digit.
        # With more than 10 accounting records, previous code always
        # generated 10 ads, some of which would have attribute names ending
        # in a digit ('1', and possibly others).
        assert bad_name_cnt == 0
        assert len(r) == 12
