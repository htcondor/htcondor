import getpass
import htcondor2 as htcondor
import os
import sys
import stat
import tempfile
import time
import shutil
import math
import argparse

from htcondor_cli.histogram import print_job_event_histogram, HistogramMode

from htcondor2._utils.ansi import Color, colorize, bold, stylize, AnsiOptions
from datetime import datetime, timedelta
from pathlib import Path

from htcondor_cli.eventlog import convert_seconds_to_dhms
from htcondor_cli.noun import Noun
from htcondor_cli.verb import Verb
from htcondor_cli import JobStatus
from htcondor_cli import TMP_DIR
from htcondor_cli import MutualExclusionArgs
from htcondor_cli.utils import readable_time

JSM_HTC_DAG_SUBMIT = 4

def FormatTime(time):
    """
    Convert integer into time display string as 'n days hh:mm:ss'
    """
    out = convert_seconds_to_dhms(time)
    parts = out.split("+")
    days_display = ""
    if int(parts[0]) > 0:
        days_display = f"{parts[0]} days" if int(parts[0]) > 1 else "1 day"
    return f"{days_display} and {parts[1]}"

class Submit(Verb):
    """
    Submits a job when given a submit file
    """

    options = {
        "dag_filename": {
            "args": ("dag_filename",),
            "help": "DAG file",
        },
    }

    def __init__(self, logger, dag_filename, **options):
        # Make sure the specified DAG file exists and is readable
        dag_file = Path(dag_filename)
        if not dag_file.exists():
            raise FileNotFoundError(f"Could not find file: {str(dag_file)}")
        if os.access(dag_file, os.R_OK) is False:
            raise PermissionError(f"Could not access file: {str(dag_file)}")

        # Get schedd
        schedd = htcondor.Schedd()

        # Submit the DAG to the local schedd
        submit_description = htcondor.Submit.from_dag(dag_filename)
        # Set s_method to HTC_DAG_SUBMIT
        submit_description.setSubmitMethod(JSM_HTC_DAG_SUBMIT,True)

        try:
            cluster_info = schedd.submit(submit_description)
            logger.info(f"DAG {cluster_info.cluster()} was submitted.")
        except Exception as e:
            raise RuntimeError(f"Error submitting DAG:\n{str(e)}")


