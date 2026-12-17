*condor_q*
==========

Display information about jobs in the queue of an HTCondor Access Point.

:index:`condor_q<double: condor_q; HTCondor commands>`

Synopsis
--------

**condor_q** **-help** [*topic* ...]

**condor_q** **-version**

**condor_q** [*GENERAL*] [*RESTRICTION* ...] [*OUTPUT* | *ANALYZE*]

where *GENERAL* options are

[**-global** | **-schedd-constraint** *expression* | **-name** *name* |
**-address** *"<a.b.c.d:port>"* | **-submitter** *submitter*]
[**-pool** *hostname[:port]*] [**-jobads[:**\ *form*\ **]** *file* | **-userlog** *file*]
[**-debug[:**\ *categories*\ **]**] [**-expert**]

*RESTRICTION* options are

[*cluster* | *cluster.proc* | *owner*] [**-constraint** *expression*] [**-allusers**]
[**-unmatchable**] [**-limit** *N*]
[**-hold[:**\ *codes*\ **]** | **-hold-codes[:**\ *codes*\ **]** | **-idle** | **-run**]
[**-grid[:ec2]**] [**-io**]
[**-factory[:**\ *which*\ **]** | **-jobset** | **-autocluster** | **-group-by**]

*OUTPUT* options are

[**-batch** | **-nobatch**] [**-dag**] [**-totals**] [**-wide[:**\ *N*\ **]**]
[**-cputime**] [**-currentrun** | **-cumulative-time**] [**-stream-results**]
[**-long[:**\ *form*\ **]** | **-xml** | **-json**] [**-attributes** *attr[,attr ...]*]
[**-af/-autoformat[:jlhVrTY,tng]** *attr [attr ...]*] [**-aaf[:V|r|T|Y]** *attr [attr ...]*]
[**-format** *fmt attr*] [**-print-format** *file*]

*ANALYZE* options are

[**-analyze[:**\ *qual*\ **]** | **-better-analyze[:**\ *qual*\ **]** | **-reverse-analyze**]
[**-machine** *name*] [**-mconstraint** *expression*] [**-slotads[:**\ *form*\ **]** *file*]
[**-userprios** *file* | **-nouserprios**] [**-verbose**]

Description
-----------

*condor_q* queries the job queue of a *condor_schedd*, the local one by
default, and displays the jobs found there. It can also explain why jobs are
not running (see **-better-analyze**).

By default, only jobs owned by the current user are displayed. All users' jobs
are considered when a job id or *owner* is given, when **-submitter** or
**-allusers** is used, when the current user is a queue superuser, or when
:macro:`CONDOR_Q_ONLY_MY_JOBS` is ``False``.

By default, jobs are grouped into batches and displayed one batch per line (see
`Batches of Jobs`_). Use **-nobatch** to display one line per job.

Options
-------

 **-help** [*topic* ...]
    Display usage information and exit. Given one or more *topic*\ s, also
    print:

    - ``universe``: the job universes and their numbers.
    - ``state``: the job states, with their numbers and letters.
    - ``submit``: the job submission methods.
    - ``hold``: the job hold reason codes.
    - ``vacate``: the job vacate reason codes.
    - ``diagnostics``: the options for testing *condor_q* itself.
    - ``all``: all of the above except ``diagnostics``.
 **-version**
    Print the HTCondor version and exit.

General Options
~~~~~~~~~~~~~~~

These options choose which job queues to query.

 **-global**
    Query every job queue in the pool.
 **-schedd-constraint** *expression*
    Query every job queue in the pool whose *condor_schedd* ClassAd matches
    the ClassAd *expression*. Implies **-global**.
 **-name** *name*
    Query the named *condor_schedd* rather than the local one. Cannot be
    combined with **-submitter**.
 **-address** *"<a.b.c.d:port>"*
    Query the *condor_schedd* that is advertised in the pool with exactly the
    given sinful string address. Cannot be combined with **-submitter**.
 **-submitter** *submitter*
    Query the jobs of *submitter* in every job queue in the pool. If
    *submitter* does not contain an ``@``, then ``@`` and the value of
    :macro:`UID_DOMAIN` are appended.
 **-pool** *hostname[:port]*
    Use the central manager *hostname* and optional port to locate
    *condor_schedd*\ s, rather than :macro:`COLLECTOR_HOST`.
 **-jobads[:**\ *form*\ **]** *file*
    Read job ClassAds from *file* (``-`` for ``stdin``) instead of querying a
    *condor_schedd*. The file can be produced by *condor_q* **-long**.
    *form* is one of:

    - ``auto``: guess the form from the contents of the file (the default).
    - ``long``: one attribute per line, with a blank line between ClassAds.
    - ``xml``: XML.
    - ``json``: a JSON list of ClassAds.
    - ``jsonl``: JSON Lines, one ClassAd per line.
    - ``new``: a list of ClassAds in the *new* ClassAd syntax.
    - ``newl``: *new* ClassAd syntax, one ClassAd per line.
 **-userlog** *file*
    Read job information from the job event log *file* instead of querying a
    *condor_schedd*. Job event logs do not hold all job information, so some
    fields will be blank.
 **-debug[:**\ *categories*\ **]**
    Causes debugging information to be sent to ``stderr``, based on the
    value of the configuration variable :macro:`TOOL_DEBUG`. If
    *categories* is given, it is used instead of :macro:`TOOL_DEBUG`, and
    takes the same form (e.g. ``-debug:D_SECURITY,D_NETWORK``).
 **-expert**
    Display shorter error messages.

