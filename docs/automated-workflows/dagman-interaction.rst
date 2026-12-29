Running and Managing DAGMan
===========================

Once a workflow has been set up in a ``.dag`` file, all that
is left is to submit the prepared workflow. A key concept to understand
regarding the submission and management of a DAGMan workflow is
that the DAGMan process itself runs as an HTCondor Scheduler universe
job under the schedd on the AP (often referred to as the
DAGMan proper job) that will in turn manage and submit all the various
jobs and scripts defined in the workflow.

.. _DAG controls:

Basic DAG Controls
------------------

:index:`DAG submission<single: DAGMan; DAG submission>`

DAG Submission
^^^^^^^^^^^^^^

.. sidebar:: Example: Submitting Diamond DAG

    .. code-block:: console
        :caption: Example DAG submission

        $ condor_submit_dag diamond.dag

To submit a DAG simply use :tool:`condor_submit_dag` or :tool:`htcondor dag submit`
with the DAG description file from the current working directory where the DAG description file
is stored. This will automatically generate an HTCondor scheduler universe job
submit file to execute :tool:`condor_dagman` and submit this job to HTCondor. The
generated DAG submit file is named ``<DAG Description File>.condor.sub``. If desired,
the generated submit description file can be modified prior to job submission
by doing the following:

.. code-block:: console
    :caption: Example DAG submission with modification of DAGMan job

    $ condor_submit_dag -no_submit diamond.dag
    $ vim diamond.dag.condor.sub
    $ condor_submit diamond.dag.condor.sub

Since the :tool:`condor_dagman` process is an actual HTCondor job, all jobs
managed by DAGMan are marked with the DAGMan proper job's :ad-attr:`ClusterId`.
This value is set in the managed job's ClassAd attribute :ad-attr:`DAGManJobId`.

.. warning::

    Do not submit the same DAG, with the same DAG description file, from the same
    working directory at the same time. This will cause unpredictable behavior
    and failures since both DAGMan jobs will attempt to use the same files to
    execute.

:index:`single submission of multiple, independent DAGs<single: DAGMan; Single submission of multiple, independent DAGs>`