class Status(Verb):
    """
    Shows current status of a DAG when given a DAG id
    """

    options = {
        "dag_id": {
            "args": ("dag_id",),
            "help": "DAG ID",
        },
    }

    def multi(self, num, past=False):
        if num > 1 and not past:
            return f"{num:3.0f} are"
        elif num > 1 and past:
            return f"{num:3.0f} have"
        elif not past:
            return f"{num:3.0f} is"
        else:
            return f"{num:3.0f} has"

    def __init__(self, logger, dag_id, **options):
        dag = None
        job_status = { 1:"idle", 2:"running", 3:"removed from the queue", 4:"is completed", 5:"held", 6:"transfering output", 7:"suspended" }
        dagman_status = { 0:"is running normally.",
                          1:"had an error occur.",
                          2:"had at least one node fail.",
                          3:"is aborting because it recieved a DAG abort value.",
                          4:"has recieved a signal to be remove.",
                          5:"has detected a cycle.",
                          6:"has been halted."}

        # Get schedd
        schedd = htcondor.Schedd()

        attributes = [
            # Projection of attributes needed: Basic Job information
            "JobStartDate", "JobStatus", "EnteredCurrentStatus", "HoldReason", "JobBatchName", "JobCoolDownExpiration",
            # DAG Node information
            "DAG_NodesTotal", "DAG_NodesDone", "DAG_NodesFailed", "DAG_NodesPostrun", "DAG_NodesPrerun", "DAG_NodesQueued", "DAG_NodesReady", "DAG_NodesUnready", "DAG_NodesFutile",
            # DAG job information
            "DAG_JobsSubmitted", "DAG_JobsIdle", "DAG_JobsHeld", "DAG_JobsRunning", "DAG_JobsCompleted",
            "DAG_JobsTransferringInput", "DAG_JobsTransferringOutput", "DAG_JobsTransferQueued",
            # General DAG information
            "DAG_InRecovery", "DAG_Status", "DAG_AdUpdateTime"
        ]

        # Query schedd
        try:
            dag = schedd.query(
                constraint=f"ClusterId == {dag_id}",
                projection=attributes
            )
        except IndexError:
            raise RuntimeError(f"No DAG found for ID {dag_id}.")
        except Exception as e:
            raise RuntimeError(f"Error looking up DAG status: {str(e)}")
        if len(dag) == 0:
            raise RuntimeError(f"No DAG found for ID {dag_id}.")

        # Make sure this is a DAGMan job by verifying the DAG_NodesTotal attribute exists
        if "DAG_NodesTotal" not in dag[0]:
            raise RuntimeError(f"Job {dag_id} is not a DAG")

        ad = dag[0]
        dag_file = ad.get("JobBatchName", "UNKNOWN+1").rsplit("+",1)[0]

        cool_down = ad.get("JobCoolDownExpiration")

        # Now, produce DAG status
        if JobStatus[dag[0]['JobStatus']] == "RUNNING":
            # Check update time
            max_update_time = 600
            update_time = datetime.now() - datetime.fromtimestamp(ad.get("DAG_AdUpdateTime", datetime.now()))
            if update_time.total_seconds() > max_update_time:
                logger.info(colorize(f"Warning: DAG information for ID {dag_id} has not been updated for {FormatTime(update_time.total_seconds())}.", Color.RED))
                logger.info(colorize("         Information may be outdated. This indicates a possible issue with the DAG job.", Color.RED))
            # Check recovery
            if int(dag[0]["DAG_InRecovery"]) == 1:
                logger.info(f"DAG {dag_id} [{dag_file}] is in recovery mode and attempting to restore previous progress.")
            else:
                job_running_time = datetime.now() - datetime.fromtimestamp(dag[0]["JobStartDate"])
                dag_state = "running"
                # Check if halted
                if dag[0]["DAG_Status"] == 6:
                    dag_state = "halted"
                logger.info(f"DAG {dag_id} [{dag_file}] has been {dag_state} for {FormatTime(job_running_time.total_seconds())}")
        elif JobStatus[dag[0]['JobStatus']] == "COMPLETED":
            completion_date = datetime.fromtimestamp(dag[0]["EnteredCurrentStatus"]).strftime("%Y-%m-%d %H:%M:%S")
            logger.info(f"DAG {dag_id} [{dag_file}] completed {completion_date}")
        elif JobStatus[dag[0]['JobStatus']] == "IDLE" and cool_down is not None and cool_down >= time.time():
            remainder = cool_down - time.time()
            logger.info(f"DAG {dag_id} [{dag_file}] is in cool down. Remaining time: {readable_time(remainder)}")
        else:
            job_status_time = datetime.now() - datetime.fromtimestamp(dag[0]["EnteredCurrentStatus"])
            logger.info(f"DAG {dag_id} [{dag_file}] has been {job_status[dag[0]['JobStatus']]} for {FormatTime(job_status_time.total_seconds())}")
            if JobStatus[dag[0]['JobStatus']] == "HELD":
                logger.info(f"Hold Reason: {dag[0]['HoldReason']}")

        # DAGMan only advertises transfer counts when it is tracking them. These jobs are
        # not included in DAG_JobsIdle or DAG_JobsRunning. Queued transfers are also counted
        # as transferring input or output.
        tracks_xfers = all(
            attr in ad for attr in ["DAG_JobsTransferringInput", "DAG_JobsTransferringOutput", "DAG_JobsTransferQueued"]
        )
        n_xfer_queued = ad.get("DAG_JobsTransferQueued", 0)
        n_xfer_input = ad.get("DAG_JobsTransferringInput", 0)
        n_xfer_output = ad.get("DAG_JobsTransferringOutput", 0)

        # Otherwise, query for subjobs of this DAG that are in a file transfer state.
        # TransferQueued, TransferringInput, and TransferringOutput are boolean attributes
        # set on the job ad (used by condor_q -io); JobStatus==6 is never actually set.
        # These jobs are likely already counted in DAG_JobsIdle or DAG_JobsRunning, so
        # they are shown as supplementary context rather than separate totals.
        if not tracks_xfers and ad.get('DAG_JobsSubmitted', 0) > 0:
            try:
                xfer_jobs = schedd.query(
                    constraint=f"DAGManJobId == {dag_id} && (TransferQueued =?= true || TransferringInput =?= true || TransferringOutput =?= true)",
                    projection=["TransferQueued", "TransferringInput", "TransferringOutput"]
                )
                for j in xfer_jobs:
                    if j.get("TransferQueued"):
                        n_xfer_queued += 1
                    if j.get("TransferringInput"):
                        n_xfer_input += 1
                    if j.get("TransferringOutput"):
                        n_xfer_output += 1
            except Exception:
                pass

        # Show some information about the jobs running under this DAG
        if ad.get('DAG_JobsSubmitted') != None:
            failed_jobs = ad.get('DAG_JobsSubmitted', 0) - ad.get('DAG_JobsIdle', 0) - ad.get('DAG_JobsHeld', 0) - ad.get('DAG_JobsRunning', 0) - ad.get('DAG_JobsCompleted', 0)
            if tracks_xfers:
                failed_jobs -= n_xfer_input + n_xfer_output
            logger.info(f"DAG has submitted {dag[0]['DAG_JobsSubmitted']} job(s), of which:")
            if ad.get('DAG_JobsIdle', 0) > 0:
                logger.info(f"\t    {self.multi(ad.get('DAG_JobsIdle'))} submitted and waiting for resources.")
            if ad.get('DAG_JobsHeld', 0) > 0:
                logger.info(f"\t    {self.multi(ad.get('DAG_JobsHeld'))} held.")
            if ad.get('DAG_JobsRunning', 0) > 0:
                logger.info(f"\t    {self.multi(ad.get('DAG_JobsRunning'))} running.")
            if ad.get('DAG_JobsCompleted', 0) > 0:
                logger.info(f"\t    {self.multi(ad.get('DAG_JobsCompleted'),True)} completed.")
            if failed_jobs > 0:
                logger.info(f"\t    {self.multi(failed_jobs,True)} failed.")
            if n_xfer_queued > 0:
                logger.info(f"\t    {self.multi(n_xfer_queued)} in the file transfer queue.")
            if n_xfer_input > 0:
                logger.info(f"\t    {self.multi(n_xfer_input)} transferring input files to the EP.")
            if n_xfer_output > 0:
                logger.info(f"\t    {self.multi(n_xfer_output)} transferring output files back.")

        # Show some information about the nodes running under this DAG
        if ad.get('DAG_NodesTotal') != None:
            bar_parts = { "success":{"char":"#", "color":Color.GREEN, "num":0},
                          "running":{"char":"=", "color":Color.CYAN, "num":0},
                          "ready"  :{"char":"»", "color":Color.BRIGHT_CYAN, "num":0},
                          "waiting":{"char":"-", "color":Color.BRIGHT_WHITE, "num":0},
                          "futile" :{"char":"!", "color":Color.YELLOW, "num":0},
                          "failure":{"char":"!", "color":Color.RED, "num":0}}
            logger.info(f"DAG contains {ad.get('DAG_NodesTotal')} node(s) total, of which:")
            nodes_running = ad.get('DAG_NodesPrerun', 0) + ad.get('DAG_NodesQueued', 0) + ad.get('DAG_NodesPostrun', 0)
            key = "?"
            if ad.get('DAG_NodesDone', 0) > 0:
                key = colorize(bar_parts['success']['char'], bar_parts['success']['color'])
                logger.info(f"\t[{key}] {self.multi(ad.get('DAG_NodesDone'),True)} completed.")
            if nodes_running > 0:
                running_parts = ""
                if ad.get('DAG_NodesPrerun', 0) > 0:
                    s = "s" if ad.get('DAG_NodesPrerun') > 1 else ""
                    running_parts = running_parts + f"{ad.get('DAG_NodesPrerun')} pre-script{s}"
                if ad.get('DAG_NodesQueued', 0) > 0:
                    s = "s" if ad.get('DAG_NodesQueued') > 1 else ""
                    div = ", " if len(running_parts) > 0 else ""
                    running_parts = running_parts + f"{div}{ad.get('DAG_NodesQueued')} job{s}"
                if ad.get('DAG_NodesPostrun', 0) > 0:
                    s = "s" if ad.get('DAG_NodesPostrun') > 1 else ""
                    div = ", " if len(running_parts) > 0 else ""
                    running_parts = running_parts + f"{div}{ad.get('DAG_NodesPostrun')} post-script{s}"
                key = colorize(bar_parts['running']['char'], bar_parts['running']['color'])
                logger.info(f"\t[{key}] {self.multi(nodes_running)} running: {running_parts}.")
            if ad.get('DAG_NodesReady', 0) > 0:
                key = colorize(bar_parts['ready']['char'], bar_parts['ready']['color'])
                logger.info(f"\t[{key}] {self.multi(ad.get('DAG_NodesReady'))} ready to start.")
            if ad.get('DAG_NodesUnready', 0) > 0:
                key = colorize(bar_parts['waiting']['char'], bar_parts['waiting']['color'])
                logger.info(f"\t[{key}] {self.multi(ad.get('DAG_NodesUnready'))} waiting on other nodes to finish.")
            if ad.get('DAG_NodesFutile', 0) > 0:
                key = colorize(bar_parts['futile']['char'], bar_parts['futile']['color'])
                logger.info(f"\t[{key}] {ad.get('DAG_NodesFutile'):3.0f} will never run.")
            if ad.get('DAG_NodesFailed', 0) > 0:
                key = colorize(bar_parts['failure']['char'], bar_parts['failure']['color'])
                logger.info(f"\t[{key}] {self.multi(ad.get('DAG_NodesFailed'),True)} failed.")

            bar_width = 50
            if sys.version_info.major >= 3:
                bar_width = round(shutil.get_terminal_size().columns / 2) - 2
            bar_parts["success"]["num"] = math.ceil((ad.get('DAG_NodesDone', 0) / ad.get('DAG_NodesTotal')) * bar_width)
            bar_parts["running"]["num"] = math.ceil((nodes_running / ad.get('DAG_NodesTotal')) * bar_width)
            bar_parts["ready"]["num"]   = math.ceil((ad.get('DAG_NodesReady', 0) / ad.get('DAG_NodesTotal')) * bar_width)
            bar_parts["waiting"]["num"] = math.ceil((ad.get('DAG_NodesUnready', 0) / ad.get('DAG_NodesTotal')) * bar_width)
            bar_parts["futile"]["num"]  = math.ceil((ad.get('DAG_NodesFutile', 0) / ad.get('DAG_NodesTotal')) * bar_width)
            bar_parts["failure"]["num"] = math.ceil((ad.get('DAG_NodesFailed', 0) / ad.get('DAG_NodesTotal')) * bar_width)
            largest_key = "success"
            remainder = bar_width
            for key,info in bar_parts.items():
                remainder = remainder - info["num"]
                if info["num"] > bar_parts[largest_key]["num"]:
                    largest_key = key
            if remainder > 0:
                bar_parts[largest_key]["num"] = bar_parts[largest_key]["num"] + remainder
            bar = "["
            for info in bar_parts.values():
                bar = bar + colorize((info["char"] * info["num"]), info["color"])
            bar = bar + "]"
            complete = (ad.get('DAG_NodesDone', 0) / ad.get('DAG_NodesTotal')) * 100
            possible = (1 - ((ad.get('DAG_NodesFutile', 0) + ad.get('DAG_NodesFailed', 0)) / ad.get('DAG_NodesTotal'))) * 100
            display_portion = ""
            if possible < 100.0:
                display_portion = f" Only {possible:.2f}% of the DAG can complete."
            logger.info(f"DAG {dagman_status[dag[0]['DAG_Status']]}{display_portion}")
            logger.info(f"{bar} DAG is {complete:.2f}% complete.")