Restriction Options
~~~~~~~~~~~~~~~~~~~

These options choose which jobs to display. A job is displayed if it matches
any of the given *cluster*, *cluster.proc*, and *owner* arguments, and also
satisfies all of the other restrictions.

 *cluster*
    Display all jobs in the cluster. In batch mode, or with **-dag**, if the
    cluster is a DAGMan job then the jobs of that DAG are also displayed.
 *cluster.proc*
    Display a single job.
 *owner*
    Display jobs owned by the user *owner*.
 **-constraint** *expression*
    Display jobs for which the ClassAd *expression* is true.
 **-allusers**
    Display jobs from all users.
 **-unmatchable**
    Display jobs that do not match any slot, even if that slot were idle.
    With **-analyze** or **-better-analyze**, instead list the ids of those
    jobs by auto cluster, along with which side rejected the match. Cannot be
    combined with **-batch**, **-nobatch**, or **-autocluster**.
 **-limit** *N*
    Display at most *N* results from each job queue.
 **-hold[:**\ *codes*\ **]**
    .. faux-definition::
 **-held[:**\ *codes*\ **]**
    Display held jobs, including when and why each was held. *codes* is a comma
    separated list of :ad-attr:`HoldReasonCode` values, each optionally
    followed by ``/`` and a :ad-attr:`HoldReasonSubCode`, that limits which
    held jobs are displayed (e.g. ``-hold:12,13/2``).
 **-hold-codes[:**\ *codes*\ **]**
    Summarize held jobs, with one line for each unique hold code and sub-code
    that shows the number of jobs and the details of the first one. Jobs with
    the same codes may have different hold reasons. *codes* is as for
    **-hold**.
 **-idle**
    Display idle jobs, including the resources each requests. Implies
    **-nobatch**.
 **-run**
    Display running and suspended jobs, including where each is running.
    Implies **-nobatch**.
 **-grid[:ec2]**
    Display grid universe jobs, including their remote status. With ``:ec2``,
    use a format better suited to EC2 jobs.
 **-io**
    Display jobs that are transferring files or waiting to do so, including
    the amount of data transferred.
 **-factory[:**\ *which*\ **]**
    Display late materialization job factories rather than jobs. With
    **-long**, **-autoformat**, **-format**, or **-print-format**, *which* is
    a comma separated list that changes what is selected:

    - ``clusters_only``: cluster ClassAds, whether or not they are factories.
    - ``late_materialize``: ClassAds that belong to a factory, including its
      materialized jobs.

    The default is both, which selects only the factories themselves.
 **-jobset**
    Display job sets rather than jobs.
 **-autocluster**
    Display the *condor_schedd*'s auto clusters, which are groups of jobs that
    are equivalent for matchmaking, and the number of jobs in each. Combine
    with **-long** to see the attributes that define each auto cluster. Jobs
    from all users are included.
 **-group-by**
    Display one result for each unique combination of values of the requested
    attributes, rather than one per job. Requires **-autoformat**, or
    **-long** with **-attributes**. The latter also shows the number of jobs
    (``JobCount``) and the job ids (``JobIds``) in each group. Jobs from all
    users are included.

Only one of **-hold**, **-idle**, and **-run** may be used. When combined with
a custom output format such as **-autoformat**, **-hold**, **-idle**,
**-run**, and **-grid** still restrict which jobs are displayed, but the format
of the output is the custom one.

Output Options
~~~~~~~~~~~~~~