Single Submission of Multiple, Independent DAGs
'''''''''''''''''''''''''''''''''''''''''''''''

.. sidebar:: Example: Submitting Multiple Independent DAGs

    .. code-block:: console
        :caption: Example multi-DAG submission at one time

        $ condor_submit_dag A.dag B.dag C.dag

Multiple independent DAGs described in various DAG description files can be submitted
in a single instance of :tool:`condor_submit_dag` resulting in one :tool:`condor_dagman`
job managing all DAGs. This is done by internally combining all independent
DAGs into one large DAG with no inter-dependencies between the individual
DAGs. To avoid possible node name collisions when producing the large DAG,
DAGMan renames all the nodes. The renaming of nodes is controlled by
:macro:`DAGMAN_MUNGE_NODE_NAMES`.

When multiple DAGs are submitted like this, DAGMan sets the first DAG description
file provided on the command line as its primary DAG file, and uses the primary
DAG file when writing various files such as the ``*.dagman.out``. In the case of
failure, DAGMan will produce a rescue file named ``<Primary DAG>_multi.rescue<XXX>``.
See :ref:`Rescue DAG` section for more information.

The success or failure of the independent DAGs is well defined. When
multiple, independent DAGs are submitted with a single command, the
success of the composite DAG is defined as the logical AND of the
success of each independent DAG, and failure is defined as the logical
OR of the failure of any of the independent DAGs.

:index:`DAG monitoring<single: DAGMan; DAG monitoring>`

DAG Monitoring
^^^^^^^^^^^^^^

After submission, the progress of the DAG can be monitored by looking at
the job event log file(s), observing the e-mail that job submission to
HTCondor causes, or by using :tool:`condor_q`. Using just :tool:`condor_q`
while a DAGMan workflow is running will display condensed information
regarding the overall workflow progress under the DAGMan proper job as follows:

.. code-block:: console
    :caption: Example condor_q DAG workflow output (condensed)

    $ condor_q
      OWNER   BATCH_NAME          SUBMITTED   DONE  RUN  IDLE  TOTAL  JOB_IDS
      Cole    diamond.dag+1024    1/1 12:34   1     2    -     4      1025.0 ... 1026.0

Using :tool:`condor_q` with the *-dag* and *-nobatch* flags will display information
about the DAGMan proper job and all jobs currently submitted/running as
part of the DAGMan workflow as follows:

.. code-block:: console
    :caption: Example condor_q DAG workflow output (uncondensed)

    $ condor_q -dag -nobatch
      ID       OWNER/NODENAME  SUBMITTED    RUN_TIME ST PRI SIZE CMD
      1024.0   Cole            1/1 12:34  0+01:13:19 R  0   0.4  condor_dagman ...
      1025.0    |-Node_B       1/1 13:44  0+00:03:19 R  0   0.4  diamond.sh ...
      1026.0    |-Node_C       1/1 13:45  0+00:02:19 R  0   0.4  diamond.sh ...

In addition to basic job management, the DAGMan proper job holds a lot of extra
information within its job ClassAd that can be queried with the *-l* or the more
recommended *-af* *<Attributes>* flags for :tool:`condor_q` in association with the
DAGMan proper Job Id.

.. code-block:: console
    :caption: Example condor_q of DAGMan proper job's information

    $ condor_q <dagman-job-id> -af Attribute-1 ... Attribute-N
    $ condor_q -l <dagman-job-id>

A large amount of information about DAG progress and errors can be found in
the debug log file named ``<DAG Description File>.dagman.out``. This file should
be saved if errors occur. This file also doesn't get removed between new DAG
executions, and all logged messages are appended to the file.

:index:`DAG status in a job ClassAd<single: DAGMan; DAG status in a job ClassAd>`

Status Information for the DAG in a ClassAd
'''''''''''''''''''''''''''''''''''''''''''

.. sidebar:: View DAG Progress

    Get a detailed DAG status report via :tool:`htcondor dag status`:

    .. code-block:: console

        $ htcondor dag status <dagman-job-id>
        DAG 1024 [diamond.dag] has been running for 00:00:49
        DAG has submitted 3 job(s), of which:
                1 is submitted and waiting for resources.
                1 is running.
                1 has completed.
        DAG contains 4 node(s) total, of which:
            [#] 1 has completed.
            [=] 2 are running: 2 jobs.
            [-] 1 is waiting on other nodes to finish.
        DAG is running normally.
        [#########===================----------] DAG is 25.00% complete.

The :tool:`condor_dagman` job places information about its status in its ClassAd
as the following job ad attributes:

+-----------------+---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_Status`                 | :ad-attr:`DAG_InRecovery`              |
| DAG Info        +---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_AdUpdateTime`           |                                        |
+-----------------+---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_NodesTotal`             | :ad-attr:`DAG_NodesDone`               |
|                 +---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_NodesPrerun`            | :ad-attr:`DAG_NodesPostrun`            |
|                 +---------------------------------------+----------------------------------------+
| Node Info       | :ad-attr:`DAG_NodesReady`             | :ad-attr:`DAG_NodesUnready`            |
|                 +---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_NodesFailed`            | :ad-attr:`DAG_NodesFutile`             |
|                 +---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_NodesQueued`            |                                        |
+-----------------+---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_JobsSubmitted`          | :ad-attr:`DAG_JobsCompleted`           |
|                 +---------------------------------------+----------------------------------------+
| DAG Process Info| :ad-attr:`DAG_JobsIdle`               | :ad-attr:`DAG_JobsRunning`             |
|                 +---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_JobsHeld`               |                                        |
|                 +---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_JobsTransferringInput`  | :ad-attr:`DAG_JobsTransferringOutput`  |
|                 +---------------------------------------+----------------------------------------+
|                 | :ad-attr:`DAG_JobsTransferQueued`     |                                        |
+-----------------+---------------------------------------+----------------------------------------+

.. note::
    Most of this information is also available in the ``dagman.out`` file, and
    DAGMan updates these ClassAd attributes every 2 minutes.

:index:`DAG removal<single: DAGMan; DAG removal>`

Removing a DAG
^^^^^^^^^^^^^^

.. sidebar:: Removing a DAG

    .. code-block:: console
        :caption: Example removing a DAGMan workflow

        $ condor_q -nobatch
        -- Submitter: ap1.example.com : <192.0.2.43:36165> : ap1.example.com
         ID      OWNER          SUBMITTED     RUN_TIME ST PRI SIZE CMD
          9.0   taylor         10/12 11:47   0+00:01:32 R  0   8.7  condor_dagman -f ...
         11.0   taylor         10/12 11:48   0+00:00:00 I  0   3.6  B.exe

            2 jobs; 1 idle, 1 running, 0 held
        $ condor_rm 9.0

To remove a DAG simply use :tool:`condor_rm[Removing a DAG]` on the
:tool:`condor_dagman` job. This will remove both the DAGMan proper job
and all node jobs, including sub-DAGs, from the HTCondor queue.

A removed DAG will be considered failed unless the DAG has a :dag-cmd:`FINAL` node
that succeeds.

In the case where a machine is scheduled to go down, DAGMan will clean
up memory and exit. However, it will leave any submitted jobs in the
HTCondor queue.

:index:`suspending a running DAG<single: DAGMan; Suspending a running DAG>`

.. _Suspending a DAG:

Suspending a Running DAG
^^^^^^^^^^^^^^^^^^^^^^^^

It may be desired to temporarily suspend a running DAG. For example, the
load may be high on the access point, and therefore it is desired to
prevent DAGMan from submitting any more jobs until the load goes down.
There are two ways to suspend (and resume) a running DAG.

- Use :tool:`condor_hold[with DAGMan]`/:tool:`condor_release` on the :tool:`condor_dagman` job.

    After placing the :tool:`condor_dagman` job on hold, no new node jobs will
    be submitted, and no scripts will be run. Any node jobs already in the
    HTCondor queue will continue undisturbed. Any running PRE or POST scripts
    will be killed. If the :tool:`condor_dagman` job is left on hold, it will
    remain in the HTCondor queue after all of the currently running node jobs
    are finished. To resume the DAG, use :tool:`condor_release` on the
    :tool:`condor_dagman` job.

    .. note::

        While the :tool:`condor_dagman` job is on hold, no updates will
        be made to the ``*.dagman.out`` file.

- Use :tool:`htcondor dag halt`/:tool:`htcondor dag resume` to halt a DAG.

    Upon receiving a halt command, the DAG will enter the halt state, where
    no PRE scripts are run and no new node jobs are submitted. Running
    node jobs will continue undisturbed, POST scripts will run, and the
    ``*.dagman.out`` log will still be updated.

    Once all running node jobs and POST scripts have finished, DAGMan
    will write a Rescue DAG and exit.

    To resume the DAG, use :tool:`htcondor dag resume`.

.. warning::

    Neither :tool:`condor_hold` nor a DAG halt is propagated to sub-DAGs. In
    other words, if a parent DAG is held or halted, any sub-DAGs will continue
    to submit node jobs. However, these effects do apply to DAG splices
    since they are merged into the parent DAG and are controlled by a single
    :tool:`condor_dagman` instance.

:index:`file paths in DAGs<single: DAGMan; File paths in DAGs>`

File Paths in DAGs
------------------

.. sidebar:: Example File Paths with DAGMan

    A DAG and its node submit description file in the
    same ``example`` directory. Once run, ``A.out``
    and ``A.log`` are expected in the directory.

    .. code-block:: condor-dagman
        :caption: Example DAG description with single node

        # sample.dag
        JOB A A.sub

    .. code-block:: condor-submit
        :caption: Example simple job submit description

        # A.sub
        executable = programA
        input      = A.in
        output     = A.out
        log        = A.log

    .. code-block:: text
        :caption: Example DAGMan working directory tree

        example/
        ├── A.input
        ├── A.sub
        ├── sample.dag
        └── programA

:tool:`condor_dagman` assumes all relative paths in a DAG description file and its
node job submit descriptions are relative to the current working directory
where :tool:`condor_submit_dag` was run, meaning that all files declared in a DAG
or its jobs are expected to be found or will be written relative to the DAG's
working directory. All jobs will be submitted and all scripts will be run
from the DAG's working directory.

For simple DAG structures this may be fine, but not for complex DAGs.
To help reduce confusion about where things run or files are written, the :dag-cmd:`JOB`
command takes an optional keyword **DIR <path>**. This will cause DAGMan to submit
the node's job(s) and run the node scripts from the directory specified.

.. code-block:: condor-dagman
    :caption: Example DAG description with single node specifying node DIR

    JOB A A.submit DIR dirA

.. code-block:: text
    :caption: Example DAGMan working directory tree

    example/
    ├── sample.dag
    └── dirA
        ├── A.input
        ├── A.submit
        └── programA

If dealing with multiple independent DAGs separated into different directories
as described below, then a single :tool:`condor_submit_dag` submission from the
parent directory will fail to successfully execute since all paths are now relative
to the parent directory.

.. sidebar:: Example Paths with Independent DAGs

    Given the directory structure on the left, the following
    will fail

    .. code-block:: console

          $ cd parent
          $ condor_submit_dag dag1/one.dag dag2/two.dag

    But using *-UseDagDir* will execute each individual DAG
    as intended

    .. code-block:: console

          $ cd parent
          $ condor_submit_dag -usedagdir dag1/one.dag dag2/two.dag

.. code-block:: text
    :caption: Example multi-DAG DAGMan working directory tree with separate working directories

    parent/
    ├── dag1
    │   ├── A.input
    │   ├── A.submit
    │   ├── one.dag
    │   └── programA
    └── dag2
        ├── B.input
        ├── B.submit
        ├── programB
        └── two.dag

Use the :tool:`condor_submit_dag` *-UseDagDir* flag to execute each individual
DAG in its relative directory. For this example, ``one.dag`` would run from
the ``dag1`` directory and ``two.dag`` would run from ``dag2``. All produced
DAGMan files will be relative to the primary DAG (first DAG specified on the
command line).

.. warning::

    Use of *-usedagdir* does not work in conjunction with a :dag-cmd:`JOB` command
    that specifies a working directory via the **DIR** keyword. Using both will be
    detected and generate an error.

:index:`large numbers of jobs<single: DAGMan; Large numbers of jobs>`

Managing Large Numbers of Jobs
------------------------------

DAGMan provides lots of useful mechanisms to help submit and manage large
numbers of jobs. This can be useful whether a DAG is structured via
dependencies or just a bag of loose jobs. Notable features of DAGMan are:

* Throttling
    Throttling limits the number of submitted jobs at any point in time.
* Retry a failed list of jobs
    Automatically re-run a failed list of jobs to attempt a successful execution.
    For more information visit :ref:`Retry DAG Nodes`.
* Scripts associated with node jobs
    Perform simple tasks on the Access Point before and/or after a node's
    job(s) execution. For more information visit DAGMan :ref:`DAG Node Scripts`.

.. sidebar:: Example Large DAG Unique Submit File

    .. code-block:: condor-submit
        :caption: Example automatically produced unique job description file

        # Generated Submit: job2.sub
        executable = /path/to/executable
        log = job2.log
        input = job2.in
        output = job2.out
        arguments = "-file job2.out"
        request_cpus   = 1
        request_memory = 1024M
        request_disk   = 10240K
        queue

It is common for a large grouping of similar jobs to run under a DAG. It
is also very common for some external program or script to produce these
large DAGs and needed files. There are generally two ways of organizing
DAGs with a large number of jobs to manage:

#. Using a unique submit description for each node in the DAG
    In this setup, a single DAG description file containing ``n`` nodes with
    a unique submit description file (see right) for each node such as:

    .. code-block:: condor-dagman
        :caption: Example large DAG description using unique job description files

        # Large DAG Example: sweep.dag w/ unique submit files
        JOB job0 job0.sub
        JOB job1 job1.sub
        JOB job2 job2.sub
        ...
        JOB job999 job999.sub

    The benefit of this method is the individual node's job(s) can easily be
    submitted separately at any time but at the cost of producing ``n`` unique
    files that need to be stored and managed.

.. sidebar:: Example Large DAG Shared Submit File

    .. code-block:: condor-submit
        :caption: Example shared job description file

        # Generic Submit: common.sub
        executable = /path/to/executable
        log = job$(runnumber).log
        input = job$(runnumber).in
        output = job$(runnumber).out
        arguments = "-file job$(runnumber).out"
        request_cpus   = 1
        request_memory = 1024M
        request_disk   = 10240K
        queue

#. Using a shared submit description file and :ref:`DAGMan VARS`
    In this setup, a single DAG description file containing ``n`` nodes shares
    a single submit description (see right) and uses custom macros
    added to each job for variance by DAGMan, described such as:

    .. code-block:: condor-dagman
        :caption: Example large DAG using shared job description file for all nodes

        # Large DAG example: sweep.dag w/ shared submit file
        JOB job0 common.sub
        VARS job0 runnumber="0"
        JOB job1 common.sub
        VARS job1 runnumber="1"
        JOB job2 common.sub
        VARS job2 runnumber="2"
        ...
        JOB job999 common.sub
        VARS job999 runnumber="999"

    The benefit of this method is that fewer files need to be produced,
    stored, and managed, at the cost of more complexity and a doubling in
    size of the DAG description file.

.. note::

    Even though DAGMan can assist with the management of a large number of jobs,
    DAGs managing several thousand jobs will produce lots of various
    files, making directory traversal difficult. Consider how the directory structure
    should look for large DAGs prior to creating and running them.

.. _DAGMan throttling:

DAGMan Throttling
^^^^^^^^^^^^^^^^^

To prevent possible overloading of the *condor_schedd* and resources on the
Access Point that :tool:`condor_dagman` executes on, DAGMan comes with built-in
capabilities to help throttle/limit the load on the Access Point.

:index:`throttling<single: DAGMan; Throttling>`

Throttling at DAG Submission
''''''''''''''''''''''''''''

