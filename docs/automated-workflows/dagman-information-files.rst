Informational Files
===================

.. sidebar:: Example Metrics File Contents

    .. tabs::

        .. code-tab:: json Version 2

            {
                "client":"condor_dagman",
                "version":"24.2.0",
                "type":"metrics",
                "metrics_version":2,
                "start_time":1729028927.766,
                "end_time":1729028968.913,
                "duration":41.147,
                "exitcode":0,
                "dagman_id":"69",
                "parent_dagman_id":"42",
                "rescue_dag_number":0,
                "has_final_node":false,
                "nodes":2,
                "nodes_failed":0,
                "nodes_succeeded":2,
                "dag_nodes":0,
                "dag_nodes_failed":0,
                "dag_nodes_succeeded":0,
                "provisioner_nodes":0,
                "service_nodes":1,
                "service_nodes_failed":0,
                "service_nodes_succeeded":1,
                "total_nodes":3,
                "total_nodes_run":3,
                "jobs_submitted":3,
                "jobs_succeeded":3,
                "jobs_failed":0,
                "DagStatus":0
            }

        .. code-tab:: json Version 1

            {
                "client":"condor_dagman",
                "version":"24.2.0",
                "planner":"",
                "planner_version":"",
                "type":"metrics",
                "wf_uuid":"",
                "root_wf_uuid":"",
                "start_time":1729028927.766,
                "end_time":1729028968.913,
                "duration":41.147,
                "exitcode":0,
                "dagman_id":"69",
                "parent_dagman_id":"42",
                "rescue_dag_number":0,
                "jobs":2,
                "jobs_failed":0,
                "jobs_succeeded":2,
                "dag_jobs":0,
                "dag_jobs_failed":0,
                "dag_jobs_succeeded":0,
                "total_jobs":2,
                "total_jobs_run":2,
                "DagStatus":0
            }

:index:`workflow metrics<single: DAGMan; Workflow metrics>`

Workflow Metrics
----------------

For every DAG, a JSON formatted metrics file named ``<DAG description file>.metrics``
is created when DAGMan exits. In a workflow with nested DAGs, each nested DAG
will create its own metrics file. The metrics file will contain the following
information:

-  ``client``: The name of the client workflow software (:tool:`condor_dagman`).
-  ``version``: The version of the client workflow software (:tool:`condor_dagman`).
-  ``type``: The type of data, ``"metrics"``.
-  ``metrics_version``: The version of the metrics file.
-  ``start_time``: The start time of the client, in epoch seconds, with millisecond
   precision.
-  ``end_time``: The end time of the client, in epoch seconds, with millisecond
   precision.
-  ``duration``: The duration of the client, in seconds, with millisecond precision.
-  ``exitcode``: The :tool:`condor_dagman` exit code.
-  ``dagman_id``: The :tool:`condor_dagman` instance's :ad-attr:`ClusterId` value.
-  ``parent_dagman_id``: The :ad-attr:`ClusterId` value of this DAG's parent
   :tool:`condor_dagman` instance; empty if this DAG is not a SUBDAG.
-  ``rescue_dag_number``: The number of the Rescue DAG being run; 0 if not running
   a Rescue DAG.
-  ``has_final_node``: A boolean representing whether the DAG has a final node.
-  ``nodes``: The number of nodes in the DAG description file, not including SUBDAG or
   SERVICE nodes.
-  ``nodes_failed``: The number of failed nodes in the workflow, not including
   SUBDAG or service nodes.
-  ``nodes_succeeded``: The number of successful nodes in the workflow, not including
   SUBDAG or SERVICE nodes; this includes jobs that succeeded after retries.
-  ``dag_nodes``: The number of SUBDAG nodes in the DAG description file.
-  ``dag_nodes_failed``: The number of SUBDAG nodes that failed.
-  ``dag_nodes_succeeded``: The number of SUBDAG nodes that succeeded.
-  ``provisioner_nodes``: The count of PROVISIONER nodes in the DAG. Currently can
   only be ``1`` or ``0``. Note, these nodes are counted in the normal ``nodes`` metrics.
