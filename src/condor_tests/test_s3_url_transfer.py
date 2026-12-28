#!/usr/bin/env pytest

#testreq: personal
"""<<CONDOR_TESTREQ_CONFIG
	ENABLE_URL_TRANSFERS = true
"""
#endtestreq

#
# Verify that a job can transfer its input from, and its output to, an S3
# bucket named by an s3:// URL.
#
# HTCondor never speaks the S3 protocol itself: the AP turns each s3:// URL
# into a SigV4 pre-signed https:// URL (with the job's access key and
# secret key), and the EP's curl plugin then does a plain GET or PUT on it.
# So this test stands up a small HTTPS server playing S3, which checks the
# signature on every request with the same secret key the job was given,
# and serves (or stores) the objects.
#
# The URLs are of the form s3://127.0.0.1:<port>/<bucket>/<key>.  Because
# the host part has dots in it, HTCondor treats it as a non-AWS endpoint and
# signs a path-style URL https://127.0.0.1:<port>/<bucket>/<key>.
#
# The curl plugin trusts the server's self-signed certificate because the
# daemons (and hence the plugin) get X509_CERT_DIR pointing at it.
#

import datetime
import hashlib
import hmac
import logging
import os
import ssl
import subprocess
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler
from pathlib import Path

import pytest

try:
    from http.server import ThreadingHTTPServer
except ImportError:
    ThreadingHTTPServer = None

from ornithology import (
    action,
    standup,
    Condor,
    ClusterState,
)


logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)


ACCESS_KEY_ID = "AKIDHTCONDORTEST"
SECRET_ACCESS_KEY = "htcondor/test/secret+key"
REGION = "us-east-1"
BUCKET = "test-bucket"

INPUT_KEY = "input/input.txt"
INPUT_CONTENTS = "This is the input file, served from S3.\n"
JOB_SUFFIX = "The job was here.\n"


#
# The fake S3 server.
#

def _aws_quote(s):
    # AWS' URI encoding: everything but unreserved characters is %-encoded.
    return urllib.parse.quote(s, safe="-_.~")


def _hmac(key, msg):
    return hmac.new(key, msg.encode("utf-8"), hashlib.sha256).digest()


def check_presigned_request(method, raw_path, host):
    """
    Return None if the request carries a valid SigV4 query-string signature
    for our credentials, or a string explaining why it doesn't.
    """
    path, _, raw_query = raw_path.partition("?")
    params = urllib.parse.parse_qsl(raw_query, keep_blank_values=True)
    query = dict(params)
    if len(query) != len(params):
        return "duplicated query parameter"

    for required in (
        "X-Amz-Algorithm", "X-Amz-Credential", "X-Amz-Date",
        "X-Amz-Expires", "X-Amz-SignedHeaders", "X-Amz-Signature",
    ):
        if required not in query:
            return f"missing {required}"

    if query["X-Amz-Algorithm"] != "AWS4-HMAC-SHA256":
        return f"unexpected algorithm {query['X-Amz-Algorithm']}"

    try:
        access_key, date, region, service, terminator = query["X-Amz-Credential"].split("/")
    except ValueError:
        return f"malformed credential {query['X-Amz-Credential']}"
    if access_key != ACCESS_KEY_ID:
        return f"unknown access key {access_key}"
    if (region, service, terminator) != (REGION, "s3", "aws4_request"):
        return f"unexpected credential scope {query['X-Amz-Credential']}"

    amz_date = query["X-Amz-Date"]
    if not amz_date.startswith(date):
        return "X-Amz-Date does not match the credential scope"
    signed_at = datetime.datetime.strptime(amz_date, "%Y%m%dT%H%M%SZ").replace(
        tzinfo=datetime.timezone.utc
    )
    age = (datetime.datetime.now(datetime.timezone.utc) - signed_at).total_seconds()
    if age < -60 or age > int(query["X-Amz-Expires"]):
        return f"signature is expired or from the future (age {age}s)"

    if query["X-Amz-SignedHeaders"] != "host":
        return f"unexpected signed headers {query['X-Amz-SignedHeaders']}"

    canonical_query = "&".join(
        f"{_aws_quote(k)}={_aws_quote(v)}"
        for k, v in sorted(query.items())
        if k != "X-Amz-Signature"
    )
    canonical_request = "\n".join([
        method,
        path,
        canonical_query,
        f"host:{host}\n",
        "host",
        "UNSIGNED-PAYLOAD",
    ])
    string_to_sign = "\n".join([
        "AWS4-HMAC-SHA256",
        amz_date,
        f"{date}/{region}/{service}/aws4_request",
        hashlib.sha256(canonical_request.encode("utf-8")).hexdigest(),
    ])
    signing_key = _hmac(("AWS4" + SECRET_ACCESS_KEY).encode("utf-8"), date)
    signing_key = _hmac(signing_key, region)
    signing_key = _hmac(signing_key, service)
    signing_key = _hmac(signing_key, "aws4_request")
    expected = hmac.new(
        signing_key, string_to_sign.encode("utf-8"), hashlib.sha256
    ).hexdigest()

    if not hmac.compare_digest(expected, query["X-Amz-Signature"]):
        return "signature does not match"
    return None