#. Total nodes/clusters:
    The total number of DAG nodes that can be submitted to the HTCondor queue at a time.
    This is specified either at submit time via :tool:`condor_submit_dag`\s **-maxjobs**
    option or via the configuration option :macro:`DAGMAN_MAX_JOBS_SUBMITTED`.
#. Idle Jobs:
    The total number of idle jobs associated with nodes managed by DAGMan in the HTCondor
    queue at a time. If DAGMan submits jobs and goes over this limit then DAGMan will
    wait until the number of idle jobs under its management drops below this max value
    prior to submitting ready nodes. Jobs transferring input files are not considered
    idle by default (see :macro:`DAGMAN_TRACK_JOB_TRANSFERS`). This limit is specified either
    at submit time via :tool:`condor_submit_dag`\s **-maxidle** option or via the
    configuration option :macro:`DAGMAN_MAX_JOBS_IDLE`.
#. PRE/POST script:
    The total number of PRE and POST scripts DAGMan will execute at a time on the
    Access Point. These limits can either be specified via :tool:`condor_submit_dag`\s
    **-maxpre** and **-maxpost** options or via the configuration options
    :macro:`DAGMAN_MAX_PRE_SCRIPTS` and :macro:`DAGMAN_MAX_POST_SCRIPTS`.