-  ``service_nodes``: The number of SERVICE nodes in the DAG description file.
-  ``service_nodes_failed``: The number of failed service nodes in the workflow.
-  ``service_nodes_succeeded``: The number of service nodes that succeeded.
-  ``total_nodes``: The total number of nodes in the DAG description file.
-  ``total_nodes_run``: The total number of nodes executed in a DAG.
-  ``jobs_submitted``: The total number of jobs DAGMan submitted.
-  ``jobs_succeeded``: The total number of jobs managed by DAGMan that exited with code ``0``.
-  ``jobs_failed``: The total number of jobs managed by DAGMan that failed execution.
-  ``dag_status``: The final :ad-attr:`DAG_Status` of the DAG.

If :macro:`DAGMAN_REPORT_GRAPH_METRICS[and DAGMan metrics file]` is set to True then the
following additional metrics will be recorded:

-  ``graph_height``: The height of the DAG.
-  ``graph_width``: The width of the DAG.
-  ``graph_num_edges``: The number of edges (connections) in the DAG.
-  ``graph_num_vertices``: The number of vertices (nodes) in the DAG.

.. note::

    The metrics file has two versions due to a shift in terminology, as V1 refers
    to ``nodes`` as ``jobs`` for the attribute names included in the metrics json.
    To have DAGMan write V1 metrics, set :macro:`DAGMAN_METRICS_FILE_VERSION` = ``1``.

.. sidebar:: Sample Node Status File Contents

    .. code-block:: condor-classad
        :caption: Example node status file contents

        [
          MyType = "DagStatus";
          DagFiles = { "diamond.dag" };
          Timestamp = 1399674138;
          DagStatus = 3;
          DagStatusDetails = "";
          NodesTotal = 12;
          NodesDone = 11;
          NodesPre = 0;
          NodesQueued = 1;
          NodesPost = 0;
          NodesReady = 0;
          NodesUnready = 0;
          NodesFutile = 0;
          NodesFailed = 0;
          JobProcsSubmitted = 12;
          JobProcsHeld = 0;
          JobProcsIdle = 1;
          JobProcsRunning = 0;
          JobProcsTransferringInput = 0;
          JobProcsTransferringOutput = 0;
          JobProcsTransferQueued = 0;
          JobProcsCompleted = 11;
        ]
        [
          MyType = "NodeStatus";
          Node = "A";
          NodeStatus = 5;
          StatusDetails = "";
          RetryCount = 0;
          JobProcsSubmitted = 1;
          JobProcsQueued = 0;
          JobProcsRunning = 0;
          JobProcsIdle = 0;
          JobProcsTransferringInput = 0;
          JobProcsTransferringOutput = 0;
          JobProcsTransferQueued = 0;
          JobProcsHeld = 0;
          JobProcsCompleted = 1;
          JobProcsFailed = 0;
        ]
        ...
        [
          MyType = "NodeStatus";
          Node = "D";
          NodeStatus = 3;
          StatusDetails = "idle";
          RetryCount = 0;
          JobProcsSubmitted = 1;
          JobProcsQueued = 1;
          JobProcsRunning = 0;
          JobProcsIdle = 1;
          JobProcsTransferringInput = 0;
          JobProcsTransferringOutput = 0;
          JobProcsTransferQueued = 0;
          JobProcsHeld = 0;
          JobProcsCompleted = 0;
          JobProcsFailed = 0;
        ]
        [
          MyType = "StatusEnd";
          EndTime = 1399674138;
          Timestamp = 1399674138;
          NextUpdate = 1399674141;
        ]

:index:`node status file<single: DAGMan; Node status file>`

.. _node-status-file:

Current Node Status File
------------------------

DAGMan has the option to write the DAG and its node statuses to a file
periodically. This is intended for a user or script to use for monitoring
the DAG. To have DAGMan write the node status file, simply use the
:dag-cmd:`NODE_STATUS_FILE[Usage]` command's syntax as follows:

.. code-block:: condor-dagman

    NODE_STATUS_FILE filename [minimumUpdateTime] [ALWAYS-UPDATE] [CLASSAD | JSON] [COMPACT] [GROUP-BY CATEGORY]

The node status file is a collection of ads: one for the overall status of
the DAG, one for the status of each node, and one with the time at which
the node status file was completed as well as the time of the next update.
By default these ads are written in New ClassAd format, pretty-printed
across multiple lines. The optional *JSON* keyword writes JSON instead,
and the optional *COMPACT* keyword prints each ad on a single line rather
than pretty-printed. Attribute order within an ad is not guaranteed, so
any code parsing this file should look up attributes by name rather than
assume a particular order or line layout.