These options choose how jobs are displayed. See `Output Columns`_ for the
meaning of each column.

 **-batch**
    Display one line for each batch of jobs. This is the default unless
    :macro:`CONDOR_Q_DASH_BATCH_IS_DEFAULT` is ``False`` or another option is
    incompatible with it.
 **-nobatch**
    Display one line for each job.
 **-dag**
    Display DAG node jobs under their DAGMan job, with indentation and node
    names to show the structure of the DAG. Has no effect without
    **-nobatch**.
 **-totals**
    Display only the job totals.
 **-wide[:**\ *N*\ **]**
    Do not truncate lines to fit the width of the terminal. If *N* is given,
    truncate lines to *N* columns. Lines are never truncated by default when
    the output is not a terminal.
 **-cputime**
    Display CPU_TIME, the remote user CPU time used by the job, instead of
    RUN_TIME. Has no effect in batch mode.
 **-currentrun**
    Display in RUN_TIME only the time of the current run, or of the last run
    when the job is idle or held. This is the default.
 **-cumulative-time**
    Display in RUN_TIME the time accumulated over all runs of the job. Cannot
    be combined with **-currentrun**.
 **-stream-results**
    Display each job as it is fetched rather than after all have been fetched.
    This uses less memory for large queues, but pausing the output may cause
    the connection to the *condor_schedd* to time out. Use with **-nobatch**
    or **-long**. Cannot be combined with **-batch** or **-dag**.
 **-l/-long[:**\ *form*\ **]**
    Display entire job ClassAds. *form* is as for **-jobads**; the default is
    one attribute per line.
 **-xml**
    Display entire job ClassAds in XML. Same as **-long:xml**.
 **-json**
    Display entire job ClassAds in JSON. Same as **-long:json**.
 **-attributes** *attr[,attr ...]*
    Display only the named attributes when used with **-long**, **-xml**, or
    **-json**. This also makes the query more efficient.
 **-af/-autoformat[:jlhVrTY,tng]** *attr [attr ...]*
    Display the given attributes or ClassAd expressions, formatted according
    to their type. By default, values are separated by a space with one job per
    line. The list ends at the next argument that begins with ``-``; a bare
    ``-`` ends the list and is otherwise ignored.

    The colon may be followed by any of these qualifiers:

    .. list-table::
       :widths: 15 85
       :header-rows: 1

       * - Qualifier
         - Description
       * - j
         - Print the job id as the first field
       * - l
         - Label each field
       * - h
         - Print column headings before the first line of output
       * - V
         - Use %V rather than %v for formatting (string values are quoted)
       * - r
         - Print "raw", or unevaluated values
       * - T
         - Use %T formatting. Use for elapsed time values in seconds
       * - Y
         - Use %Y formatting. Use for unix timestamp values
       * - ,
         - Add a comma character after each field
       * - t
         - Add a tab character before each field instead of the default space character
       * - n
         - Add a newline character after each field
       * - g
         - Add a newline character between ClassAds, and suppress spaces before each field

    Use **-af:h** to get tabular values with headings, and **-af:lrng** to get
    output equivalent to **-long**. The **n** and **,** qualifiers may not be
    used together, nor may **l** and **h**.
 **-aaf[:V|r|T|Y]** *attr [attr ...]*
    Like **-autoformat**, but append the values as additional columns after
    those of the standard or **-print-format** output. At most one qualifier
    may be given, and it affects only the appended columns. Cannot be used
    with batch mode, so combine with **-nobatch** or another option that
    implies it.
 **-format** *fmt* *attr*
    Display the attribute or ClassAd expression *attr* using the
    ``printf(3)``-style format *fmt*. Repeat the option to display more than
    one attribute. No newline is added unless *fmt* contains ``\n``.

    *fmt* must contain at most one conversion specifier, and it must suit the
    type of the value; otherwise the result is undefined:

    .. list-table::
       :widths: 15 85
       :header-rows: 1

       * - Specifier
         - Description
       * - %s
         - Strings such as :ad-attr:`Owner`
       * - %d
         - Integers such as :ad-attr:`ClusterId`
       * - %f
         - Floating point numbers such as :ad-attr:`RemoteWallClockTime`
       * - %v
         - Any type, printed in an appropriate format
       * - %V
         - Any type, printed as it would appear in **-long** output (string values are quoted)
       * - %r
         - The unevaluated, or raw, value

 **-print-format** *file*
    Read the output format from the custom print format *file* (``-`` for
    ``stdin``). See :docman:`Print Format Tables </classads/print-formats>` in
    the HTCondor manual.

Analyze Options
~~~~~~~~~~~~~~~