.. note::

    The administrator may limit the values these throttles can be set to (see
    :macro:`DAGMAN_DISABLE_ADMIN_THROTTLE_LIMITING`). Any throttle value
    exceeding the administrator's limit will be reduced to that limit. The
    administrator limit options (i.e. :macro:`DAGMAN_MAX_JOBS_IDLE_CEILING`)
    may only be set in the HTCondor system configuration. If any of these
    options are set in the user configuration file (:macro:`USER_CONFIG_FILE`)
    or via a ``_CONDOR_*`` environment variable then DAGMan will exit with an
    error at startup. Values set in a DAG specific configuration file are ignored.

:index:`editing DAG throttles<single: DAGMan; Editing DAG throttles>`

.. sidebar:: Editing DAG throttles

    .. code-block:: console
        :caption: Using the htcondor CLI

        $ htcondor dag throttle 298 --nodes 100 --pre 5 --post 10

    .. code-block:: python
        :caption: Via the Python API

        import htcondor2

        my_dag = htcondor2.DAGMan(298)
        my_dag.throttle(max_nodes = 100, max_pre = 5, max_post = 10)

Editing DAG Throttles
'''''''''''''''''''''

A running DAG's throttles can be modified via :tool:`htcondor dag throttle` or :meth:`htcondor2.DAGMan.throttle`.
All throttles will be constrained to the throttle ceilings configured by the administrator
(i.e. :macro:`DAGMAN_MAX_JOBS_IDLE_CEILING`) unless
:macro:`DAGMAN_DISABLE_ADMIN_THROTTLE_LIMITING` is set to ``True`` (by the administrator). The
edited values will persist across crashes but not when rerunning a DAG in rescue mode. The values DAGMan
is using for throttling can be found in either the ``*.dagman.out`` debug log or the DAGMan job
record with the following attributes:

+----------------------------------------+-------------------------------------------------------+
| **Attribute Name**                     | **Attribute Description**                             |
+----------------------------------------+-------------------------------------------------------+
| :ad-attr:`DAGMan_MaxJobs`              | Maximum number of running nodes                       |
+----------------------------------------+-------------------------------------------------------+
| :ad-attr:`DAGMan_MaxIdle`              | Maximum number of idle jobs                           |
+----------------------------------------+-------------------------------------------------------+
| :ad-attr:`DAGMan_MaxPreScripts`        | Maximum number of running PRE scripts                 |
+----------------------------------------+-------------------------------------------------------+
| :ad-attr:`DAGMan_MaxHoldScripts`       | Maximum number of running HOLD scripts                |
+----------------------------------------+-------------------------------------------------------+
| :ad-attr:`DAGMan_MaxPostScripts`       | Maximum number of running POST scripts                |
+----------------------------------------+-------------------------------------------------------+
| :ad-attr:`DAGMan_MaxSubmitsPerInterval`| Maximum number of job submissions per submit interval |
+----------------------------------------+-------------------------------------------------------+

:index:`throttling nodes by category<single: DAGMan; Throttling nodes by category>`

.. _DAG throttling cmds:

Throttling Nodes by Category
''''''''''''''''''''''''''''