The status file may be updated once per :macro:`DAGMAN_USER_LOG_SCAN_INTERVAL[and the Node Status File]`
in combination with the optional *minimumUpdateTime* value which defaults
to 60 seconds. The status file is also updated a final time when the DAG
completes, whether successfully or not.

Normally the node status file is only updated if the status of some node
has changed since the last file update. If the optional *ALWAYS-UPDATE*
keyword is provided, then DAGMan will always update the status file
even if no nodes have changed status.

The following example would result in the file ``my.dag.status`` being
rewritten with the current DAG status information at intervals of 30 seconds
or more:

.. code-block:: condor-dagman
    :caption: Example DAG description declaring node status file

    NODE_STATUS_FILE my.dag.status 30

Jobs transferring files are counted separately from idle and running jobs:

-  ``JobProcsTransferringInput``: Jobs that have started input transfer but are not
   yet executing.
-  ``JobProcsTransferringOutput``: Jobs transferring output.
-  ``JobProcsTransferQueued``: Jobs from either count above that are waiting in the
   transfer queue.

A node with jobs transferring files and none running has a ``StatusDetails`` value
such as ``transferring: 2 input, 1 output``.

If :macro:`DAGMAN_TRACK_JOB_TRANSFERS` is ``False``, these counts are omitted. Jobs
transferring input are then counted as idle, and jobs transferring output as running.

.. _node-status-group-by-category:

Grouping Node Status by Category
''''''''''''''''''''''''''''''''

For DAGs with many nodes, the optional *GROUP-BY CATEGORY* keywords replace
the per node status ads with one ``CategoryStatus`` summary ad per node
category (see :ref:`DAG throttling cmds`):

.. code-block:: condor-dagman
    :caption: Example DAG description summarizing node status by category

    NODE_STATUS_FILE my.dag.status 30 GROUP-BY CATEGORY

Each summary ad contains the number of nodes and job procs in each state for
its category, the category name (``DAGManNodeCategory``), and the category's
:dag-cmd:`MAXJOBS` limit (``MaxNodesQueued``) if one is set. Categories local
to a splice are named by their scoped name (i.e. ``SpliceName+CategoryName``).
Nodes not assigned to any category are summarized in one additional ad without
a ``DAGManNodeCategory`` attribute.

Possible ``DagStatus`` and ``NodeStatus`` attribute values are:

-  0 (STATUS_NOT_READY): At least one parent has not yet finished or
   the node is a FINAL node.
-  1 (STATUS_READY): All parents have finished, but the node is not yet
   running.
-  2 (STATUS_PRERUN): The node's PRE script is running.
-  3 (STATUS_SUBMITTED): The node's HTCondor job(s) are in the queue.
-  4 (STATUS_POSTRUN): The node's POST script is running.
-  5 (STATUS_DONE): The node has completed successfully.
-  6 (STATUS_ERROR): The node has failed.
-  7 (STATUS_FUTILE): The node will never run because an ancestor node failed.

An *ancestor* is a node that another node depends on either directly or indirectly
through a chain of :dag-cmd:`PARENT/CHILD` relationships. In the DAG visualized below,
node **G**'s *ancestors* are nodes **A**, **B**, **D**, and **F**.

.. mermaid::
    :align: center
    :caption: DAG Ancestor Tree Visualized

    flowchart LR
        A & B --> C & D
        D --> E & F
        F --> G

.. note::

    A :dag-cmd:`NODE_STATUS_FILE` command inside any splice is ignored, and if multiple
    DAG files are specified then the first specification takes precedence.

:index:`machine-readable event history<single: DAGMan; Machine-readable event history>`

.. _DAGMan Machine Readable History:

Machine-Readable Event History
------------------------------

DAGMan can produce a machine-readable history of events called the job state
log. This log was originally designed for use by the `Pegasus Workflow Management System <https://pegasus.isi.edu/>`_
which operates as a layer on top of DAGMan. The job state log can be used
to monitor the state of the DAGMan workflow. The job state log is produced
when the :dag-cmd:`JOBSTATE_LOG[Usage]` command is declared with the following syntax:

.. code-block:: condor-dagman

    JOBSTATE_LOG filename

The job state log is a filtered and easily machine-readable version of the
``*.dagman.out`` debug log file. It contains all the node events and some
additional meta information. Unlike the node status file, the job state log
is appended to, meaning it contains the entire DAG history rather than just
the current snapshot.

There are 5 line types in the job state log. Each line begins with a Unix
timestamp in the form of seconds since the Epoch. Fields within each line
are separated by a single space character.