These options explain why jobs are, or are not, matching slots. They replace
the normal output.

 **-analyze[:**\ *qual*\ **]**
    Explain why each job is not running. If the job is in a state that
    prevents it from running, or is already running, report that; otherwise,
    do the same analysis as **-better-analyze**.
 **-better-analyze[:**\ *qual*\ **]**
    Analyze each job against the slots in the pool regardless of the job's
    state, showing how many slots match each condition of the job's
    :ad-attr:`Requirements[type=Job]` expression and the attributes it refers to. This is
    not meaningful for scheduler universe jobs, and is meaningful for grid
    universe jobs only when they are matched to resources.

    *qual* is a comma separated list of:

    - ``summary``: show one line for each job, or for each slot when combined
      with ``reverse``.
    - ``reverse``: analyze the requirements of slots against the jobs. Same as
      **-reverse-analyze**.
    - ``priority``: consider user priority.
    - ``noprune``: show every condition, including those normally omitted
      because they do not affect the result.
    - ``ifthenelse``: also break down the arguments of ``ifThenElse()``.
    - ``slot-exprs``: with ``reverse``, expand the standard sub-expressions of
      the slot requirements in place rather than listing them separately.
 **-reverse-analyze**
    Analyze the requirements of slots against the jobs.
 **-machine** *name*
    Analyze only slots whose slot name or machine name is *name*.
 **-mconstraint** *expression*
    .. faux-definition::
 **-slotconstraint** *expression*
    Analyze only slots that match the ClassAd *expression*.
 **-slotads[:**\ *form*\ **]** *file*
    Read slot ClassAds from *file* instead of querying the
    *condor_collector*. The file can be produced by :tool:`condor_status`
    **-long**. *form* is as for **-jobads**.
 **-userprios** *file*
    Read user priorities from *file* instead of querying the
    *condor_negotiator*, and consider user priority. The file can be produced
    by :tool:`condor_userprio` **-long**.
 **-nouserprios**
    Do not consider user priority. This is the default.
 **-verbose**
    Show progress, and include the names of up to 10 slots in each category
    of the results.

Diagnostic Options
~~~~~~~~~~~~~~~~~~

These options are for testing *condor_q* itself, and are printed by
**-help diagnostics**.

 **-dry-run[:**\ *file*\ **]**
    Print the constraint, attributes, and output format that would be used to
    ``stderr``, without querying the *condor_schedd*. If *file* is given, then
    display the job ClassAds in *file* (``-`` for ``stdin``) as if they were
    the result of the query.
 **-capture-raw-results[:**\ *file*\ **]**
    Write the ClassAds returned by the query to *file* as they arrive, for
    later use with **-jobads**. Use ``-`` for ``stdout`` (the default), ``-2``
    for ``stderr``, or prefix *file* with ``+`` to append to it. With
    **-analyze**, slot ClassAds are also captured.

.. hidden::

    Hidden Options
    ~~~~~~~~~~~~~~

    The following options are not printed by **condor_q -help** and are
    subject to change without notice.

    **-all-users**
        Alternate spelling for **-allusers**
    **-analyse**
        Alternate spelling for **-analyze**
    **-analyze[:**\ *qual*\ **]**, **-better-analyze[:**\ *qual*\ **]**
        *qual* may also be ``diagnostic`` or ``show-work``, to dump the
        internal state of the analysis, or a number, to set the
        ``detail_*`` flags directly. ``memory`` is parsed but does nothing.
    **-batch[:**\ *opts*\ **]**
        *opts* is a comma separated list of experimental modifiers. ``2``
        folds sibling DAGs together, and one of the characters ``b?*.-_#z``
        selects how zero counts are displayed.
    **-better-analyse**
        Alternate spelling for **-better-analyze**
    **-D** *categories*
        Old way to set the debug categories. Use **-debug:**\ *categories*.
    **-direct** **schedd**
        Accepted for backward compatibility, but has no effect.
    **-holdcodes**
        Alternate spelling for **-hold-codes**
    **-long:nosort**
        Do not sort the attributes of each ClassAd.
    **-print-format** **!**
        Ignore any ``Q_DEFAULT_<type>_PRINT_FORMAT_FILE`` configuration that
        overrides the standard output formats.
    **-profile[:on|off]**
        Report the CPU time and memory used to fetch ClassAds, optionally
        with ClassAd expression caching turned on or off.
    **-progress[:**\ *opts*\ **]**
        Same as **-batch**.

General Remarks
---------------

The default output is meant for people, not scripts. Values may be truncated to
fit the terminal, and the format changes between HTCondor versions. Scripts
should use **-autoformat**, **-format**, or **-json**.

Analysis is based on information from a single moment, so it cannot diagnose
every situation, such as several submitters contending for resources or a pool
that is rapidly changing state.

Batches of Jobs
~~~~~~~~~~~~~~~

A batch is one of the following:

-  An entire workflow (a DAG, including any nested DAGs).
-  All of a user's jobs that have the same batch name, as set by
   :subcom:`batch_name` or the **-batch-name** option of
   :tool:`condor_submit` or :tool:`condor_submit_dag`.
-  Otherwise, all jobs in a single cluster.

In batch mode the job counts of a DAG are not simple sums:

-  The TOTAL and DONE columns count the nodes of the DAG, while the RUN, IDLE,
   and HOLD columns count individual jobs. RUN can therefore exceed TOTAL.
-  The DAGMan jobs themselves are not counted in any column, nor in the totals
   at the end of the output.
-  The DONE column includes jobs that have left the queue, while the completed
   count in the totals includes only jobs that are still in the queue.

Output Columns
~~~~~~~~~~~~~~

The columns displayed depend on the options used:

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Options
     - Columns
   * - **-batch** (default)
     - OWNER, BATCH_NAME, SUBMITTED, DONE, RUN, IDLE, HOLD, TOTAL, JOB_IDS, ALERTS
   * - **-nobatch**
     - ID, OWNER, SUBMITTED, RUN_TIME, ST, PRI, SIZE, CMD
   * - **-nobatch -dag**
     - ID, OWNER/NODENAME, SUBMITTED, RUN_TIME, ST, PRI, SIZE, CMD
   * - **-nobatch -cputime**
     - ID, OWNER, SUBMITTED, CPU_TIME, ST, PRI, SIZE, CMD
   * - **-run**
     - ID, OWNER, SUBMITTED, RUN_TIME, HOST(S)
   * - **-idle**
     - ID, OWNER, UNIVERSE, CPUS, MEMORY, STARTS, LAST_HOST
   * - **-hold**
     - ID, OWNER, HELD_SINCE, CODE/SUB, HOLD_REASON
   * - **-hold-codes**
     - OWNER, CODE/SUB, COUNT, OLDEST_JOB_ID, HELD_SINCE, HOLD_REASON
   * - **-io**
     - ID, OWNER, RUNS, ST, INPUT, OUTPUT, RATE, MISC
   * - **-grid**
     - ID, OWNER, STATUS, GRID->MANAGER, HOST, GRID_JOB_ID
   * - **-grid:ec2**
     - ID, OWNER, STATUS, INSTANCE ID, CMD
   * - **-factory**
     - ID, OWNER, SUBMITTED, LIMIT, PRESNT, RUN, IDLE, HOLD, NEXTID, MODE, DIGEST
   * - **-jobset**
     - JOBSETID, NAME, OWNER, COMPLETE, REMOVED, IDLE, RUNNING, HELD
   * - **-autocluster**
     - ID, COUNT, UNIVERSE, CPUS, MEMORY, DISK, REQUIREMENTS

In batch mode:

 BATCH_NAME
    The name of the batch, or the cluster id if it was not given a name.
 SUBMITTED
    The date and time that the batch was submitted.
 DONE, RUN, IDLE, HOLD
    The number of jobs that are done, running, idle, and held. The HOLD column
    is omitted when there are jobs to display but none are held.
 TOTAL
    The total number of jobs in the batch, or of nodes when the batch is a DAG.
 JOB_IDS
    The range of ids of the batch's jobs that are in the queue.
 ALERTS
    Problems that affect the whole batch, such as a late materialization
    factory that is paused.