.. sidebar:: Throttling by Category

    :dag-cmd:`CATEGORY` and :dag-cmd:`MAXJOBS` command syntax

    .. code-block:: condor-dagman

        CATEGORY <NodeName | ALL_NODES> CategoryName

    .. code-block:: condor-dagman

        MAXJOBS CategoryName MaxJobsValue

    .. note::

        Category names cannot contain white space.
        Please see :ref:`DAG Splice Limitations` in association with categories.

DAGMan also allows the limiting of the number of running nodes (submitted job
clusters) within a DAG at a finer-grained control with the :dag-cmd:`CATEGORY[Usage]` and
:dag-cmd:`MAXJOBS[Usage]` commands. The :dag-cmd:`CATEGORY` command will assign a DAG node to a
category that can be referenced by the :dag-cmd:`MAXJOBS` command to limit the number
of submitted job clusters on a per-category basis.

If the number of submitted job clusters for a given category reaches the
limit, no further job clusters in that category will be submitted until
other job clusters within the category terminate. If :dag-cmd:`MAXJOBS` is not set
for a defined category, then there is no limit placed on the number of
submissions within that category.

The configuration variable :macro:`DAGMAN_MAX_JOBS_SUBMITTED` and the
:tool:`condor_submit_dag` *-maxjobs* command-line option are still enforced
if these *CATEGORY* and *MAXJOBS* throttles are used.

Jobs belonging to a node assigned to a category have the category name set
in the job ClassAd attribute :ad-attr:`DAGManNodeCategory`. The node status
file can also summarize node and job states per category (see
:ref:`node-status-group-by-category`).

