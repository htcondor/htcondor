#!/usr/bin/env pytest

# Check the --runtime and --cpus arguments that DOCKER_RUNTIME and
# DOCKER_LIMIT_CPUS add to "docker create".  DOCKER points at a script that
# records its arguments and pretends to run the container, so this needs
# neither Docker nor any particular container runtime.

import json
import logging
import sys
import textwrap
import time

import htcondor2
import pytest

from ornithology import *

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

IMAGE = "fake-image:latest"

# CONDOR_HOLD_CODE::InvalidDockerImage
INVALID_DOCKER_IMAGE = 35

# The jobs to submit, and the value of the JobSource attribute of each.
SOURCES = {"remote": '"remote"', "local": '"local"', "unlabeled": None}

PER_JOB_RUNTIME = 'ifThenElse(TARGET.JobSource =?= "local", "", "vm-runtime")'

# Each case is the configuration, then for each job to submit the expected
# --runtime and --cpus values, where None means the argument is absent.
START_CASES = {
    "unset": ({}, {"remote": (None, None)}),
    "runtime_literal": (
        {"DOCKER_RUNTIME": '"io.example.vm.v2"'},
        {"remote": ("io.example.vm.v2", None)},
    ),
    "runtime_empty": ({"DOCKER_RUNTIME": '""'}, {"remote": (None, None)}),
    "runtime_blank": ({"DOCKER_RUNTIME": ""}, {"remote": (None, None)}),
    "runtime_per_job": (
        {"DOCKER_RUNTIME": PER_JOB_RUNTIME},
        {
            "remote": ("vm-runtime", None),
            "local": (None, None),
            "unlabeled": ("vm-runtime", None),
        },
    ),
    "runtime_from_slot": (
        {"DOCKER_RUNTIME": 'strcat("vm-", MY.Cpus)'},
        {"remote": ("vm-2", None)},
    ),
    "cpus_true": ({"DOCKER_LIMIT_CPUS": "True"}, {"remote": (None, "2")}),
    "cpus_false": ({"DOCKER_LIMIT_CPUS": "False"}, {"remote": (None, None)}),
    "cpus_per_job": (
        {
            "DOCKER_RUNTIME": PER_JOB_RUNTIME,
            "DOCKER_LIMIT_CPUS": 'TARGET.JobSource =!= "local"',
        },
        {"remote": ("vm-runtime", "2"), "local": (None, None)},
    ),
    "cpus_undefined": (
        {"DOCKER_LIMIT_CPUS": "TARGET.NoSuchAttribute"},
        {"remote": (None, None)},
    ),
    "cpus_string": ({"DOCKER_LIMIT_CPUS": '"yes"'}, {"remote": (None, None)}),
}

# None of these may start a container.  The second value is what the hold
# reason must say.
REFUSE_CASES = {
    "unquoted": ("vm-runtime", "evaluated to undefined"),
    "unquoted_dotted": ("io.example.vm.v2", "instead of a string"),
    "undefined": ("TARGET.NoSuchAttribute", "evaluated to undefined"),
    "undefined_condition": (
        'ifThenElse(TARGET.NoSuchAttribute == "x", "vm-runtime", "")',
        "evaluated to undefined",
    ),
    "error": ('"a" + 1', "evaluated to error"),
    "integer": ("1", "evaluated to 1"),
    "boolean": ("True", "evaluated to true"),
    "list": ('{ "vm-runtime" }', "instead of a string"),
    "unparseable": ('ifThenElse(True, "vm-runtime"', "not a valid ClassAd"),
    "trailing_junk": ('"" "vm-runtime"', "not a valid ClassAd"),
}

# The starter only looks for images that are already present on Linux.
LINUX = sys.platform.startswith("linux")
IMAGE_STATES = ["pulled", "cached"] if LINUX else ["pulled"]
needs_cached_images = pytest.mark.skipif(not LINUX, reason="needs cached images")

FAKE_DOCKER = """\
#!{python}
import json
import pathlib
import sys

here = pathlib.Path(__file__).parent
args = sys.argv[1:]
command = args[0]

if command == "-v":
    print("Docker version 99.0.0, build 0000000")
elif command == "images":
    if (here / "cached").exists():
        print("{image} 0123456789ab 1MB")
elif command == "create":
    name = args[args.index("--name") + 1]
    (here / "creates" / name).write_text(json.dumps(args))
    print("0123456789ab")
elif command == "inspect" and "ContainerId=" in " ".join(args):
    print('ContainerId="0123456789ab"')
    print("Pid=0")
    print('Name="' + args[-1] + '"')
    print("Running=false")
    print("ExitCode=0")
    print('StartedAt="2020-01-01T00:00:00Z"')
    print('FinishedAt="2020-01-01T00:00:01Z"')
    print('DockerError=""')
    print('OOMKilled="false"')
elif command == "rm":
    print(args[-1])
"""