In the other formats:

 ID
    The *cluster.proc* id of the job.
 OWNER
    The user that owns the job. With **-dag**, the node name is displayed
    instead for jobs that are part of a DAG.
 SUBMITTED
    The date and time that the job was submitted.
 RUN_TIME
    Wall-clock time that the job has been running, in days, hours, minutes,
    and seconds. See **-currentrun** and **-cumulative-time**.
 CPU_TIME
    Remote user CPU time used by the job, as last reported to the
    *condor_schedd*.
 ST
    The current state of the job:

    .. list-table::
       :widths: 10 90
       :header-rows: 1

       * - State
         - Description
       * - P
         - Preparing (the Access Point is still setting up the job)
       * - I
         - Idle (waiting for a machine to execute on)
       * - Ic
         - Idle, but cannot be scheduled because it is in cooldown status
       * - R
         - Running
       * - H
         - On hold
       * - C
         - Completed
       * - X
         - Removed
       * - S
         - Suspended (execution of a running job temporarily suspended on execute node)
       * - <
         - Actively transferring the input sandbox
       * - <q
         - Waiting in the input transfer queue
       * - >
         - Actively transferring the output sandbox
       * - q>
         - Waiting in the output transfer queue
 PRI
    The priority of the job relative to the user's other jobs. Larger numbers
    are better.
 SIZE
    The peak memory use of the job in megabytes, which is updated
    periodically. This is :ad-attr:`MemoryUsage` if defined, and is otherwise
    based on :ad-attr:`ImageSize`.
 CMD
    The executable and arguments of the job, or its description.
 HOST(S)
    Where the job is running.
 STARTS, LAST_HOST
    The number of times the job has been started, and where it last ran.
 HELD_SINCE
    The date and time that the job was held.
 CODE/SUB, HOLD_REASON
    The :ad-attr:`HoldReasonCode`, :ad-attr:`HoldReasonSubCode`, and
    :ad-attr:`HoldReason` of the job.
 RUNS
    The number of times the job has been started.
 INPUT, OUTPUT, RATE
    The amount of data received by the job, sent by the job, and the sum of
    both.
 STATUS
    The status of the grid job. Values depend on the type of grid resource,
    but include:

    .. list-table::
       :widths: 20 80
       :header-rows: 1

       * - Status
         - Description
       * - PENDING
         - The job is waiting for resources to become available in order to run
       * - ACTIVE
         - The job has received resources, and the application is executing
       * - FAILED
         - The job terminated before completion because of an error, user-triggered cancel, or system-triggered cancel
       * - DONE
         - The job completed successfully
       * - SUSPENDED
         - The job has been suspended. Resources which were allocated for this job may have been released due to a scheduler-specific reason
       * - STAGE_IN
         - The job manager is staging in files, in order to run the job
       * - STAGE_OUT
         - The job manager is staging out files generated by the job
       * - UNKNOWN
         - Unknown

 GRID->MANAGER, HOST
    The type of remote batch system and the host that the job was submitted to.
 GRID_JOB_ID, INSTANCE ID
    The id of the job on the remote system. For EC2, this may be blank or the
    client token until the instance has started.

The totals at the end of the output count the jobs displayed and the jobs of all
users in the queue. When only the current user's jobs are queried, a line that
counts all of that user's jobs is also displayed. Queue super users, which
normally includes the owner of a personal HTCondor, query all users' jobs by
default and so do not see this line. Set :macro:`CONDOR_Q_SHOW_OLD_SUMMARY` to ``True``
to display a single line of totals instead, which also counts DAGMan jobs.

Exit Status
-----------

0  -  Success, including when no jobs match the query

1  -  Failure

Examples
--------

Display the current user's jobs, one line per batch:

.. code-block:: console

    $ condor_q

    -- Schedd: ap1.example.com : <192.0.2.43:9618?... @ 12/17/26 09:29:58
    OWNER  BATCH_NAME    SUBMITTED   DONE   RUN    IDLE   HOLD  TOTAL JOB_IDS ALERTS
    jdoe   ID: 599     12/17 09:02      _      3      _      1      4 599.0-3

    Total for query: 4 jobs; 0 completed, 0 removed, 0 idle, 3 running, 1 held, 0 suspended
    Total for jdoe@example.com: 4 jobs; 0 completed, 0 removed, 0 idle, 3 running, 1 held, 0 suspended
    Total for all users: 9 jobs; 0 completed, 0 removed, 2 idle, 6 running, 1 held, 0 suspended

Display the same jobs, one line per job:

.. code-block:: console

    $ condor_q -nobatch

    -- Schedd: ap1.example.com : <192.0.2.43:9618?... @ 12/17/26 09:29:58
     ID      OWNER            SUBMITTED     RUN_TIME ST PRI SIZE CMD
     599.0   jdoe           12/17 09:02   0+00:24:41 R  0    2.4 analyze.sh 0
     599.1   jdoe           12/17 09:02   0+00:24:41 R  0    2.4 analyze.sh 1
     599.2   jdoe           12/17 09:02   0+00:00:00 H  0    0.2 analyze.sh 2
     599.3   jdoe           12/17 09:02   0+00:19:07 R  0    2.4 analyze.sh 3

    Total for query: 4 jobs; 0 completed, 0 removed, 0 idle, 3 running, 1 held, 0 suspended
    Total for jdoe@example.com: 4 jobs; 0 completed, 0 removed, 0 idle, 3 running, 1 held, 0 suspended
    Total for all users: 9 jobs; 0 completed, 0 removed, 2 idle, 6 running, 1 held, 0 suspended

Display the jobs of all users:

.. code-block:: console

    $ condor_q -allusers

Display a single job, and then all jobs in a cluster:

.. code-block:: console

    $ condor_q -nobatch 599.2
    $ condor_q -nobatch 599

Show where jobs are running:

