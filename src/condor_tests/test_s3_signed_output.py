#!/usr/bin/env pytest

#
# When the AP signs s3:// output URLs for the EP, the EP first sends a
# TransferCommand::Other with a fake empty filename.  The AP must not reject
# that empty filename as an illegal sandbox path; otherwise every such job
# goes on hold after its (successful) upload.
#
# The upload itself is handled by a fake https plug-in, so no network or
# real S3 service is needed: we only check that the job completes and that
# the plug-in was handed a signed https URL.
#

import os
import textwrap

from ornithology import (
    action,
    write_file,
    format_script,
    Condor,
    ClusterState,
)

import logging
logger = logging.getLogger(__name__)
logger.setLevel(logging.DEBUG)


FAKE_HTTPS_PLUGIN = """
#!/usr/bin/env python3

import sys
import time
import classad2 as classad

def capabilities():
    ad = {
        'MultipleFileSupport': True,
        'PluginType': 'FileTransfer',
        'SupportedMethods': 'https',
        'Version': '1.0.0',
    }
    sys.stdout.write(classad.ClassAd(ad).printOld())

if __name__ == '__main__':
    if len(sys.argv) == 2 and sys.argv[1] == '-classad':
        capabilities()
        sys.exit(0)

    args = [a for a in sys.argv[1:] if a != '-upload']
    infile = args[args.index('-infile') + 1]
    outfile = args[args.index('-outfile') + 1]

    with open(infile, 'r') as f:
        ads = list(classad.parseAds(f))

    with open(outfile, 'w') as out, open('{record}', 'a') as record:
        for ad in ads:
            url = ad['Url']
            record.write(url + '\\n')
            now = int(time.time())
            result = {
                'TransferSuccess': True,
                'TransferProtocol': 'https',
                'TransferType': 'upload',
                'TransferFileName': ad['LocalFileName'],
                'TransferFileBytes': 0,
                'TransferTotalBytes': 0,
                'TransferStartTime': now,
                'TransferEndTime': now,
                'ConnectionTimeSeconds': 0,
                'TransferUrl': url,
            }
            out.write(str(classad.ClassAd(result)))
    sys.exit(0)
"""


@action
def url_record(test_dir):
    return test_dir / "uploaded_urls.txt"


@action
def fake_https_plugin(test_dir, url_record):
    path = test_dir / "fake_https_plugin.py"
    write_file(path, format_script(FAKE_HTTPS_PLUGIN.replace('{record}', str(url_record))))
    return path


@action
def the_condor(test_dir, fake_https_plugin):
    with Condor(
        local_dir=test_dir / "condor",
        config={
            # Only the fake plug-in handles https here, so the
            # signed upload never leaves the machine.
            "FILETRANSFER_PLUGINS": str(fake_https_plugin),
            "SIGN_S3_URLS": "TRUE",
        },
    ) as condor:
        yield condor


@action
def the_job_script(test_dir):
    path = test_dir / "make_output.sh"
    script = """
        #!/bin/bash
        echo hello > result.txt
        exit 0
    """
    write_file(path, format_script(script))
    return path


@action
def the_credentials(test_dir):
    access = test_dir / "access_key"
    secret = test_dir / "secret_key"
    write_file(access, "AKIAEXAMPLEEXAMPLE00")
    write_file(secret, "exampleexampleexampleexampleexample00000")
    os.chmod(access, 0o600)
    os.chmod(secret, 0o600)
    return (access, secret)


@action
def the_completed_job(the_condor, test_dir, the_job_script, the_credentials):
    access, secret = the_credentials
    description = {
        "executable":                   str(the_job_script),
        "should_transfer_files":        "YES",
        "when_to_transfer_output":      "ON_EXIT",
        "transfer_output_files":        "result.txt",
        "output_destination":           "s3://s3.example.invalid/bucket/prefix/",
        "aws_access_key_id_file":       str(access),
        "aws_secret_access_key_file":   str(secret),
        "aws_region":                   "us-east-1",
        "log":                          str(test_dir / "job.log"),
        "output":                       str(test_dir / "job.out"),
        "error":                        str(test_dir / "job.err"),
    }

    job = the_condor.submit(description=description, count=1)
    job.wait(
        verbose=True,
        timeout=120,
        condition=ClusterState.all_complete,
        fail_condition=ClusterState.any_held,
    )
    yield job
    job.remove()


class TestS3SignedOutput:

    def test_job_completes_without_hold(self, the_completed_job):
        assert the_completed_job.state.all_complete()

    def test_plugin_got_signed_https_url(self, the_completed_job, url_record):
        urls = url_record.read_text().split()
        logger.debug(f"uploaded URLs: {urls}")
        assert any(
            u.startswith("https://s3.example.invalid/") and "X-Amz-Signature=" in u
            for u in urls
        )