class FakeS3Handler(BaseHTTPRequestHandler):
    # HTTP/1.1, so that curl's "Expect: 100-continue" on PUT is honored.
    protocol_version = "HTTP/1.1"

    def log_message(self, format, *args):
        logger.debug("fake S3: " + format, *args)

    def _reply(self, code, body=b""):
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if body and self.command != "HEAD":
            self.wfile.write(body)

    def _object_name(self):
        # Path-style: /<bucket>/<key>
        path = urllib.parse.unquote(self.path.partition("?")[0])
        bucket, _, key = path.lstrip("/").partition("/")
        return bucket, key

    def _authorize(self):
        problem = check_presigned_request(
            self.command, self.path, self.headers.get("Host", "")
        )
        bucket, key = self._object_name()
        self.server.requests.append({
            "method": self.command,
            "bucket": bucket,
            "key": key,
            "problem": problem,
        })
        if problem is not None:
            logger.error(f"fake S3: rejecting {self.command} {self.path}: {problem}")
            self._reply(403, b"<Error><Code>SignatureDoesNotMatch</Code></Error>")
            return None
        if bucket != BUCKET or not key:
            self._reply(404, b"<Error><Code>NoSuchBucket</Code></Error>")
            return None
        return key

    def do_GET(self):
        key = self._authorize()
        if key is None:
            return
        with self.server.lock:
            data = self.server.objects.get(key)
        if data is None:
            self._reply(404, b"<Error><Code>NoSuchKey</Code></Error>")
        else:
            self._reply(200, data)

    def do_HEAD(self):
        self.do_GET()

    def do_PUT(self):
        # Read the body before (possibly) refusing, so the connection
        # stays in a sane state.
        length = int(self.headers.get("Content-Length", 0))
        data = self.rfile.read(length) if length else b""
        key = self._authorize()
        if key is None:
            return
        with self.server.lock:
            self.server.objects[key] = data
        self._reply(200)


