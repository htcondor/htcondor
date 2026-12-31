#!/usr/bin/env pytest

# Test daemon-to-daemon KERBEROS authentication.
#
# The test stands up a private MIT KDC in the test directory, gives the
# daemons a keytab and the test (as the submitting user) a ticket cache,
# and configures a personal HTCondor in which KERBEROS is the only
# authentication method at every permission level.  It turns off the
# family session (which lets the master's children talk to each other
# without authenticating) and match-password authentication (which lets
# the schedd, shadow, startd and starter use the claim id instead), so
# that daemon-to-daemon traffic really does go through Kerberos.
#
# It then runs a job and checks, from the daemons' logs and from the KDC's
# own log, that the daemons authenticated to each other with Kerberos and
# that no other method was used.
#
# DEPENDENCIES
#
# The test is skipped, not failed, when any of these is missing:
#
#   Program        Used for                       EL package         Debian/Ubuntu
#   -------------  -----------------------------  -----------------  -----------------
#   krb5kdc        the private KDC                krb5-server        krb5-kdc
#   kdb5_util      creating the realm database    krb5-server        krb5-kdc
#   kadmin.local   adding principals, keytabs     krb5-server        krb5-admin-server
#   kinit          the submitting user's ticket   krb5-workstation   krb5-user
#
#   The KDC also needs its database plugin (krb5/plugins/kdb/db2.so),
#   which comes in the same package as krb5kdc.  The programs are looked
#   for on PATH and in /usr/sbin, /usr/local/sbin, /usr/kerberos/sbin and
#   /sbin.  The test needs MIT Kerberos; Heimdal's KDC is not supported.
#
#   Installing the Debian/Ubuntu packages may prompt for a default realm
#   and start a system KDC (use DEBIAN_FRONTEND=noninteractive); the test
#   doesn't use either.
#
# Set HTCONDOR_TEST_REQUIRE_KRB5=1 to make the test fail, not skip, when a
# dependency is missing (CI jobs that install the packages do this).
#
# The test is also skipped when:
#   - the platform is not Linux, or
#   - 127.0.0.1 has no reverse-DNS name (usually "localhost", from
#     /etc/hosts).  The daemons only listen on 127.0.0.1, and a daemon
#     acting as a client asks for a ticket for host/<that name>.
#
# ROOT
#
# The test runs with or without root.  With HTCONDOR_TEST_USE_SUDO=1 (the
# "root" ctest label; CI's ubuntu_root job) ornithology starts the
# condor_master with sudo, so the daemons run as root and switch to the
# "condor" user, which must exist.  The KRB5_* variables reach the master
# through env(1) under sudo (see Condor(master_env=...)), since sudo
# drops the caller's environment and refuses KRB5_CONFIG and KRB5_KTNAME
# as unsafe.  The KDC, keytabs and ticket cache always belong to the test
# user; the daemons read the keytab with root privilege.
#
# Things the test does NOT need:
#   - root: the KDC runs as the test user on an unprivileged port;
#   - a site Kerberos setup or network access to a real KDC: the test
#     points KRB5_CONFIG, KRB5_KDC_PROFILE, KRB5CCNAME, KRB5_KTNAME and
#     KRB5RCACHEDIR at files in its own directory, so /etc/krb5.conf,
#     /etc/krb5.keytab and the user's own ticket cache are never used;
#   - any Python packages besides pytest and htcondor2.
#
# HTCondor itself must be built with Kerberos support (HAVE_EXT_KRB5, on
# by default on Linux), and the Kerberos client libraries (libkrb5,
# libgssapi_krb5, libk5crypto, libcom_err, libkrb5support), which it
# dlopen()s at run time, must be installed.  These are NOT checked: if
# they are missing the test fails, because a Linux HTCondor that can't
# do Kerberos is a regression.
#
# Without root, you can run the test against KDC programs that aren't
# installed system-wide by unpacking the packages (e.g. on Ubuntu,
# "apt-get download krb5-kdc krb5-admin-server" then "dpkg-deb -x" each
# into one directory) and setting:
#   HTCONDOR_TEST_KRB5_SBIN           extra directory to search first for
#                                     krb5kdc, kdb5_util and kadmin.local
#                                     (<dir>/usr/sbin)
#   HTCONDOR_TEST_KRB5_DB_MODULE_DIR  directory holding the KDC's db2.so
#                                     plugin, if not the compiled-in one
#                                     (<dir>/usr/lib/<arch>/krb5/plugins/kdb)
#   The KDC's shared libraries (libkdb5, libkadm5srv_mit) must still be
#   found by the dynamic linker; on Ubuntu they are often already
#   installed as dependencies of other packages.