class Halt(Verb):
    """
    Halt the progress of a DAG specified by a DAG id.
    """

    options = {
        "dag_id": {
            "args": ("dag_id",),
            "type": int,
            "help": "DAG ID",
        },
        "reason": {
            "args": ("-r", "--reason"),
            "type": str,
            "action": "store",
            "default": None,
            "metavar": "MESSAGE",
            "help": "Reason for halting specified DAG",
        },
        # Hidden option to completely pause a DAG
        "pause": {
            "args":("-p", "--pause"),
            "action": "store_true",
            "default": False,
            "help": argparse.SUPPRESS,
        }
    }

    def __init__(self, logger, dag_id, **options):
        dm = htcondor.DAGMan(dag_id)

        success, msg = dm.halt(options["reason"], options["pause"])

        if not success:
            raise RuntimeError(msg)

        logger.info(msg)


class Resume(Verb):
    """
    Resume progress of a halted DAG specified by a DAG id.
    """

    options = {
        "dag_id": {
            "args": ("dag_id",),
            "type": int,
            "help": "DAG ID",
        },
    }

    def __init__(self, logger, dag_id, **options):
        dm = htcondor.DAGMan(dag_id)

        success, msg = dm.resume()

        if not success:
            raise RuntimeError(msg)

        logger.info(msg)