#. **DAGMan Start**:
    A meta-event identifying the :tool:`condor_dagman` job start, where
    **DAGJobId** is the :ad-attr:`ClusterId` and :ad-attr:`ProcId` of
    the DAGMan job.

    .. code-block:: text

        timestamp INTERNAL *** DAGMAN_STARTED DAGJobID ***

#. **DAGMan Exit**:
    A meta-event identifying the :tool:`condor_dagman` job exit, where **ExitCode**
    is the DAGMan job's exit code.

    .. code-block:: text

        timestamp INTERNAL *** DAGMAN_FINISHED ExitCode ***

#. **Recovery Started**:
    A meta-event identifying that DAGMan has entered recovery mode. While in recovery, node
    events are only printed if they were not already printed prior to recovery mode
    start.

    .. code-block:: text

        timestamp INTERNAL *** RECOVERY_STARTED ***

#. **Recovery Finish/Failure**:
    A meta-event identifying DAGMan recovery mode completion or failure.

    .. code-block:: text

        timestamp INTERNAL *** RECOVERY_FINISHED ***
                           or
        timestamp INTERNAL *** RECOVERY_FAILURE ***

#. **Node Events**:
    A meta-event identifying job and script events of a specified node.

    .. code-block:: text

        timestamp NodeName EventName CondorID JobTag - SequenceNumber

    The *NodeName* is the DAG identifier for the node as specified by the
    :dag-cmd:`JOB` command.

    The *EventName* is either the echoed job event name as found in the
    :ad-attr:`UserLog` (excluding file transfer events) or one of the following
    meta events:

        - **PRE_SCRIPT_STARTED**: Node PRE script began execution
        - **PRE_SCRIPT_SUCCESS**: Node PRE script exited with zero exit code
        - **PRE_SCRIPT_FAILURE**: Node PRE script exited with non-zero exit code
        - **SUBMIT_FAILURE**: Node failed to submit job list
        - **JOB_SUCCESS**: Node job list completed successfully (i.e. all jobs exited with code zero)
        - **JOB_FAILURE**: Node job list completed with failure (i.e. some number of jobs had non-zero exit code)
        - **POST_SCRIPT_STARTED**: Node POST script began execution
        - **POST_SCRIPT_SUCCESS**: Node POST script exited with zero exit code
        - **POST_SCRIPT_FAILURE**: Node POST script exited with non-zero exit code

    The *CondorId* is the node job's :ad-attr:`ClusterId` and :ad-attr:`ProcId`.
    Meta-events that occur prior to successful job submission will not have an
    assigned *CondorId*.

    The *JobTag* is an externally defined tag to assist any workflow managers
    built on top of the job state log. *JobTag* defaults to the dash character
    (``-``) when no tag is specified. This is defined by setting the following
    custom job ad attributes in the job's submit description:

    .. code-block:: condor-submit

        +job_tag_name = "+job_tag_value"
        +job_tag_value = "<JobTag>"

    If utilizing Pegasus, this can be bypassed by setting:

    .. code-block:: condor-submit

        +pegasus_site = "<JobTag>"

    The *SequenceNumber* is a monotonically-increasing number that represents
    each node run attempt due to retries or if the DAG is rerun from a rescue
    file.

Below are example contents of a job state log, assuming *JobTag* was set to ``local``:

.. code-block:: text
    :caption: Example jobstate log contents

    1292620511 INTERNAL *** DAGMAN_STARTED 4972.0 ***
    1292620523 NodeA PRE_SCRIPT_STARTED - local - 1
    1292620523 NodeA PRE_SCRIPT_SUCCESS - local - 1
    1292620525 NodeA SUBMIT 4973.0 local - 1
    1292620525 NodeA EXECUTE 4973.0 local - 1
    1292620526 NodeA JOB_TERMINATED 4973.0 local - 1
    1292620526 NodeA JOB_SUCCESS 0 local - 1
    1292620526 NodeA POST_SCRIPT_STARTED 4973.0 local - 1
    1292620531 NodeA POST_SCRIPT_TERMINATED 4973.0 local - 1
    1292620531 NodeA POST_SCRIPT_SUCCESS 4973.0 local - 1
    1292620535 INTERNAL *** DAGMAN_FINISHED 0 ***

.. note::

    Only one job state log can exist per DAGMan process. If multiple are declared
    then the first one found will take effect and the remainder will output a
    warning at parse time.