import logging
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from getpass import getuser
from pathlib import Path

import pytest

import htcondor2

from ornithology import (
    standup,
    action,
    Condor,
)


logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)


REALM = "HTCONDOR.TEST"
USER = getuser()
USER_PRINCIPAL = "{}@{}".format(USER, REALM)
DAEMON_PRINCIPAL = "condor/daemon@{}".format(REALM)
# How the principals map to HTCondor identities: the part before the
# slash (KERBEROS_SERVER_USER for the daemons), at the realm, which
# HTCondor lower-cases.
DAEMON_IDENTITY = "condor@{}".format(REALM.lower())
USER_IDENTITY = "{}@{}".format(USER, REALM.lower())
# The private session the master and the schedd share with the children
# they spawn; it never goes over the network, so it doesn't authenticate.
CHILD_IDENTITY = "condor@child"

KDC_PROGRAMS = ["krb5kdc", "kdb5_util", "kadmin.local"]
CLIENT_PROGRAMS = ["kinit"]


def find_program(name):
    extra = os.environ.get("HTCONDOR_TEST_KRB5_SBIN")
    dirs = [extra] if extra else []
    dirs += os.environ.get("PATH", "").split(os.pathsep)
    dirs += ["/usr/sbin", "/usr/local/sbin", "/usr/kerberos/sbin", "/sbin"]
    return shutil.which(name, path=os.pathsep.join(d for d in dirs if d))


def missing_programs():
    return [p for p in KDC_PROGRAMS + CLIENT_PROGRAMS if find_program(p) is None]


def loopback_hostname():
    # The daemons only listen on 127.0.0.1 (see NETWORK_INTERFACE below),
    # and a daemon acting as a client asks the KDC for a ticket for
    # host/<reverse-DNS name of the peer's address>.
    try:
        return socket.getnameinfo(("127.0.0.1", 0), socket.NI_NAMEREQD)[0].lower()
    except OSError:
        return None


def skip_reason():
    if not sys.platform.startswith("linux"):
        return "Kerberos daemon test needs Linux"
    missing = missing_programs()
    if missing:
        return "MIT Kerberos KDC/client programs not found: {}".format(" ".join(missing))
    if loopback_hostname() is None:
        return "127.0.0.1 has no reverse-DNS name to build a host principal from"
    return None


# CI jobs that install the Kerberos packages set HTCONDOR_TEST_REQUIRE_KRB5
# so that a missing dependency fails the test instead of skipping it.
REQUIRE_KRB5 = bool(os.environ.get("HTCONDOR_TEST_REQUIRE_KRB5"))
SKIP_REASON = skip_reason()

pytestmark = pytest.mark.skipif(
    SKIP_REASON is not None and not REQUIRE_KRB5,
    reason=str(SKIP_REASON),
)


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def run(args, env, **kwargs):
    logger.debug("Running %s", args)
    rv = subprocess.run(
        args,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        universal_newlines=True,
        timeout=60,
        **kwargs
    )
    logger.debug("%s exited %d:\n%s", args[0], rv.returncode, rv.stdout)
    return rv