class Histogram(Verb):
    """
    Displays a stacked histogram of job states over time from a DAG event log
    """

    options = {
        "dag_id": {
            "args": ("dag_id",),
            "type": int,
            "help": "DAG ID",
        },
        "histogram" : MutualExclusionArgs({
            "cumulative": {
                "args": ("-c", "--cumulative"),
                "action": "store_const",
                "dest": "hist_mode",
                "const": HistogramMode.CUMULATIVE,
                "default": HistogramMode.CUMULATIVE,
                "help": "Show cumulative job states over time (default mode)",
            },
            "instant": {
                "args": ("-i", "--instant"),
                "action": "store_const",
                "dest": "hist_mode",
                "const": HistogramMode.INSTANT,
                "default": HistogramMode.CUMULATIVE,
                "help": "Show state transitions per time bucket",
            },
        })
    }

    def __init__(self, logger, dag_id, **options):
        schedd = htcondor.Schedd()
        # Query schedd
        try:
            dag = schedd.query(
                constraint=f"ClusterId=={dag_id}",
                projection=["UserLog"]
            )[0]
        except IndexError:
            raise RuntimeError(f"No DAG found for ID {dag_id}.")
        except Exception as e:
            raise RuntimeError(f"Error looking up DAG status: {str(e)}")

        if len(dag) == 0:
            raise RuntimeError(f"No DAG found for ID {dag_id}.")

        log = dag["UserLog"].replace(".dagman.log", ".nodes.log")

        print_job_event_histogram(log, options["hist_mode"])

