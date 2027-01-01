#!/usr/bin/env pytest

# Check what HTCondor does when the OOM killer kills a process in a Docker
# universe job.  DOCKER points at a script, and DOCKER_HOST at a socket that
# this test listens on, so this needs neither Docker nor an actual OOM kill.

import http.server
import json
import logging
import shutil
import socketserver
import sys
import tempfile
import threading
from pathlib import Path

import htcondor2
import pytest

from ornithology import *

logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)

# CONDOR_HOLD_CODE::JobOutOfResources, and its subcode for memory
OUT_OF_RESOURCES = 34
MEMORY = 102

# What the fake image runs, before the job's own command.
ENTRYPOINT = ["/entry point", "a && b", 'c"d']

FAKE_DOCKER = """\
#!{python}
import json
import pathlib
import sys
import time

here = pathlib.Path(__file__).parent
args = sys.argv[1:]
command = args[0]

if command == "-v":
    print("Docker version 99.0.0, build 0000000")
elif command == "create":
    (here / "create.json").write_text(json.dumps(args))
    print("0123456789ab")
elif command == "start":
    while not (here / "exit").exists():
        if (here / "init_oom").exists():
            # Do what condor_pid_ns_init does in the container.
            for arg in json.loads((here / "create.json").read_text()):
                if arg.startswith("_CONDOR_INIT_OOM_FILENAME="):
                    pathlib.Path(arg.split("=", 1)[1]).write_text("OOMKills: 1\\n")
        time.sleep(0.2)
elif command == "inspect" and "--type=image" in args:
    print(json.dumps(dict(Entrypoint={entrypoint!r}, Cmd=None)))
elif command == "inspect" and "ContainerId=" in " ".join(args):
    print('ContainerId="0123456789ab"')
    print("Pid=0")
    print('Name="' + args[-1] + '"')
    print("Running=false")
    print("ExitCode=0")
    print('StartedAt="2020-01-01T00:00:00Z"')
    print('FinishedAt="2020-01-01T00:00:01Z"')
    print('DockerError=""')
    print('OOMKilled="' + ("true" if (here / "oom").exists() else "false") + '"')
elif command == "rm":
    print(args[-1])
"""


@standup
def docker_dir(test_dir):
    docker_dir = test_dir / "fake_docker"
    docker_dir.mkdir()
    docker = docker_dir / "docker"
    docker.write_text(FAKE_DOCKER.format(python=sys.executable, entrypoint=ENTRYPOINT))
    docker.chmod(0o755)
    return docker_dir


@standup
def docker_socket(docker_dir):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            reply = {}
            if self.path.endswith("/json"):
                reply = {
                    # A job must not be able to pass this off as the answer.
                    "Config": {"Env": ['X="OOMKilled":true']},
                    "State": {"OOMKilled": (docker_dir / "oom").exists()},
                }
            self.send_response(200)
            self.end_headers()
            self.wfile.write(json.dumps(reply, separators=(",", ":")).encode())

        def address_string(self):
            return "starter"

    # socketserver has a class for this as of Python 3.7.
    class Server(socketserver.ThreadingMixIn, socketserver.UnixStreamServer):
        daemon_threads = True

    # The path of a Unix socket has to be short.
    socket_dir = Path(tempfile.mkdtemp(dir="/tmp"))
    path = socket_dir / "docker.sock"
    with Server(str(path), Handler) as server:
        path.chmod(0o666)
        socket_dir.chmod(0o755)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        yield path
        server.shutdown()
    shutil.rmtree(socket_dir)


@standup
def condor(test_dir, docker_dir, docker_socket):
    with Condor(
        test_dir / "condor",
        config={
            "DOCKER": (docker_dir / "docker").as_posix(),
            "DOCKER_PERFORM_TEST": "False",
            "DOCKER_SKIP_IMAGE_ARCH_CHECK": "True",
            "DOCKER_USE_CONDOR_INIT": "TARGET.UseCondorInit",
            "POLLING_INTERVAL": "1",
            "SHADOW_QUEUE_UPDATE_INTERVAL": "1",
            "STARTER_DEBUG": "D_FULLDEBUG",
        },
        master_env={"DOCKER_HOST": f"unix://{docker_socket}"},
    ) as condor:
        yield condor