class PrivateKDC:
    """A throwaway MIT KDC whose state all lives in one directory."""

    def __init__(self, kdc_dir):
        self.dir = kdc_dir
        self.krb5_conf = kdc_dir / "krb5.conf"
        self.kdc_conf = kdc_dir / "kdc.conf"
        self.kdc_log = kdc_dir / "kdc.log"
        self.daemon_keytab = kdc_dir / "daemon.keytab"
        self.user_keytab = kdc_dir / "user.keytab"
        self.ccache = kdc_dir / "user.ccache"
        self.process = None
        self.process_out = None
        self.port = None
        self.saved_env = {}

    @property
    def env_vars(self):
        return {
            "KRB5_CONFIG": str(self.krb5_conf),
            "KRB5_KDC_PROFILE": str(self.kdc_conf),
            "KRB5CCNAME": "FILE:{}".format(self.ccache),
            # Keep the replay cache out of /var/tmp.
            "KRB5RCACHEDIR": str(self.dir),
            # Don't let the daemons pick up a system keytab.
            "KRB5_KTNAME": "FILE:{}".format(self.daemon_keytab),
        }

    def env(self):
        env = dict(os.environ)
        env.update(self.env_vars)
        return env

    def host_names(self):
        names = {"localhost", "localhost.localdomain", loopback_hostname()}
        return sorted(n for n in names if n)

    def write_config(self):
        db_module_dir = os.environ.get("HTCONDOR_TEST_KRB5_DB_MODULE_DIR")
        domain_realm = "\n".join(
            "    {} = {}".format(name, REALM) for name in self.host_names()
        )
        self.krb5_conf.write_text(
            """
[libdefaults]
    default_realm = {realm}
    dns_lookup_kdc = false
    dns_lookup_realm = false
    dns_canonicalize_hostname = false
    rdns = false
    qualify_shortname = ""
    udp_preference_limit = 1
    ignore_acceptor_hostname = true

[realms]
    {realm} = {{
        kdc = 127.0.0.1:{port}
        database_module = testdb
    }}

[domain_realm]
{domain_realm}

[dbmodules]
    {db_module_dir}
    testdb = {{
        database_name = {dir}/principal
    }}
""".format(
                realm=REALM,
                port=self.port,
                domain_realm=domain_realm,
                dir=self.dir,
                db_module_dir="db_module_dir = {}".format(db_module_dir) if db_module_dir else "",
            )
        )
        self.kdc_conf.write_text(
            """
[kdcdefaults]
    kdc_ports = {port}
    kdc_tcp_ports = {port}

[realms]
    {realm} = {{
        database_name = {dir}/principal
        key_stash_file = {dir}/stash
        acl_file = {dir}/kadm5.acl
        max_life = 1d
        supported_enctypes = aes256-cts-hmac-sha1-96:normal aes128-cts-hmac-sha1-96:normal
    }}

[logging]
    kdc = FILE:{log}
    admin_server = FILE:{dir}/kadmin.log
    default = FILE:{dir}/krb5lib.log
""".format(realm=REALM, port=self.port, dir=self.dir, log=self.kdc_log)
        )

    def kadmin(self, query):
        rv = run([find_program("kadmin.local"), "-r", REALM, "-q", query], self.env())
        assert rv.returncode == 0, "kadmin.local -q '{}' failed:\n{}".format(query, rv.stdout)
        return rv

    def create_realm(self):
        rv = run(
            [find_program("kdb5_util"), "-r", REALM, "create", "-s", "-P", "htcondor-test-master-key"],
            self.env(),
        )
        assert rv.returncode == 0, "kdb5_util create failed:\n{}".format(rv.stdout)

        # The daemons' own principal, used when a daemon is the client.
        self.kadmin("addprinc -randkey {}".format(DAEMON_PRINCIPAL))
        self.kadmin("ktadd -k {} {}".format(self.daemon_keytab, DAEMON_PRINCIPAL))
        # The service principals a daemon client asks for when it connects
        # to another daemon; the server accepts any key in its keytab.
        for name in self.host_names():
            principal = "host/{}@{}".format(name, REALM)
            self.kadmin("addprinc -randkey {}".format(principal))
            self.kadmin("ktadd -k {} {}".format(self.daemon_keytab, principal))
        # The submitting user, for condor_submit and the other tools.
        self.kadmin("addprinc -randkey {}".format(USER_PRINCIPAL))
        self.kadmin("ktadd -k {} {}".format(self.user_keytab, USER_PRINCIPAL))

    def start(self, attempts=5):
        last_output = ""
        for attempt in range(attempts):
            if self.dir.exists():
                shutil.rmtree(str(self.dir))
            self.dir.mkdir(parents=True)
            self.port = free_port()
            self.write_config()
            self.create_realm()

            self.process_out = (self.dir / "krb5kdc.out").open("w")
            self.process = subprocess.Popen(
                [find_program("krb5kdc"), "-n", "-r", REALM],
                env=self.env(),
                stdout=self.process_out,
                stderr=subprocess.STDOUT,
            )
            # The KDC is ready once it hands out a ticket.
            deadline = time.time() + 20
            while time.time() < deadline and self.process.poll() is None:
                rv = run(
                    [find_program("kinit"), "-k", "-t", str(self.user_keytab), USER_PRINCIPAL],
                    self.env(),
                )
                last_output = rv.stdout
                if rv.returncode == 0:
                    logger.info("KDC for %s running on port %d", REALM, self.port)
                    return
                time.sleep(0.5)

            # Probably lost the race for the port; try another.
            logger.warning(
                "KDC attempt %d on port %d failed: %s\n%s",
                attempt, self.port, last_output,
                (self.dir / "krb5kdc.out").read_text(errors="replace"),
            )
            self.stop()
        raise RuntimeError("could not start a KDC: {}".format(last_output))

    def stop(self):
        if self.process is not None and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        self.process = None
        if self.process_out is not None:
            self.process_out.close()
            self.process_out = None

    def export_env(self):
        # For the test's tools (condor_submit, and condor_who and
        # condor_off in ornithology), which inherit this process's
        # environment.  The daemons get it from Condor(master_env=...),
        # because under sudo they don't inherit it.
        for k, v in self.env_vars.items():
            self.saved_env[k] = os.environ.get(k)
            os.environ[k] = v

    def restore_env(self):
        for k, v in self.saved_env.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
        self.saved_env = {}