class Resources(Verb):
    """
    Shows resource usage for all jobs in a DAG
    """

    options = {
        "dag_id": {
            "args": ("dag_id",),
            "type": int,
            "help": "DAG ID",
        },
        "history": {
            "args": ("-history",),
            "action": "store_true",
            "default": False,
            "help": "Show jobs from the history file instead of the active queue",
        },
    }

    def _query_queue(self, logger, dag_id):
        """Query the active job queue for DAG node jobs."""
        schedd = htcondor.Schedd()

        try:
            dag = schedd.query(
                constraint=f"ClusterId == {dag_id}",
                projection=["DAG_NodesTotal", "JobBatchName"]
            )
        except Exception as e:
            raise RuntimeError(f"Error looking up DAG: {str(e)}")
        if len(dag) == 0:
            raise RuntimeError(f"No DAG found for ID {dag_id}.")
        if "DAG_NodesTotal" not in dag[0]:
            raise RuntimeError(f"Job {dag_id} is not a DAG")

        batch_name = dag[0].get("JobBatchName", "")
        constraint = f'JobBatchName == "{batch_name}" && DAG_NodesTotal is undefined'

        try:
            jobs = schedd.query(
                constraint=constraint,
                projection=["ClusterId", "ProcId", "DAGNodeName", "JobStatus",
                            "MemoryUsage", "RequestMemory", "NumJobStarts", "RemoteHost"]
            )
        except Exception as e:
            raise RuntimeError(f"Error querying DAG jobs: {str(e)}")

        if len(jobs) == 0:
            logger.info(f"DAG {dag_id} has no jobs in the queue.")
            return None

        jobs.sort(key=lambda j: (j.get("ClusterId", 0), j.get("ProcId", 0)))
        return jobs

    def _query_history(self, logger, dag_id):
        """Query the history file for DAG node jobs."""
        schedd = htcondor.Schedd()

        # Use the history filters so the schedd can use the librarian index

        # First, verify the DAG exists in history and get its batch name
        try:
            dag = list(schedd.history(
                jobs=dag_id,
                projection=["DAG_NodesTotal", "JobBatchName"],
                match=1,
            ))
        except Exception as e:
            raise RuntimeError(f"Error looking up DAG in history: {str(e)}")
        if len(dag) == 0:
            raise RuntimeError(f"No DAG found for ID {dag_id} in history.")
        if "DAG_NodesTotal" not in dag[0]:
            raise RuntimeError(f"Job {dag_id} is not a DAG")

        batch_name = dag[0].get("JobBatchName", "")
        if not batch_name:
            # Node jobs are found by batch name, so there is nothing to match
            logger.info(f"DAG {dag_id} has no batch name, so its jobs cannot be found in the history.")
            return None

        # Filter on batch name (not batch id) so a sub-DAG's id and jobs recorded
        # before JobBatchId existed still match. The constraint excludes the
        # DAGMan jobs themselves.
        try:
            jobs = list(schedd.history(
                batchnames=batch_name,
                constraint="DAG_NodesTotal is undefined",
                projection=["ClusterId", "ProcId", "DAGNodeName", "JobStatus",
                            "MemoryUsage", "RequestMemory", "NumJobStarts", "RemoteHost"],
            ))
        except Exception as e:
            raise RuntimeError(f"Error querying DAG jobs from history: {str(e)}")

        if len(jobs) == 0:
            logger.info(f"DAG {dag_id} has no jobs in the history.")
            return None

        jobs.sort(key=lambda j: (j.get("ClusterId", 0), j.get("ProcId", 0)))
        return jobs

    def __init__(self, logger, dag_id, **options):
        use_history = options.get("history", False)

        job_status = {
            1: "Idle",
            2: "Running",
            3: "Removed",
            4: "Completed",
            5: "Held",
            6: "Transferring",
            7: "Suspended",
        }

        if use_history:
            jobs = self._query_history(logger, dag_id)
        else:
            jobs = self._query_queue(logger, dag_id)

        if jobs is None:
            return

        # Print header and rows
        fmt = "{node:<20s}  {job_id:<10s}  {status:<13s}  {mem_usage:>9s}  {req_mem:>7s}  {starts:>6s}  {host}"
        header = fmt.format(
            node="NODE_NAME",
            job_id="JOB_ID",
            status="STATUS",
            mem_usage="MEM_USAGE",
            req_mem="REQ_MEM",
            starts="STARTS",
            host="REMOTE_HOST",
        )
        logger.info(header)

        total_running = 0
        total_idle = 0
        mem_util_sum = 0.0
        mem_util_count = 0

        for job in jobs:
            node_name = job.get("DAGNodeName", "?")
            if len(node_name) > 20:
                node_name = node_name[:20]
            job_id = f"{job.get('ClusterId', '?')}.{job.get('ProcId', '?')}"
            js = job.get("JobStatus", 0)
            status = job_status.get(js, "Unknown")
            if js == 2 or js == 6:
                total_running += 1
            elif js == 1:
                total_idle += 1
            if "MemoryUsage" in job:
                val = job.eval("MemoryUsage") if hasattr(job, "eval") else job["MemoryUsage"]
                mem_usage = str(int(val)) if val is not None else "-"
            else:
                mem_usage = "-"
                val = None
            if "RequestMemory" in job:
                req_val = job.eval("RequestMemory") if hasattr(job, "eval") else job["RequestMemory"]
                req_mem = str(int(req_val)) if req_val is not None else "-"
            else:
                req_mem = "-"
                req_val = None
            if val is not None and req_val is not None and req_val > 0:
                mem_util_sum += val / req_val
                mem_util_count += 1
            starts = str(job.get("NumJobStarts", 0))
            host = job.get("RemoteHost", "-")

            logger.info(fmt.format(
                node=node_name,
                job_id=job_id,
                status=status,
                mem_usage=mem_usage,
                req_mem=req_mem,
                starts=starts,
                host=host,
            ))

        # Print summary line
        total_jobs = len(jobs)
        parts = [f"Total {total_jobs} jobs; {total_running} running, {total_idle} idle"]
        if mem_util_count > 0:
            avg_util = mem_util_sum / mem_util_count * 100.0
            parts.append(f"avg memory utilization: {avg_util:.1f}%")
        logger.info("")
        logger.info("; ".join(parts))