@standup
def docker_dir(test_dir):
    docker_dir = test_dir / "fake_docker"
    (docker_dir / "creates").mkdir(parents=True)
    docker = docker_dir / "docker"
    docker.write_text(FAKE_DOCKER.format(python=sys.executable, image=IMAGE))
    docker.chmod(0o755)
    return docker_dir


@standup
def knobs_file(test_dir):
    knobs_file = test_dir / "docker_knobs"
    knobs_file.write_text("")
    return knobs_file


@standup
def condor(test_dir, docker_dir, knobs_file):
    # Every starter reads the configuration afresh, so the tests change
    # knobs_file rather than starting a pool for each case.
    with Condor(
        test_dir / "condor",
        config={
            "DOCKER": (docker_dir / "docker").as_posix(),
            "DOCKER_PERFORM_TEST": "False",
            "DOCKER_SKIP_IMAGE_ARCH_CHECK": "True",
            "DOCKER_TRUST_LOCAL_IMAGES": "True",
            "NUM_CPUS": "8",
            # Long enough that a starter which doesn't exit by itself holds on
            # to its slot until the test fails.
            "KILLING_TIMEOUT": "600",
            "STARTER_DEBUG": "D_FULLDEBUG",
        },
        raw_config=f"include : {knobs_file.as_posix()}",
    ) as condor:
        yield condor


def set_knobs(knobs_file, knobs):
    knobs_file.write_text("".join(f"{k} = {v}\n" for k, v in knobs.items()))


def set_image_state(docker_dir, state):
    cached = docker_dir / "cached"
    if state == "cached":
        cached.touch()
    elif cached.exists():
        cached.unlink()


def submit(condor, path_to_sleep, source="remote"):
    description = {
        "universe": "docker",
        "docker_image": IMAGE,
        "executable": path_to_sleep,
        "transfer_executable": "False",
        "arguments": "0",
        "request_cpus": "2",
        "request_memory": "32MB",
        "request_disk": "10MB",
        "should_transfer_files": "YES",
        "log": "docker_runtime.log",
    }
    if SOURCES[source] is not None:
        description["+JobSource"] = SOURCES[source]
    return condor.submit(description, count=1)


def created(docker_dir, handle):
    """The arguments of each "docker create" run for this job."""
    return [
        json.loads(path.read_text())
        for path in (docker_dir / "creates").glob(f"HTCJob{handle.clusterid}_*")
    ]


def values(args, option):
    return [arg.split("=", 1)[1] for arg in args if arg.startswith(option + "=")]


def slot_has_docker(condor):
    ads = condor.status(
        ad_type=htcondor2.AdTypes.Startd,
        constraint="PartitionableSlot =?= True",
        projection=["HasDocker"],
    )
    return ads[0].get("HasDocker")


def dynamic_slots(condor):
    return condor.status(
        ad_type=htcondor2.AdTypes.Startd,
        constraint="DynamicSlot =?= True",
        projection=["Name"],
    )


def wait_until(condition, timeout=60):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if condition():
            return True
        time.sleep(1)
    return False


@action(params={name: name for name in START_CASES})
def start_case(request, condor, docker_dir, knobs_file, path_to_sleep):
    knobs, expected = START_CASES[request.param]
    set_knobs(knobs_file, knobs)
    handles = {source: submit(condor, path_to_sleep, source) for source in expected}
    for handle in handles.values():
        assert handle.wait(
            condition=ClusterState.all_complete,
            fail_condition=ClusterState.any_held,
            timeout=120,
        )
    return {
        source: (created(docker_dir, handle), expected[source])
        for source, handle in handles.items()
    }


@action(params={name: name for name in IMAGE_STATES})
def image_state(request, docker_dir):
    """Whether the image is already on the machine, or has to be pulled."""
    set_image_state(docker_dir, request.param)
    yield request.param
    set_image_state(docker_dir, "pulled")


@action(params={name: name for name in REFUSE_CASES})
def refuse_case(request, image_state, condor, docker_dir, knobs_file, path_to_sleep):
    expression, message = REFUSE_CASES[request.param]
    set_knobs(knobs_file, {"DOCKER_RUNTIME": expression})
    handle = submit(condor, path_to_sleep)
    assert handle.wait(
        condition=ClusterState.all_held,
        fail_condition=ClusterState.any_complete,
        timeout=120,
    )
    slot_released = wait_until(lambda: dynamic_slots(condor) == [])
    yield created(docker_dir, handle), handle.query()[0], message, slot_released
    handle.remove()