@standup
def kdc(test_dir):
    if SKIP_REASON is not None:
        # Only reached when HTCONDOR_TEST_REQUIRE_KRB5 is set.
        pytest.fail("HTCONDOR_TEST_REQUIRE_KRB5 is set, but: {}".format(SKIP_REASON))
    # Keep the paths short: they end up in several config files.
    the_kdc = PrivateKDC(test_dir / "kdc")
    the_kdc.start()
    the_kdc.export_env()
    try:
        yield the_kdc
    finally:
        the_kdc.restore_env()
        the_kdc.stop()


LEVELS = [
    "DEFAULT", "CLIENT",
    "READ", "WRITE", "ADMINISTRATOR", "CONFIG", "DAEMON", "NEGOTIATOR",
    "ADVERTISE_MASTER", "ADVERTISE_STARTD", "ADVERTISE_SCHEDD",
]


@standup
def condor(test_dir, kdc):
    config = {
        # Only 127.0.0.1, so that the host principals we made are the
        # ones the daemons ask for.
        "NETWORK_INTERFACE": "127.0.0.1",
        "ENABLE_IPV6": "False",

        # The identities the realm maps to are in this UID_DOMAIN.  Run as
        # root (HTCONDOR_TEST_USE_SUDO=1), the schedd otherwise marks the
        # job IsLocalUser=false, and it doesn't run as the submitter.
        "UID_DOMAIN": REALM.lower(),

        "KERBEROS_SERVER_KEYTAB": str(kdc.daemon_keytab),
        "KERBEROS_SERVER_PRINCIPAL": DAEMON_PRINCIPAL,
        "KERBEROS_SERVER_USER": "condor",

        # Make every daemon-to-daemon connection authenticate on its own,
        # instead of using the family session or the claim id.
        "SEC_USE_FAMILY_SESSION": "False",
        "SEC_ENABLE_MATCH_PASSWORD_AUTHENTICATION": "False",

        # Kerberos identities only, so that a connection that somehow
        # authenticated another way would also be refused.
        "ALLOW_READ": "{}, {}".format(DAEMON_IDENTITY, USER_IDENTITY),
        "ALLOW_WRITE": "{}, {}".format(DAEMON_IDENTITY, USER_IDENTITY),
        "ALLOW_ADMINISTRATOR": "{}, {}".format(DAEMON_IDENTITY, USER_IDENTITY),
        "ALLOW_DAEMON": DAEMON_IDENTITY,
        "ALLOW_NEGOTIATOR": DAEMON_IDENTITY,
        "ALLOW_ADVERTISE_MASTER": DAEMON_IDENTITY,
        "ALLOW_ADVERTISE_STARTD": DAEMON_IDENTITY,
        "ALLOW_ADVERTISE_SCHEDD": DAEMON_IDENTITY,

        # D_SECURITY:2 logs the method each authentication used.
        "ALL_DEBUG": "D_SECURITY:2",
        "TOOL_DEBUG": "D_SECURITY:2",
    }
    for level in LEVELS:
        config["SEC_{}_AUTHENTICATION".format(level)] = "REQUIRED"
        config["SEC_{}_AUTHENTICATION_METHODS".format(level)] = "KERBEROS"

    with Condor(
        local_dir=test_dir / "condor",
        config=config,
        master_env=kdc.env_vars,
    ) as condor:
        yield condor