class Throttle(Verb):
    """
    Change DAGMan's throttles.
    """
    options = {
        "dag_id": {
            "args": ("dag_id",),
            "type": int,
            "help": "DAG ID",
        },
        "max_nodes": {
            "args": ("--nodes",),
            "type": int,
            "action": "store",
            "dest": "max_nodes",
            "default": None,
            "metavar": "N",
            "help": "Set maximum number of submitted nodes.",
        },
        "max_idle": {
            "args": ("--idle",),
            "type": int,
            "action": "store",
            "dest": "max_idle",
            "default": None,
            "metavar": "N",
            "help": "Set maximum number of idle jobs.",
        },
        "max_pre": {
            "args": ("--pre",),
            "type": int,
            "action": "store",
            "dest": "max_pre",
            "default": None,
            "metavar": "N",
            "help": "Set maximum number of executing pre-scripts.",
        },
        "max_hold": {
            "args": ("--hold",),
            "type": int,
            "action": "store",
            "dest": "max_hold",
            "default": None,
            "metavar": "N",
            "help": "Set maximum number of executing hold-scripts.",
        },
        "max_post": {
            "args": ("--post",),
            "type": int,
            "action": "store",
            "dest": "max_post",
            "default": None,
            "metavar": "N",
            "help": "Set maximum number of executing post-scripts.",
        },
        "max_submits": {
            "args": ("--submissions",),
            "type": int,
            "action": "store",
            "dest": "max_submits",
            "default": None,
            "metavar": "N",
            "help": "Set maximum number of node submissions per submit interval.",
        },
    }

    def __init__(self, logger, dag_id, **options):
        dm = htcondor.DAGMan(dag_id)

        result = dm.throttle(**options)

        if isinstance(result, str):
            raise RuntimeError(f"ERROR: {result}")

        ATTR_TO_DISPLAY = {
            "DAGMan_MaxIdle": "Maximum Idle Jobs",
            "DAGMan_MaxPreScripts": "Maximum Pre Scripts",
            "DAGMan_MaxHoldScripts": "Maximum Hold Scripts",
            "DAGMan_MaxPostScripts": "Maximum Post Scripts",
            "DAGMan_MaxJobs": "Maximum Submitted Nodes",
            "DAGMan_MaxSubmitsPerInterval": "Maximum Submits Per Interval",
        }

        print(f"DAGMan {dag_id} set throttles:")

        for attr, value in result.items():
            display = ATTR_TO_DISPLAY.get(attr)
            if display is not None:
                print(f"\t{display.ljust(30, '-')}: {value}")