.. code-block:: console

    $ condor_q -run

    -- Schedd: ap1.example.com : <192.0.2.43:9618?... @ 12/17/26 09:29:58
     ID      OWNER            SUBMITTED     RUN_TIME HOST(S)
     599.0   jdoe           12/17 09:02   0+00:24:41 slot1_1@ep1.example.com
     599.1   jdoe           12/17 09:02   0+00:24:41 slot1_2@ep1.example.com
     599.3   jdoe           12/17 09:02   0+00:19:07 slot1_1@ep2.example.com

Show why jobs are on hold. The CODE/SUB column is the hold code and subcode:

.. code-block:: console

    $ condor_q -hold

    -- Schedd: ap1.example.com : <192.0.2.43:9618?... @ 12/17/26 09:29:58
     ID      OWNER          HELD_SINCE  CODE/SUB HOLD_REASON
     599.2   jdoe           12/17 09:03   13/2   Transfer input files failure at access point ap1 while sending files ...

    Total for query: 1 jobs; 0 completed, 0 removed, 0 idle, 0 running, 1 held, 0 suspended
    Total for jdoe@example.com: 4 jobs; 0 completed, 0 removed, 0 idle, 3 running, 1 held, 0 suspended
    Total for all users: 9 jobs; 0 completed, 0 removed, 2 idle, 6 running, 1 held, 0 suspended

Display only the jobs held for failing to transfer output or input files, which
are hold codes 12 and 13:

.. code-block:: console

    $ condor_q -hold:12,13

Display only the number of jobs in each state:

.. code-block:: console

    $ condor_q -totals

    -- Schedd: ap1.example.com : <192.0.2.43:9618?... @ 12/17/26 09:29:58
    Total for query: 4 jobs; 0 completed, 0 removed, 0 idle, 3 running, 1 held, 0 suspended
    Total for jdoe@example.com: 4 jobs; 0 completed, 0 removed, 0 idle, 3 running, 1 held, 0 suspended
    Total for all users: 9 jobs; 0 completed, 0 removed, 2 idle, 6 running, 1 held, 0 suspended

Display the jobs of a remote Access Point:

.. code-block:: console

    $ condor_q -name ap2.example.com -allusers

Print selected attributes of each job in a table with headings:

.. code-block:: console

    $ condor_q -af:jh Owner RequestCpus RequestMemory
     ID   Owner RequestCpus RequestMemory
    599.0 jdoe  1           128
    599.1 jdoe  1           128
    599.2 jdoe  1           128
    599.3 jdoe  1           128

Add a column to the standard output:

.. code-block:: console

    $ condor_q -nobatch -aaf RequestMemory

Display jobs that have started more than 5 times:

.. code-block:: console

    $ condor_q -nobatch -constraint 'NumJobStarts > 5'

Count jobs by owner and state:

.. code-block:: console

    $ condor_q -group-by -long -attributes Owner,JobStatus

Print selected attributes as JSON, for use in a script:

.. code-block:: console

    $ condor_q 599.0 -json -attributes ClusterId,ProcId,JobStatus
    [
    {
      "ClusterId": 599,
      "JobStatus": 2,
      "ProcId": 0
    }
    ]

Print job ids using ``printf``-style formats:

.. code-block:: console

    $ condor_q -submitter jdoe -format "%d." ClusterId -format "%d\n" ProcId
    27.0
    27.1
    27.2

Save the queue to a file, and query it later:

.. code-block:: console

    $ condor_q -allusers -long > queue.ads
    $ condor_q -jobads queue.ads -nobatch

Explain why a job is not running. Look for conditions that match few or no
slots; here, no slot has as much memory as the job requests. Parts of the
output are omitted:

.. code-block:: console

    $ condor_q -better-analyze 600.0

    -- Schedd: ap1.example.com : <192.0.2.43:9618?...
    The Requirements expression for job 600.000 is

        (TARGET.Arch == "X86_64") && (TARGET.OpSys == "LINUX") &&
        (TARGET.Memory >= RequestMemory) &&
        ((TARGET.FileSystemDomain == MY.FileSystemDomain) ||
          (TARGET.HasFileTransfer))
    ...
    Job 600.000 defines the following attributes:

        FileSystemDomain = "ap1.example.com"
        RequestMemory = 524288 (mb)
    ...
    The Requirements expression for job 600.000 reduces to these conditions:

            Slots
    Step   Matched  Condition
    ----- --------- ---------
    [0]          25  TARGET.Arch == "X86_64"
    [1]          25  TARGET.OpSys == "LINUX"
    [3]           0  TARGET.Memory >= RequestMemory
    ...

    600.000:  Run analysis summary ignoring user priority.  Of 25 slots on 25 machines,
         25 slots are rejected by your job's requirements
          0 slots reject your job because of their own requirements
          0 slots match and are willing to run your job

    WARNING:  Be advised:
       No machines matched the job's constraints