def wait_for_job(log_path, timeout):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if log_path.exists():
            with htcondor2.JobEventLog(str(log_path)) as jel:
                for event in jel.events(stop_after=0):
                    if event.type == htcondor2.JobEventType.JOB_TERMINATED:
                        return "terminated"
                    if event.type == htcondor2.JobEventType.JOB_HELD:
                        return "held"
                    if event.type == htcondor2.JobEventType.JOB_ABORTED:
                        return "aborted"
        time.sleep(1)
    return "timeout"


DAEMON_LOGS = ["MasterLog", "CollectorLog", "NegotiatorLog", "SchedLog", "StartLog", "ShadowLog", "StarterLog"]


def read_logs(log_dir, name):
    text = ""
    for log in sorted(log_dir.glob(name + "*")):
        text += log.read_text(errors="replace")
    return text


AUTH_STATUS_RE = re.compile(r"AUTHENTICATE: auth_status == (\d+) \(([^)]*)\)")
# DaemonCore's record of each command it authorized, and as whom.
GRANT_RE = re.compile(
    r"PERMISSION GRANTED to (\S+) from host \S+ for command \d+ \(([^)]*)\), access level (\w+)"
)


def read_grants(log_dir):
    grants = []
    for log in sorted(log_dir.glob("*Log*")):
        for m in GRANT_RE.finditer(log.read_text(errors="replace")):
            grants.append((log.name, m.group(1), m.group(2), m.group(3)))
    return grants


@action
def job_result(condor, kdc, test_dir):
    out = test_dir / "job.out"
    err = test_dir / "job.err"
    log = test_dir / "job.log"
    submit_file = test_dir / "job.sub"
    submit_file.write_text(
        """
universe   = vanilla
executable = /bin/echo
arguments  = hello from kerberos
transfer_executable = false
should_transfer_files = YES
output     = {out}
error      = {err}
log        = {log}
queue
""".format(out=out, err=err, log=log)
    )

    rv = condor.run_command(["condor_submit", str(submit_file)], timeout=60)
    assert rv.returncode == 0, "condor_submit failed: {}\n{}".format(rv.stdout, rv.stderr)

    outcome = wait_for_job(log, timeout=180)

    logs = {name: read_logs(condor.log_dir, name) for name in DAEMON_LOGS}
    return {
        "outcome": outcome,
        "stdout": out.read_text() if out.exists() else "",
        "stderr": err.read_text(errors="replace") if err.exists() else "",
        "logs": logs,
        "grants": read_grants(condor.log_dir),
        "kdc_log": kdc.kdc_log.read_text(errors="replace") if kdc.kdc_log.exists() else "",
    }