# Each test needs a job of its own, and ornithology's fixtures are made once for
# each class.
@pytest.fixture
def job(condor, docker_dir, path_to_sleep, request):
    for name in ("oom", "init_oom", "exit"):
        if (docker_dir / name).exists():
            (docker_dir / name).unlink()
    handle = condor.submit(
        {
            "universe": "docker",
            "docker_image": "fake-image:latest",
            "executable": path_to_sleep,
            "transfer_executable": "False",
            "arguments": "0",
            "request_memory": "32MB",
            "request_disk": "10MB",
            "should_transfer_files": "YES",
            "log": "docker_oom.log",
            "+UseCondorInit": str(getattr(request, "param", False)),
        },
        count=1,
    )
    # The first update from the starter says that nothing was killed yet.
    assert wait_for_attribute(handle, False)
    yield handle
    (docker_dir / "exit").touch()
    handle.remove()


def wait_for_attribute(handle, value):
    return handle.wait(
        condition=lambda _: handle.query(projection=["DockerOOMKilled"])[0].get(
            "DockerOOMKilled"
        )
        is value,
        timeout=60,
    )


def final_ad(condor, handle):
    with condor.use_config():
        return next(
            iter(condor.get_local_schedd().history(f"ClusterId == {handle.clusterid}", []))
        )


class TestDockerOOM:
    def test_no_kill(self, condor, docker_dir, job):
        (docker_dir / "exit").touch()
        assert job.wait(
            condition=ClusterState.all_complete,
            fail_condition=ClusterState.any_held,
            timeout=60,
        )
        assert final_ad(condor, job)["DockerOOMKilled"] is False

    def test_kill_while_running(self, docker_dir, job):
        (docker_dir / "oom").touch()
        assert wait_for_attribute(job, True)
        assert job.query()[0]["JobStatus"] == htcondor2.JobStatus.RUNNING

        # The container exits with status 0, but the job did run out of memory.
        (docker_dir / "exit").touch()
        assert job.wait(condition=ClusterState.all_held, timeout=60)
        ad = job.query()[0]
        assert ad["HoldReasonCode"] == OUT_OF_RESOURCES
        assert ad["HoldReasonSubCode"] == MEMORY
        assert ad["DockerOOMKilled"] is True

    def test_kill_at_exit(self, docker_dir, job):
        # Whichever way the starter hears of it, the job ad has to say so.
        (docker_dir / "oom").touch()
        (docker_dir / "exit").touch()
        assert job.wait(condition=ClusterState.all_held, timeout=60)
        assert job.query()[0]["DockerOOMKilled"] is True

    @pytest.mark.skipif(sys.platform != "linux", reason="The init process is for Linux")
    @pytest.mark.parametrize("job", [True], indirect=True)
    def test_kill_reported_by_init(self, docker_dir, job, path_to_sleep):
        args = json.loads((docker_dir / "create.json").read_text())
        assert "--init" not in args
        image = args.index("fake-image:latest")
        assert args[image - 2 : image] == ["--entrypoint", "/.condor_init"]
        assert args[image + 1 :] == ENTRYPOINT + [str(path_to_sleep), "0"]

        # Docker itself never says that anything was killed.
        (docker_dir / "init_oom").touch()
        assert wait_for_attribute(job, True)
        assert job.query()[0]["JobStatus"] == htcondor2.JobStatus.RUNNING
        (docker_dir / "exit").touch()
        assert job.wait(condition=ClusterState.all_held, timeout=60)
        assert job.query()[0]["HoldReasonSubCode"] == MEMORY