class DAG(Noun):
    """
    Run operations on HTCondor DAGs
    """

    class submit(Submit):
        pass

    class status(Status):
        pass

    class halt(Halt):
        pass

    class resume(Resume):
        pass

    class histogram(Histogram):
        pass

    class throttle(Throttle):
        pass

    class resources(Resources):
        pass

    @classmethod
    def verbs(cls):
        return [cls.submit, cls.status, cls.halt, cls.resume, cls.histogram, cls.throttle, cls.resources]


class DAGMan:
    """
    A :class:`DAGMan` holds internal operations related to DAGMan jobs
    """


    @staticmethod
    def get_files(dagman_id):
        """
        Retrieve the filenames of a DAGs output and event logs based on
        DAGMan cluster id
        """

        dag, iwd, log, out = None, None, None, None

        # Get schedd
        schedd = htcondor.Schedd()

        env = schedd.query(
            constraint=f"ClusterId == {dagman_id}",
            projection=["Env", "Iwd"],
        )

        if env:
            iwd = env[0]["Iwd"]
            env = dict(item.split("=", 1) for item in env[0]["Env"].split(";"))
            out = Path(iwd) / Path(os.path.split(env["_CONDOR_DAGMAN_LOG"])[1])
            log = Path(str(out).replace(".dagman.out", ".nodes.log"))
            dag = Path(str(out).replace(".dagman.out", ""))

        return str(dag), str(out), str(log)


    @staticmethod
    def write_slurm_dag(jobfile, runtime, email):

        sendmail_sh = "#!/bin/sh\n"
        if email is not None:
            sendmail_sh += f"\necho -e '$2' | mail -v -s '$1' {email}\n"

        with open(TMP_DIR / "sendmail.sh", "w") as sendmail_sh_file:
            sendmail_sh_file.write(sendmail_sh)
        st = os.stat(TMP_DIR / "sendmail.sh")
        os.chmod(TMP_DIR / "sendmail.sh", st.st_mode | stat.S_IEXEC)

        slurm_config = "DAGMAN_USE_DIRECT_SUBMIT = True\nDAGMAN_USE_STRICT = 0\n"
        with open(TMP_DIR / "slurm_submit.config", "w") as slurm_config_file:
            slurm_config_file.write(slurm_config)

        slurm_dag = f"""JOB A {{
    executable = sendmail.sh
    arguments = \\\"Job submitted to run on Slurm\\\" \\\"Your job ({jobfile}) has been submitted to run on a Slurm resource\\\"
    universe = local
    output = job-A-email.$(cluster).$(process).out
    request_disk = 10M
}}
JOB B {{
    executable = /home/chtcshare/hobblein/hobblein_remote.sh
    universe = grid
    grid_resource = batch slurm hpclogin1.chtc.wisc.edu
    transfer_executable = false
    output = job-B.$(Cluster).$(Process).out
    error = job-B.$(Cluster).$(Process).err
    log = job-B.$(Cluster).$(Process).log
    annex_runtime = {runtime}
    annex_node_count = 1
    annex_name = {getpass.getuser()}-annex
    annex_user = {getpass.getuser()}
    # args: <node count> <run time> <annex name> <user>
    arguments = $(annex_node_count) $(annex_runtime) $(annex_name) $(annex_user)
    +NodeNumber = $(annex_node_count)
    +BatchRuntime = $(annex_runtime)
    request_disk = 30
    notification = NEVER
}}
JOB C {jobfile} DIR {os.getcwd()}
JOB D {{
    executable = sendmail.sh
    arguments = \\\"Job completed run on Slurm\\\" \\\"Your job ({jobfile}) has completed running on a Slurm resource\\\"
    universe = local
    output = job-D-email.$(cluster).$(process).out
    request_disk = 10M
}}

PARENT A CHILD B C
PARENT B C CHILD D

CONFIG slurm_submit.config

VARS C Requirements="(Facility == \\\"CHTC_Slurm\\\")"
VARS C +MayUseSlurm="True"
VARS C +WantFlocking="True"
"""

        with open(TMP_DIR / "slurm_submit.dag", "w") as dag_file:
            dag_file.write(slurm_dag)


    @staticmethod
    def write_ec2_dag(jobfile, runtime, email):

        sendmail_sh = "#!/bin/sh\n"
        if email is not None:
            sendmail_sh += f"\necho -e '$2' | mail -v -s '$1' {email}\n"

        with open(TMP_DIR / "sendmail.sh", "w") as sendmail_sh_file:
            sendmail_sh_file.write(sendmail_sh)
        st = os.stat(TMP_DIR / "sendmail.sh")
        os.chmod(TMP_DIR / "sendmail.sh", st.st_mode | stat.S_IEXEC)

        ec2_annex_sh = f"""#!/bin/sh

yes | /usr/bin/condor_annex -count 1 -duration $1 -annex-name EC2Annex-{int(time.time())}
"""
        with open(TMP_DIR / "ec2_annex.sh", "w") as ec2_annex_sh_file:
            ec2_annex_sh_file.write(ec2_annex_sh)
        st = os.stat(TMP_DIR / "ec2_annex.sh")
        os.chmod(TMP_DIR / "ec2_annex.sh", st.st_mode | stat.S_IEXEC)

        ec2_config = "DAGMAN_USE_DIRECT_SUBMIT = True\nDAGMAN_USE_STRICT = 0\n"
        with open(TMP_DIR / "ec2_submit.config", "w") as ec2_config_file:
            ec2_config_file.write(ec2_config)

        ec2_dag = f"""JOB A {{
    executable = sendmail.sh
    arguments = \\\"Job submitted to run on EC2\\\" \\\"Your job ({jobfile}) has been submitted to run on a EC2 resource\\\"
    universe = local
    output = job-A-email.$(cluster).$(process).out
    request_disk = 10M
}}
JOB B {{
    executable = ec2_annex.sh
    arguments = {runtime}
    output = job-B-ec2_annex.$(Cluster).$(Process).out
    error = job-B-ec2_annex.$(Cluster).$(Process).err
    log = ec2_annex.log
    universe = local
    request_disk = 10M
}}
JOB C {jobfile} DIR {os.getcwd()}
JOB D {{
    executable = sendmail.sh
    arguments = \\\"Job completed run on EC2\\\" \\\"Your job ({jobfile}) has completed running on a EC2 resource\\\"
    universe = local
    output = job-D-email.$(cluster).$(process).out
    request_disk = 10M
}}

PARENT A CHILD B C
PARENT B C CHILD D

CONFIG ec2_submit.config

VARS C Requirements="(EC2InstanceID =!= undefined) && (TRUE || TARGET.OpSysMajorVer)"
VARS C +MayUseAWS="True"
VARS C +WantFlocking="True"
"""

        with open(TMP_DIR / "ec2_submit.dag", "w") as dag_file:
            dag_file.write(ec2_dag)