Explain why a job does not match a particular machine:

.. code-block:: console

    $ condor_q -better-analyze -machine ep1.example.com 600.0

Summarize how many slots match each job:

.. code-block:: console

    $ condor_q -better-analyze:summary

    -- Schedd: ap1.example.com : <192.0.2.43:9618?...
    Analyzing matches for 5979 slots
                   Autocluster    Matches     Machine     Running     Serving
     JobId        Members/Idle Requirements Rejects Job  Users Job  Other User Available Owner
    ------------- ------------ ------------ ----------- ----------- ---------- --------- -----
    25764522.0    7/0                  5910         820        7/10       5046        34 jdoe
    25764682.0    9/0                  2172         603         9/9       1531        29 jdoe
    25765082.0    18/0                 2172         603        18/9       1531        29 jdoe
    25765900.0    1/0                  2172         603         1/9       1531        29 jdoe

Summarize how many jobs match each slot:

.. code-block:: console

    $ condor_q -better-analyze:summary,reverse

    -- Schedd: ap1.example.com : <192.0.2.43:9618?...
    Analyzing matches for 2885 jobs
                                   Slot  Slot's Req    Job's Req     Both
    Name                           Type  Matches Job Matches Slot    Match %
    ------------------------       ---- ------------ ------------ ----------
    slot1@ep1.example.com          Stat         2729            0       0.00
    slot1@ep2.example.com          Part            0         2793       0.00
    slot1_1@ep2.example.com        Dyn          2644         2792      91.37
    slot1_2@ep2.example.com        Dyn          2623         2601      85.10

Display a workflow with a nested DAG as one line per job. Each node here is a
cluster of two jobs:

.. code-block:: console

    $ condor_q -nobatch -dag

    -- Schedd: ap1.example.com : <192.0.2.43:9618?... @ 12/17/26 08:45:31
     ID      OWNER/NODENAME      SUBMITTED     RUN_TIME ST PRI SIZE CMD
     591.0   jdoe              12/17 08:45   0+00:00:27 R  0    2.4 condor_dagman -
     592.0    |-NodeA          12/17 08:45   0+00:00:21 R  0    0.0 sleep 60
     593.0    |-NodeB          12/17 08:45   0+00:00:21 R  0    0.0 sleep 60
     594.0    |-SubZ           12/17 08:45   0+00:00:21 R  0    2.4 condor_dagman -
     595.0     |-NodeSA        12/17 08:45   0+00:00:15 R  0    0.0 sleep 60
     596.0     |-NodeSB        12/17 08:45   0+00:00:15 R  0    0.0 sleep 60
     592.1    |-NodeA          12/17 08:45   0+00:00:21 R  0    0.0 sleep 300
     593.1    |-NodeB          12/17 08:45   0+00:00:21 R  0    0.0 sleep 300
     595.1     |-NodeSA        12/17 08:45   0+00:00:15 R  0    0.0 sleep 300
     596.1     |-NodeSB        12/17 08:45   0+00:00:15 R  0    0.0 sleep 300

    Total for query: 8 jobs; 0 completed, 0 removed, 0 idle, 8 running, 0 held, 0 suspended
    Total for jdoe@example.com: 8 jobs; 0 completed, 0 removed, 0 idle, 8 running, 0 held, 0 suspended
    Total for all users: 8 jobs; 0 completed, 0 removed, 0 idle, 8 running, 0 held, 0 suspended

Display the same workflow as a batch. Its 8 node jobs are running, and the TOTAL
column counts 4 nodes plus the nested DAG. The two DAGMan jobs are not counted:

.. code-block:: console

    $ condor_q

    -- Schedd: ap1.example.com : <192.0.2.43:9618?... @ 12/17/26 08:45:31
    OWNER BATCH_NAME     SUBMITTED   DONE   RUN    IDLE  TOTAL JOB_IDS         ALERTS
    jdoe  ex1.dag+591  12/17 08:45      _      8      _      5 592.0 ... 596.1

    Total for query: 8 jobs; 0 completed, 0 removed, 0 idle, 8 running, 0 held, 0 suspended
    Total for jdoe@example.com: 8 jobs; 0 completed, 0 removed, 0 idle, 8 running, 0 held, 0 suspended
    Total for all users: 8 jobs; 0 completed, 0 removed, 0 idle, 8 running, 0 held, 0 suspended

See Also
--------

:docman:`condor_submit`, :docman:`condor_history`, :docman:`condor_watch_q`,
:docman:`condor_status`, :docman:`condor_userprio`, :docman:`htcondor job status <htcondor>`

Availability
------------

Linux, MacOS, Windows
