#!/usr/bin/env pytest

#
# A job event log reader can see an event while it is still being
# written: a single write() that crosses a page boundary is not atomic
# for a concurrent reader.  ReadUserLog must not lose an event because it
# read only part of it.  If the reader saw only the first one to three
# bytes of an event header ("0", "00" or "009"), it used to drop those
# bytes.  The rest of the line then failed to parse, and the event was
# lost.  DAGMan uses this reader, so a lost terminate or abort event
# left a node "submitted" forever and the DAG hung.
#
# This test writes a job event log in two pieces, splits it at various
# offsets into the middle event, and checks that htcondor2.JobEventLog
# (which uses ReadUserLog) returns every event exactly once.
#

import logging

import pytest

import htcondor2 as htcondor

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)


FIRST = (
	"000 (013.004.000) 2026-11-28 21:06:10 Job submitted from host: <127.0.0.1:9618>\n"
	"    DAG Node: TEST\n"
	"...\n"
)

TORN = (
	"009 (013.004.000) 2026-11-28 21:06:18 Job was aborted.\n"
	"\tNode Error: torn header test (by user tester)\n"
	"...\n"
)

LAST = (
	"001 (013.003.000) 2026-11-28 21:06:20 Job executing on host: <127.0.0.1:9618>\n"
	"...\n"
)

EXPECTED = [
	(htcondor.JobEventType.SUBMIT, 13, 4),
	(htcondor.JobEventType.JOB_ABORTED, 13, 4),
	(htcondor.JobEventType.EXECUTE, 13, 3),
]

# Offsets into TORN at which the first write stops.  1, 2 and 3 cut the
# event number itself, which is the case that used to lose the event.
# The others cut it after the event number, in the middle of the header
# line, in the body, in the "..." line, and at the end of the event.
SPLITS = {
	"event_number_1": 1,
	"event_number_2": 2,
	"event_number_3": 3,
	"after_event_number": 4,
	"mid_header": 20,
	"end_of_header": TORN.index("\n"),
	"mid_body": TORN.index("\n") + 10,
	"in_sync_line": len(TORN) - 2,
	"end_of_event": len(TORN),
}


def _read(jel):
	return [(e.type, e.cluster, e.proc) for e in jel.events(stop_after=0)]


class TestUserLogTornHeader:

	@pytest.mark.parametrize("split", SPLITS.values(), ids=SPLITS.keys())
	def test_partial_event_is_not_lost(self, test_dir, split):
		text = FIRST + TORN + LAST
		cut = len(FIRST) + split
		log_path = test_dir / f"torn-{split}.log"

		with open(log_path, "w") as f:
			f.write(text[:cut])

		jel = htcondor.JobEventLog(log_path.as_posix())
		seen = _read(jel)
		logger.debug(f"after first write of {cut} bytes: {seen}")

		with open(log_path, "a") as f:
			f.write(text[cut:])

		seen += _read(jel)
		logger.debug(f"after second write: {seen}")

		assert seen == EXPECTED