class TestKrbDaemonAuth:
    def test_job_completed(self, job_result):
        assert job_result["outcome"] == "terminated", job_result["stderr"]
        assert job_result["stdout"].strip() == "hello from kerberos"

    @pytest.mark.parametrize("log_name", DAEMON_LOGS)
    def test_daemon_used_kerberos(self, job_result, log_name):
        methods = [m.group(2) for m in AUTH_STATUS_RE.finditer(job_result["logs"][log_name])]
        assert methods, "{} shows no authentication at all".format(log_name)
        assert "KERBEROS" in methods

    @pytest.mark.parametrize("log_name", DAEMON_LOGS)
    def test_no_other_method_used(self, job_result, log_name):
        # auth_status 0 (CAUTH_NONE) is a failed attempt, not another method.
        # These happen benignly: e.g. the schedd's RESCHEDULE handshake can
        # time out while the negotiator is blocked mid-cycle connecting back
        # to the schedd, leaving the negotiator to log "auth_status == 0 (?!?)".
        others = sorted({
            m.group(0) for m in AUTH_STATUS_RE.finditer(job_result["logs"][log_name])
            if m.group(1) != "0" and m.group(2) != "KERBEROS"
        })
        assert others == []

    @pytest.mark.parametrize(
        "log_name, command",
        [
            ("CollectorLog", "UPDATE_MASTER_AD"),
            ("CollectorLog", "UPDATE_STARTD_AD"),
            ("CollectorLog", "UPDATE_SCHEDD_AD"),
            ("CollectorLog", "UPDATE_NEGOTIATOR_AD"),
            ("CollectorLog", "QUERY_STARTD_PVT_ADS"),
            ("SchedLog", "NEGOTIATE"),
            ("StartLog", "REQUEST_CLAIM"),
            ("StartLog", "ACTIVATE_CLAIM"),
            ("ShadowLog", "FILETRANS_UPLOAD"),
            ("ShadowLog", "FILETRANS_DOWNLOAD"),
        ],
    )
    def test_daemon_command_authorized_as_kerberos_identity(self, job_result, log_name, command):
        # The server side of each daemon-to-daemon hop authorized the
        # command for the identity the daemons' Kerberos principal maps to.
        whom = {
            identity for (log, identity, cmd, _) in job_result["grants"]
            if log == log_name and cmd == command
        }
        assert whom == {DAEMON_IDENTITY}

    def test_schedd_authorized_user_as_kerberos_identity(self, job_result):
        whom = {
            identity for (log, identity, cmd, _) in job_result["grants"]
            if log == "SchedLog" and cmd == "QMGMT_WRITE_CMD" and identity != CHILD_IDENTITY
        }
        assert whom == {USER_IDENTITY}

    def test_nothing_authorized_any_other_way(self, job_result):
        # Every authorization went to a Kerberos identity, to the private
        # parent/child session, or (at ALLOW level, which needs no
        # identity) to the shared port daemon's connection forwarding.
        # A fallback to FS, a family session, a match session, or an
        # unauthenticated connection would show up here.
        unexpected = sorted({
            grant for grant in job_result["grants"]
            if grant[1] not in (DAEMON_IDENTITY, USER_IDENTITY, CHILD_IDENTITY)
            and not (grant[1] == "unauthenticated@unmapped" and grant[3] == "ALLOW")
        })
        assert job_result["grants"], "no PERMISSION GRANTED lines found"
        assert unexpected == []

    @pytest.mark.parametrize("log_name", ["MasterLog", "NegotiatorLog", "SchedLog", "StartLog", "ShadowLog", "StarterLog"])
    def test_client_used_daemon_keytab(self, job_result, log_name):
        # The client side: the daemon got its ticket from the keytab.
        text = job_result["logs"][log_name]
        assert "init_daemon: client principal is '{}'".format(DAEMON_PRINCIPAL) in text

    def test_kdc_issued_daemon_tickets(self, job_result):
        # Evidence from outside HTCondor: the KDC handed the daemons'
        # principal tickets for the host service.
        issued = [
            line for line in job_result["kdc_log"].splitlines()
            if "ISSUE:" in line and "{} for host/".format(DAEMON_PRINCIPAL) in line
        ]
        assert issued, job_result["kdc_log"][-4000:]