class TestDockerRuntime:
    def test_create_arguments(self, start_case):
        for source, (creates, (runtime, cpus)) in start_case.items():
            assert len(creates) == 1, source
            args = creates[0]
            assert values(args, "--runtime") == ([runtime] if runtime else []), source
            assert values(args, "--cpus") == ([cpus] if cpus else []), source
            assert values(args, "--cpu-shares") == ["200"], source

    def test_hold_without_a_runtime(self, condor, refuse_case):
        creates, ad, message, slot_released = refuse_case
        assert creates == []
        assert ad["JobStatus"] == htcondor2.JobStatus.HELD
        assert "DOCKER_RUNTIME" in ad["HoldReason"]
        assert message in ad["HoldReason"]
        assert ad["HoldReasonCode"] == INVALID_DOCKER_IMAGE
        assert ad["NumShadowStarts"] == 1
        assert slot_released
        assert slot_has_docker(condor) is True

    def test_next_job_runs_after_hold(
        self, image_state, condor, docker_dir, knobs_file, path_to_sleep
    ):
        set_knobs(knobs_file, {"DOCKER_RUNTIME": "vm-runtime"})
        bad = submit(condor, path_to_sleep)
        assert bad.wait(condition=ClusterState.all_held, timeout=120)
        set_knobs(knobs_file, {"DOCKER_RUNTIME": '"vm-runtime"'})
        good = submit(condor, path_to_sleep)
        assert good.wait(
            condition=ClusterState.all_complete,
            fail_condition=ClusterState.any_held,
            timeout=120,
        )
        assert len(created(docker_dir, good)) == 1
        bad.remove()

    def test_limit_with_cpu_affinity(
        self, condor, docker_dir, knobs_file, path_to_sleep
    ):
        set_knobs(
            knobs_file,
            {
                "DOCKER_LIMIT_CPUS": "True",
                "ENFORCE_CPU_AFFINITY": "True",
                "SLOT1_CPU_AFFINITY": "0,1",
            },
        )
        handle = submit(condor, path_to_sleep)
        assert handle.wait(
            condition=ClusterState.all_complete,
            fail_condition=ClusterState.any_held,
            timeout=120,
        )
        (args,) = created(docker_dir, handle)
        assert values(args, "--cpus") == ["2"]
        assert values(args, "--cpuset-cpus") == ["0,1"]
        assert values(args, "--cpu-shares") == []

    def test_extra_arguments_come_last(
        self, condor, docker_dir, knobs_file, path_to_sleep
    ):
        # Docker uses the last value of a repeated option.
        set_knobs(
            knobs_file,
            {
                "DOCKER_RUNTIME": '"vm-runtime"',
                "DOCKER_LIMIT_CPUS": "True",
                "DOCKER_EXTRA_ARGUMENTS": "--runtime=other --cpus=1",
            },
        )
        handle = submit(condor, path_to_sleep)
        assert handle.wait(
            condition=ClusterState.all_complete,
            fail_condition=ClusterState.any_held,
            timeout=120,
        )
        (args,) = created(docker_dir, handle)
        assert values(args, "--runtime") == ["vm-runtime", "other"]
        assert values(args, "--cpus") == ["2", "1"]


# Any other failure to create a container takes Docker offline on the machine.
# Each of these classes gets a pool of its own.
class OtherFailure:
    def fail(self, condor, docker_dir, knobs_file, path_to_sleep):
        set_knobs(knobs_file, {"DOCKER_EXTRA_ARGUMENTS": "\"--label='unterminated"})
        assert slot_has_docker(condor) is True
        handle = submit(condor, path_to_sleep)
        assert wait_until(lambda: slot_has_docker(condor) is False, timeout=120)
        assert created(docker_dir, handle) == []
        return handle


class TestOtherFailurePulled(OtherFailure):
    def test_job_held(self, condor, docker_dir, knobs_file, path_to_sleep):
        handle = self.fail(condor, docker_dir, knobs_file, path_to_sleep)
        assert handle.wait(condition=ClusterState.all_held, timeout=120)
        assert handle.query()[0]["HoldReason"].endswith(": Unable to Launch Container")


@needs_cached_images
class TestOtherFailureCached(OtherFailure):
    def test_job_idle(self, condor, docker_dir, knobs_file, path_to_sleep):
        set_image_state(docker_dir, "cached")
        handle = self.fail(condor, docker_dir, knobs_file, path_to_sleep)
        assert wait_until(lambda: "LastVacateTime" in handle.query()[0])
        # The job may match again before the negotiator sees the change to the
        # slot, but it ends up idle.
        assert wait_until(
            lambda: handle.query()[0]["JobStatus"] == htcondor2.JobStatus.IDLE
        )
        assert "HoldReason" not in handle.query()[0]