def make_server_certificate(cert_dir: Path):
    """
    Make a self-signed certificate for 127.0.0.1, and lay out cert_dir as
    an OpenSSL CA directory (i.e., with a <subject-hash>.0 link) so that
    it can be used as X509_CERT_DIR.
    """
    cert_dir.mkdir(parents=True, exist_ok=True)
    key_path = cert_dir / "server.key"
    cert_path = cert_dir / "server.pem"
    subprocess.run(
        [
            "openssl", "req", "-x509", "-nodes",
            "-newkey", "rsa:2048",
            "-days", "1",
            "-subj", "/CN=127.0.0.1",
            "-addext", "subjectAltName=IP:127.0.0.1",
            "-addext", "basicConstraints=critical,CA:TRUE",
            "-keyout", str(key_path),
            "-out", str(cert_path),
        ],
        check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    subject_hash = subprocess.run(
        ["openssl", "x509", "-hash", "-noout", "-in", str(cert_path)],
        check=True, stdout=subprocess.PIPE, text=True,
    ).stdout.strip()
    (cert_dir / f"{subject_hash}.0").symlink_to(cert_path.name)

    # The plugin may run as a different user than this test.
    cert_dir.chmod(0o755)
    cert_path.chmod(0o644)
    return cert_path, key_path


#
# Fixtures.
#

@standup
def cert_dir(test_dir):
    return test_dir / "s3-ca"


@standup
def s3_server(cert_dir):
    cert_path, key_path = make_server_certificate(cert_dir)

    server = ThreadingHTTPServer(("127.0.0.1", 0), FakeS3Handler)
    server.daemon_threads = True
    server.lock = threading.Lock()
    server.requests = []
    server.objects = {INPUT_KEY: INPUT_CONTENTS.encode("utf-8")}

    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(certfile=str(cert_path), keyfile=str(key_path))
    server.socket = context.wrap_socket(server.socket, server_side=True)

    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        yield server
    finally:
        server.shutdown()
        server.server_close()


@standup
def s3_prefix(s3_server):
    return f"s3://127.0.0.1:{s3_server.server_address[1]}/{BUCKET}"


@standup
def condor(test_dir, cert_dir, s3_server):
    master_env = {"X509_CERT_DIR": str(cert_dir)}
    # Don't let a proxy in the environment intercept the plugin's requests.
    for var in ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY"):
        if var in os.environ:
            master_env[var] = ""
    with Condor(
        local_dir=test_dir / "condor",
        config={
            "ENABLE_URL_TRANSFERS": "TRUE",
            "SIGN_S3_URLS": "TRUE",
            "STARTER_DEBUG": "D_FULLDEBUG",
            "SHADOW_DEBUG": "D_FULLDEBUG",
        },
        master_env=master_env,
    ) as condor:
        yield condor


@standup
def credential_files(test_dir):
    access_key_file = test_dir / "s3.access-key-id"
    secret_key_file = test_dir / "s3.secret-access-key"
    access_key_file.write_text(ACCESS_KEY_ID + "\n")
    secret_key_file.write_text(SECRET_ACCESS_KEY + "\n")
    for f in (access_key_file, secret_key_file):
        f.chmod(0o600)
    return access_key_file, secret_key_file


@standup
def job_script(test_dir):
    script = test_dir / "s3_job.sh"
    script.write_text(
        "#!/bin/sh\n"
        "set -e\n"
        "cat input.txt > output.txt\n"
        f"printf '{JOB_SUFFIX.rstrip()}\\n' >> output.txt\n"
    )
    script.chmod(0o755)
    return script


#
# Each test case is a way of telling HTCondor to send output.txt to S3;
# map from the case to (submit commands, key where output.txt should land).
#
OUTPUT_METHODS = {
    "transfer_output_remaps": lambda prefix: (
        {
            "transfer_output_files": "output.txt",
            "transfer_output_remaps": f'"output.txt = {prefix}/remapped/$(ClusterId).txt"',
        },
        "remapped/{cluster}.txt",
    ),
    "output_destination": lambda prefix: (
        {
            "transfer_output_files": "output.txt",
            "output_destination": f"{prefix}/destination/$(ClusterId)/",
        },
        "destination/{cluster}/output.txt",
    ),
}


@action(params={name: name for name in OUTPUT_METHODS})
def output_method(request):
    return request.param


@action
def s3_job(condor, test_dir, s3_server, s3_prefix, credential_files, job_script, output_method):
    access_key_file, secret_key_file = credential_files
    output_commands, output_key_pattern = OUTPUT_METHODS[output_method](s3_prefix)

    description = {
        "universe": "vanilla",
        "executable": str(job_script),
        "log": str(test_dir / f"s3_job.{output_method}.log"),
        "should_transfer_files": "YES",
        "when_to_transfer_output": "ON_EXIT",
        "transfer_input_files": f"{s3_prefix}/{INPUT_KEY}",
        "s3_access_key_id_file": str(access_key_file),
        "s3_secret_access_key_file": str(secret_key_file),
        "request_cpus": "1",
        "request_memory": "64",
        "request_disk": "64",
    }
    description.update(output_commands)

    request_count_before = len(s3_server.requests)
    handle = condor.submit(description)
    assert handle.wait(
        condition=ClusterState.all_complete,
        fail_condition=ClusterState.any_held,
        timeout=180,
    ), f"job did not complete; requests seen: {s3_server.requests[request_count_before:]}"

    output_key = output_key_pattern.format(cluster=handle.clusterid)
    return {
        "handle": handle,
        "output_key": output_key,
        "requests": s3_server.requests[request_count_before:],
    }


@action
def bad_key_job(condor, test_dir, s3_server, s3_prefix, credential_files, job_script):
    # Same access key, wrong secret: HTCondor will happily sign the URL,
    # but the server must refuse it, and the job must go on hold.  This
    # makes sure the fake server is actually checking signatures.
    access_key_file, _ = credential_files
    wrong_secret_file = test_dir / "s3.wrong-secret-access-key"
    wrong_secret_file.write_text("not-the-secret-key\n")
    wrong_secret_file.chmod(0o600)

    request_count_before = len(s3_server.requests)
    handle = condor.submit({
        "universe": "vanilla",
        "executable": str(job_script),
        "log": str(test_dir / "bad_key_job.log"),
        "should_transfer_files": "YES",
        "transfer_input_files": f"{s3_prefix}/{INPUT_KEY}",
        "s3_access_key_id_file": str(access_key_file),
        "s3_secret_access_key_file": str(wrong_secret_file),
        "request_cpus": "1",
        "request_memory": "64",
        "request_disk": "64",
    })
    assert handle.wait(
        condition=ClusterState.any_held,
        fail_condition=ClusterState.any_complete,
        timeout=180,
    )
    ads = handle.query(projection=["HoldReason", "HoldReasonCode"])
    yield {
        "hold_reason": ads[0].get("HoldReason", ""),
        "requests": s3_server.requests[request_count_before:],
    }
    handle.remove()


#
# Tests.
#

@pytest.mark.skipif(
    ThreadingHTTPServer is None,
    reason="http.server.ThreadingHTTPServer is not available",
)
class TestS3URLTransfer:
    def test_bad_signature_is_refused(self, bad_key_job):
        assert len(bad_key_job["requests"]) >= 1
        assert all(r["problem"] == "signature does not match" for r in bad_key_job["requests"])
        assert "Transfer input files failure" in bad_key_job["hold_reason"]
        assert "403" in bad_key_job["hold_reason"]

    def test_all_requests_were_signed_correctly(self, s3_job):
        problems = [r for r in s3_job["requests"] if r["problem"] is not None]
        assert problems == []

    def test_input_was_downloaded_from_s3(self, s3_job):
        gets = [
            r for r in s3_job["requests"]
            if r["method"] == "GET" and r["key"] == INPUT_KEY
        ]
        assert len(gets) >= 1

    def test_output_was_uploaded_to_s3(self, s3_job, s3_server):
        puts = [
            r for r in s3_job["requests"]
            if r["method"] == "PUT" and r["key"] == s3_job["output_key"]
        ]
        assert len(puts) >= 1

        with s3_server.lock:
            data = s3_server.objects.get(s3_job["output_key"])
        assert data is not None, f"objects in bucket: {sorted(s3_server.objects)}"
        # The output is the input as the job saw it plus the job's own
        # line, so this also proves the input made it into the sandbox.
        assert data.decode("utf-8") == INPUT_CONTENTS + JOB_SUFFIX
