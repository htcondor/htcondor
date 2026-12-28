Configuration for Access Points
===============================

:index:`condor_schedd policy<single: condor_schedd policy; configuration>`
:index:`policy configuration<single: policy configuration; submit host>`

Schedd Job Transforms
---------------------

:index:`job transforms`

The *condor_schedd* can transform jobs as they are submitted.
Transformations can be used to guarantee the presence of required job
attributes, to set defaults for job attributes the user does not supply,
or to modify job attributes so that they conform to schedd policy; an
example of this might be to automatically set accounting attributes
based on the owner of the job while letting the job owner indicate a
preference.

There can be multiple job transforms. Each transform can have a
Requirements expression to indicate which jobs it should transform and
which it should ignore. Transforms without a Requirements expression
apply to all jobs. Job transforms are applied in order. The set of
transforms and their order are configured using the Configuration
variable :macro:`JOB_TRANSFORM_NAMES`.

For each entry in this list there must be a corresponding
:macro:`JOB_TRANSFORM_<name>`
configuration variable that specifies the transform rules. Transforms
can use the same syntax as *condor_job_router* transforms; although unlike
the *condor_job_router* there is no default transform, and all
matching transforms are applied - not just the first one. (See the
:doc:`/grid-computing/job-router` section for information on the
*condor_job_router*.)

When a submission is a late materialization job factory,
transforms that would match the first factory job will be applied to the Cluster ad at submit time.
When job ads are later materialized, attribute values set by the transform
will override values set by the job factory for those attributes.

The following example shows a set of two transforms: one that
automatically assigns an accounting group to jobs based on the
submitting user, and one that shows one possible way to transform
Vanilla jobs to Docker jobs.

.. code-block:: condor-config

    JOB_TRANSFORM_NAMES = AssignGroup, SL6ToDocker

    JOB_TRANSFORM_AssignGroup @=end
       # map Owner to group using the existing accounting group attribute as requested group
       EVALSET AcctGroup = userMap("Groups",Owner,AcctGroup)
       EVALSET AccountingGroup = join(".",AcctGroup,Owner)
    @end

    JOB_TRANSFORM_SL6ToDocker @=end
       # match only vanilla jobs that have WantSL6 and do not already have a DockerImage
       REQUIREMENTS JobUniverse==5 && WantSL6 && DockerImage =?= undefined
       SET  WantDocker = true
       SET  DockerImage = "SL6"
       SET  Requirements = TARGET.HasDocker && $(MY.Requirements)
    @end

The AssignGroup transform above assumes that a mapfile that can map an
owner to one or more accounting groups has been configured via
:macro:`SCHEDD_CLASSAD_USER_MAP_NAMES`, and given the name "Groups".

The SL6ToDocker transform above is most likely incomplete, as it assumes
a custom attribute (``WantSL6``) that your pool may or may not use.

.. _submit-requirements:

Submit Requirements
-------------------

:index:`submit requirements`

The *condor_schedd* may reject job submissions, such that rejected jobs
never enter the queue. Rejection may be best for the case in which there
are jobs that will never be able to run; for instance, a job specifying
an obsolete universe, like standard.
Another appropriate example might be to reject all jobs that
do not request a minimum amount of memory. Or, it may be appropriate to
prevent certain users from using a specific submit host.

Rejection criteria are configured. Configuration variable
:macro:`SUBMIT_REQUIREMENT_NAMES`
lists criteria, where each criterion is given a name. The chosen name is
a major component of the default error message output if a user attempts
to submit a job which fails to meet the requirements. Therefore, choose
a descriptive name. For the three example submit requirements described:

.. code-block:: condor-config

    SUBMIT_REQUIREMENT_NAMES = NotStandardUniverse, MinimalRequestMemory, NotChris

The criterion for each submit requirement is then specified in
configuration variable 
:macro:`SUBMIT_REQUIREMENT_<Name>`, where ``<Name>`` matches the
chosen name listed in :macro:`SUBMIT_REQUIREMENT_NAMES`. The value is a
boolean ClassAd expression. The three example criteria result in these
configuration variable definitions:

.. code-block:: condor-config

    SUBMIT_REQUIREMENT_NotStandardUniverse = JobUniverse != 1
    SUBMIT_REQUIREMENT_MinimalRequestMemory = RequestMemory > 512
    SUBMIT_REQUIREMENT_NotChris = Owner != "chris"

Submit requirements are evaluated in the listed order; the first
requirement that evaluates to ``False`` causes rejection of the job,
terminates further evaluation of other submit requirements, and is the
only requirement reported. Each submit requirement is evaluated in the
context of the *condor_schedd* ClassAd, which is the ``MY.`` name space
and the job ClassAd, which is the ``TARGET.`` name space. Note that
:ad-attr:`JobUniverse` and :ad-attr:`RequestMemory` are both job ClassAd attributes.

Further configuration may associate a rejection reason with a submit
requirement with the :macro:`SUBMIT_REQUIREMENT_<Name>_REASON`.

.. code-block:: condor-config

    SUBMIT_REQUIREMENT_NotStandardUniverse_REASON = "This pool does not accept standard universe jobs."
    SUBMIT_REQUIREMENT_MinimalRequestMemory_REASON = strcat( "The job only requested ", \
      RequestMemory, " Megabytes.  If that small amount is really enough, please contact ..." )
    SUBMIT_REQUIREMENT_NotChris_REASON = "Chris, you may only submit jobs to the instructional pool."

The value must be a ClassAd expression which evaluates to a string.
Thus, double quotes were required to make strings for both
``SUBMIT_REQUIREMENT_NotStandardUniverse_REASON`` and
``SUBMIT_REQUIREMENT_NotChris_REASON``. The ClassAd function strcat()
produces a string in the definition of
``SUBMIT_REQUIREMENT_MinimalRequestMemory_REASON``.

Rejection reasons are sent back to the submitting program and will
typically be immediately presented to the user. If an optional
:macro:`SUBMIT_REQUIREMENT_<Name>_REASON` is not defined, a default reason
will include the ``<Name>`` chosen for the submit requirement.
Completing the presentation of the example submit requirements, upon an
attempt to submit a standard universe job, :tool:`condor_submit` would print

.. code-block:: console

    Submitting job(s).
    ERROR: Failed to commit job submission into the queue.
    ERROR: This pool does not accept standard universe jobs.

Where there are multiple jobs in a cluster, if any job within the
cluster is rejected due to a submit requirement, the entire cluster of
jobs will be rejected.

Submit Warnings
---------------

:index:`submit warnings`

Starting in HTCondor 8.7.4, you may instead configure submit warnings. A
submit warning is a submit requirement for which
:macro:`SUBMIT_REQUIREMENT_<Name>_IS_WARNING` is true. A submit
warning does not cause the submission to fail; instead, it returns a
warning to the user's console (when triggered via :tool:`condor_submit`) or
writes a message to the user log (always). Submit warnings are intended
to allow HTCondor administrators to provide their users with advance
warning of new submit requirements. For example, if you want to increase
the minimum request memory, you could use the following configuration.

.. code-block:: condor-config

    SUBMIT_REQUIREMENT_NAMES = OneGig $(SUBMIT_REQUIREMENT_NAMES)
    SUBMIT_REQUIREMENT_OneGig = RequestMemory > 1024
    SUBMIT_REQUIREMENT_OneGig_REASON = "As of <date>, the minimum requested memory will be 1024."
    SUBMIT_REQUIREMENT_OneGig_IS_WARNING = TRUE

When a user runs :tool:`condor_submit` to submit a job with :ad-attr:`RequestMemory`
between 512 and 1024, they will see (something like) the following,
assuming that the job meets all the other requirements.

.. code-block:: console

    Submitting job(s).
    WARNING: Committed job submission into the queue with the following warning:
    WARNING: As of <date>, the minimum requested memory will be 1024.

    1 job(s) submitted to cluster 452.

The job will contain (something like) the following:

.. code-block:: console

    000 (452.000.000) 10/06 13:40:45 Job submitted from host: <192.0.2.43:37317?addrs=192.0.2.43-37317+[2001-db8--43]-37317&noUDP&sock=19966_e869_5>
        WARNING: Committed job submission into the queue with the following warning: As of <date>, the minimum requested memory will be 1024.
    ...

Marking a submit requirement as a warning does not change when or how it
is evaluated, only the result of doing so. In particular, failing a
submit warning does not terminate further evaluation of the submit
requirements list. Currently, only one (the most recent) problem is
reported for each submit attempt. This means users will see (as they
previously did) only the first failed requirement; if all requirements
passed, they will see the last failed warning, if any.

Working with Remote Job Submission
''''''''''''''''''''''''''''''''''

:index:`of job queue, with remote job submission<single: of job queue, with remote job submission; High Availability>`

Remote job submission requires identification of the job queue,
submitting with a command similar to:

.. code-block:: console

      $ condor_submit -remote ap1.example.com myjob.submit

This implies the identification of a single *condor_schedd* daemon,
running on a single machine. With the high availability of the job
queue, there are multiple *condor_schedd* daemons, of which only one at
a time is acting as the single submission point. To make remote
submission of jobs work properly, set the configuration variable
:macro:`SCHEDD_NAME` in the local configuration to
have the same value for each potentially running *condor_schedd*
daemon. In addition, the value chosen for the variable :macro:`SCHEDD_NAME`
will need to include the at symbol (@), such that HTCondor will not
modify the value set for this variable. See the description of
:macro:`MASTER_NAME` in the :ref:`master_config_options` section for defaults and composition of valid values
for :macro:`SCHEDD_NAME`. As an example, include in each local configuration a value
similar to:

.. code-block:: condor-config

    SCHEDD_NAME = had-schedd@

Then, with this sample configuration, the submit command appears as:

.. code-block:: console

      $ condor_submit -remote had-schedd@  myjob.submit

Schedd Cron
-----------

:index:`Schedd Cron`

Just as an administrator can dynamically add new classad attributes
and values programmatically with a script to the startd's ads, the
same can be done with the classads the *condor_schedd* sends to the
collector.  However, these are less generally useful, as there is
no matchmaking with the schedd ads.  Administrators might want to 
use this to advertise some performance or resource usage of
the machine the schedd is running on for further monitoring.

See the section in :ref:`admin-manual/ep-policy-configuration:Startd Cron`
for examples and information about this.

Dedicated Scheduling
--------------------

:index:`dedicated scheduling`
:index:`under the dedicated scheduler<single: under the dedicated scheduler; MPI application>`

The dedicated scheduler is a part of the *condor_schedd* that handles
the scheduling of parallel jobs that require more than one machine
concurrently running per job. MPI applications are a common use for the
dedicated scheduler, but parallel applications which do not require MPI
can also be run with the dedicated scheduler. All jobs which use the
parallel universe are routed to the dedicated scheduler within the
*condor_schedd* they were submitted to. A default HTCondor installation
does not configure a dedicated scheduler; the administrator must
designate one or more *condor_schedd* daemons to perform as dedicated
scheduler.

Selecting and Setting Up a Dedicated Scheduler
''''''''''''''''''''''''''''''''''''''''''''''

We recommend that you select a single machine within an HTCondor pool to
act as the dedicated scheduler. This becomes the machine from upon which
all users submit their parallel universe jobs. The perfect choice for
the dedicated scheduler is the single, front-end machine for a dedicated
cluster of compute nodes. For the pool without an obvious choice for an access point, choose a machine that all users can log into, as well as
one that is likely to be up and running all the time. All of HTCondor's
other resource requirements for an access point apply to this machine,
such as having enough disk space in the spool directory to hold jobs.
See :ref:`admin-manual/monitoring:directories` for more information.

Configuration Examples for Dedicated Resources
''''''''''''''''''''''''''''''''''''''''''''''

Each execute machine may have its own policy for the execution of jobs,
as set by configuration. Each machine with aspects of its configuration
that are dedicated identifies the dedicated scheduler. And, the ClassAd
representing a job to be executed on one or more of these dedicated
machines includes an identifying attribute. An example configuration
file with the following various policy settings is
``/etc/examples/condor_config.local.dedicated.resource``.

Each execute machine defines the configuration variable
:macro:`DedicatedScheduler`, which identifies the dedicated scheduler it is
managed by. The local configuration file contains a modified form of

.. code-block:: condor-config

    DedicatedScheduler = "DedicatedScheduler@full.host.name"
    STARTD_ATTRS = $(STARTD_ATTRS), DedicatedScheduler

Substitute the host name of the dedicated scheduler machine for the
string "full.host.name".

If running personal HTCondor, the name of the scheduler includes the
user name it was started as, so the configuration appears as:

.. code-block:: condor-config

    DedicatedScheduler = "DedicatedScheduler@username@full.host.name"
    STARTD_ATTRS = $(STARTD_ATTRS), DedicatedScheduler

All dedicated execute machines must have policy expressions which allow
for jobs to always run, but not be preempted. The resource must also be
configured to prefer jobs from the dedicated scheduler over all other
jobs. Therefore, configuration gives the dedicated scheduler of choice
the highest rank. It is worth noting that HTCondor puts no other
requirements on a resource for it to be considered dedicated.

Job ClassAds from the dedicated scheduler contain the attribute
``Scheduler``. The attribute is defined by a string of the form

.. code-block:: condor-classad

    Scheduler = "DedicatedScheduler@full.host.name"

The host name of the dedicated scheduler substitutes for the string
full.host.name.

Different resources in the pool may have different dedicated policies by
varying the local configuration.

Policy Scenario: Machine Runs Only Jobs That Require Dedicated Resources
    One possible scenario for the use of a dedicated resource is to only
    run jobs that require the dedicated resource. To enact this policy,
    configure the following expressions:

    .. code-block:: condor-config

        START     = Scheduler =?= $(DedicatedScheduler)
        SUSPEND   = False
        CONTINUE  = True
        PREEMPT   = False
        KILL      = False
        WANT_SUSPEND   = False
        WANT_VACATE    = False
        RANK      = Scheduler =?= $(DedicatedScheduler)

    The :macro:`START` expression specifies that a job
    with the ``Scheduler`` attribute must match the string corresponding to the
    :macro:`DedicatedScheduler` attribute in the machine ClassAd. The
    :macro:`RANK` expression specifies that this same job
    (with the ``Scheduler`` attribute) has the highest rank. This
    prevents other jobs from preempting it based on user priorities. The
    rest of the expressions disable any other of the *condor_startd*
    daemon's pool-wide policies, such as those for evicting jobs when
    keyboard and CPU activity is discovered on the machine.

Policy Scenario: Run Both Jobs That Do and Do Not Require Dedicated Resources
    While the first example works nicely for jobs requiring dedicated
    resources, it can lead to poor utilization of the dedicated
    machines. A more sophisticated strategy allows the machines to run
    other jobs, when no jobs that require dedicated resources exist. The
    machine is configured to prefer jobs that require dedicated
    resources, but not prevent others from running.

    To implement this, configure the machine as a dedicated resource as
    above, modifying only the :macro:`START` expression:

    .. code-block:: condor-config

        START = True

Policy Scenario: Adding Desktop Resources To The Mix
    A third policy example allows all jobs. These desktop machines use a
    preexisting :macro:`START` expression that takes the machine owner's
    usage into account for some jobs. The machine does not preempt jobs
    that must run on dedicated resources, while it may preempt other
    jobs as defined by policy. So, the default pool policy is used for
    starting and stopping jobs, while jobs that require a dedicated
    resource always start and are not preempted.

    The :macro:`START`, :macro:`SUSPEND`, :macro:`PREEMPT`, and :macro:`RANK` policies are
    set in the global configuration. Locally, the configuration is
    modified to this hybrid policy by adding a second case.

    .. code-block:: condor-config

        SUSPEND    = Scheduler =!= $(DedicatedScheduler) && ($(SUSPEND))
        PREEMPT    = Scheduler =!= $(DedicatedScheduler) && ($(PREEMPT))
        RANK_FACTOR    = 1000000
        RANK   = (Scheduler =?= $(DedicatedScheduler) * $(RANK_FACTOR)) \
                       + $(RANK)
        START  = (Scheduler =?= $(DedicatedScheduler)) || ($(START))

    Define ``RANK_FACTOR`` to be a larger
    value than the maximum value possible for the existing rank
    expression. :macro:`RANK` is a floating point value,
    so there is no harm in assigning a very large value.

Preemption with Dedicated Jobs
''''''''''''''''''''''''''''''

The dedicated scheduler can be configured to preempt running parallel
universe jobs in favor of higher priority parallel universe jobs. Note
that this is different from preemption in other universes, and parallel
universe jobs cannot be preempted either by a machine's user pressing a
key or by other means.

By default, the dedicated scheduler will never preempt running parallel
universe jobs. Two configuration variables control preemption of these
dedicated resources: :macro:`SCHEDD_PREEMPTION_REQUIREMENTS` and
:macro:`SCHEDD_PREEMPTION_RANK`. These
variables have no default value, so if either are not defined,
preemption will never occur. :macro:`SCHEDD_PREEMPTION_REQUIREMENTS` must
evaluate to ``True`` for a machine to be a candidate for this kind of
preemption. If more machines are candidates for preemption than needed
to satisfy a higher priority job, the machines are sorted by
:macro:`SCHEDD_PREEMPTION_RANK`, and only the highest ranked machines are
taken.

Note that preempting one node of a running parallel universe job
requires killing the entire job on all of its nodes. So, when preemption
occurs, it may end up freeing more machines than are needed for the new
job. Also, preempted jobs will be re-run, starting again from the
beginning. Thus, the administrator should be careful when enabling
preemption of these dedicated resources. Enable dedicated preemption
with the configuration:

.. code-block:: condor-config

    STARTD_JOB_ATTRS = JobPrio
    SCHEDD_PREEMPTION_REQUIREMENTS = (My.JobPrio < Target.JobPrio)
    SCHEDD_PREEMPTION_RANK = 0.0

In this example, preemption is enabled by user-defined job priority. If
a set of machines is running a job at user priority 5, and the user
submits a new job at user priority 10, the running job will be preempted
for the new job. The old job is put back in the queue, and will begin
again from the beginning when assigned to a newly acquired set of
machines.

Grouping Dedicated Nodes into Parallel Scheduling Groups
''''''''''''''''''''''''''''''''''''''''''''''''''''''''

:index:`parallel scheduling groups`

In some parallel environments, machines are divided into groups, and
jobs should not cross groups of machines. That is, all the nodes of a
parallel job should be allocated to machines within the same group. The
most common example is a pool of machine using InfiniBand switches. For
example, each switch might connect 16 machines, and a pool might have
160 machines on 10 switches. If the InfiniBand switches are not routed
to each other, each job must run on machines connected to the same
switch. The dedicated scheduler's Parallel Scheduling Groups feature
supports this operation.

Each *condor_startd* must define which group it belongs to by setting the
:macro:`ParallelSchedulingGroup` variable in the configuration file, and
advertising it into the machine ClassAd. The value of this variable is a
string, which should be the same for all *condor_startd* daemons within a given
group. The property must be advertised in the *condor_startd* ClassAd by
appending :macro:`ParallelSchedulingGroup` to the :macro:`STARTD_ATTRS`
configuration variable.

The submit description file for a parallel universe job which must not
cross group boundaries contains

.. code-block:: condor-submit

    +WantParallelSchedulingGroups = True

The dedicated scheduler enforces the allocation to within a group.

High Availability of the Job Queue
----------------------------------

:index:`of job queue<single: of job queue; High Availability>`

.. warning::
    This High Availability configuration depends entirely on using
    an extremely reliably shared file server.  In our experience, only
    expensive, proprietary file servers are suitable for this role.
    Frequently, casual configuration of a Highly Available HTCondor
    job queue will result in lowered reliability.

For a pool where all jobs are submitted through a single machine in the
pool, and there are lots of jobs, this machine becoming nonfunctional
means that jobs stop running. The *condor_schedd* daemon maintains the
job queue. No job queue due to having a nonfunctional machine implies
that no jobs can be run. This situation is worsened by using one machine
as the single submission point. For each HTCondor job (taken from the
queue) that is executed, a *condor_shadow* process runs on the machine
where submitted to handle input/output functionality. If this machine
becomes nonfunctional, none of the jobs can continue. The entire pool
stops running jobs.

The goal of High Availability in this special case is to transfer the
*condor_schedd* daemon to run on another designated machine. Jobs
caused to stop without finishing can be restarted from the beginning, or
can continue execution using the most recent checkpoint. New jobs can
enter the job queue. Without High Availability, the job queue would
remain intact, but further progress on jobs would wait until the machine
running the *condor_schedd* daemon became available (after fixing
whatever caused it to become unavailable).

HTCondor uses its flexible configuration mechanisms to allow the
transfer of the *condor_schedd* daemon from one machine to another. The
configuration specifies which machines are chosen to run the
*condor_schedd* daemon. To prevent multiple *condor_schedd* daemons
from running at the same time, a lock (semaphore-like) is held over the
job queue. This synchronizes the situation in which control is
transferred to a secondary machine, and the primary machine returns to
functionality. Configuration variables also determine time intervals at
which the lock expires, and periods of time that pass between polling to
check for expired locks.

To specify a single machine that would take over, if the machine running
the *condor_schedd* daemon stops working, the following additions are
made to the local configuration of any and all machines that are able to
run the *condor_schedd* daemon (becoming the single pool submission
point):

.. code-block:: condor-config

    MASTER_HA_LIST = SCHEDD
    SPOOL = /share/spool
    HA_LOCK_URL = file:/share/spool
    VALID_SPOOL_FILES = $(VALID_SPOOL_FILES) SCHEDD.lock

Configuration macro :macro:`MASTER_HA_LIST`
identifies the *condor_schedd* daemon as the daemon that is to be
watched to make sure that it is running. Each machine with this
configuration must have access to the lock (the job queue) which
synchronizes which single machine does run the *condor_schedd* daemon.
This lock and the job queue must both be located in a shared file space,
and is currently specified only with a file URL. The configuration
specifies the shared space (:macro:`SPOOL`), and the URL of the lock.
:tool:`condor_preen` is not currently aware of the lock file and will delete
it if it is placed in the :macro:`SPOOL` directory, so be sure to add file
``SCHEDD.lock`` to :macro:`VALID_SPOOL_FILES[with HA Schedd]`.

As HTCondor starts on machines that are configured to run the single
*condor_schedd* daemon, the :tool:`condor_master` daemon of the first
machine looks at (polls) the lock and notices that no lock is held.
This implies that no *condor_schedd* daemon is running. This
:tool:`condor_master` daemon acquires the lock and runs the *condor_schedd*
daemon. Other machines with this same capability to run the
*condor_schedd* daemon look at (poll) the lock, but do not run the
daemon, as the lock is held. The machine running the *condor_schedd*
daemon renews the lock periodically.

If the machine running the *condor_schedd* daemon fails to renew the
lock (because the machine is not functioning), the lock times out
(becomes stale). The lock is released by the :tool:`condor_master` daemon if
:tool:`condor_off` or *condor_off -schedd* is executed, or when the
:tool:`condor_master` daemon knows that the *condor_schedd* daemon is no
longer running. As other machines capable of running the
*condor_schedd* daemon look at the lock (poll), one machine will be the
first to notice that the lock has timed out or been released. This
machine (correctly) interprets this situation as if the *condor_schedd*
daemon is no longer running. This machine's :tool:`condor_master` daemon then
acquires the lock and runs the *condor_schedd* daemon.

See the :ref:`master_config_options` section for details relating to the configuration variables used
to set timing and polling intervals.

Performance Tuning of the AP
----------------------------

Of the three roles (AP, CM, EP) in an HTCondor system, the AP is the most common
place performance tuning is done.  The CM is mostly stateless, and can
typically scale out to very large pools without much additional work.  The EP
daemons aren't resource intensive.  However, as the AP stores the state of all
the jobs under its control, and persistently stores frequent updates to those
jobs, it is not uncommon for the AP to exhaust system resources, like cpu, or
disk and network bandwidth.

Monitoring AP Performance
'''''''''''''''''''''''''

The *condor_schedd* is single threaded.  Practically, this means that it only
does one thing at a time, and often when it may be "busy" doing that one thing,
it is actually waiting on the system for some i/o to complete.  As such, it
will rarely appear to use 100% of a cpu in any system monitoring tool.  To help
gauge how busy the schedd is, it keeps track of a metric called
:ad-attr:`RecentDaemonCoreDutyCycle`.  This is a floating point value that
ranges from 0.0 (completely idle) to 1.0 (completely busy).  Values over 0.95
indicate the schedd is overloaded.  In extreme cases :tool:`condor_q` and
:tool:`condor_submit` may timeout and fail trying to communicate to an
overloaded schedd.  An administrator can see this attribute by running

.. code-block:: console

    $ condor_status -direct -schedd name-of-schedd -af RecentDaemonCoreDutyCycle


Recording AP performance over time
''''''''''''''''''''''''''''''''''

The command above reports the duty cycle *now*, which does not help with the
question an administrator usually has, namely what the AP was doing at three
o'clock this morning when users could not submit.  For that, the
*condor_schedd* keeps a history of its own daemon ClassAd, in the same spirit
as the job history file but recording the daemon rather than the jobs that
passed through it.

This is enabled by default: :macro:`<SUBSYS>_DAEMON_HISTORY` for the schedd
defaults to ``$(SPOOL)/schedd_daemon_history``.  Every time the schedd sends
its ad to the *condor_collector* it also appends that ad to this file, but no
more often than :macro:`SCHEDD_HISTORY_RECORD_INTERVAL` seconds (900 by
default).  Because the record rides along with the collector update, the real
interval between records is a multiple of :macro:`SCHEDD_INTERVAL`; with the
default settings of both knobs, a record lands every twenty minutes.  The file
is rotated at :macro:`MAX_DAEMON_HISTORY_LOG` bytes (20 MB by default) keeping
:macro:`MAX_DAEMON_HISTORY_ROTATIONS` older copies (one by default), so it
takes a bounded amount of space and needs no external cleanup, and
:tool:`condor_preen` will not remove it from the spool directory.  Setting the
knob to nothing turns the feature off:

.. code-block:: condor-config

    # Keep a record every five minutes instead, and more of them.
    SCHEDD_HISTORY_RECORD_INTERVAL = 300
    MAX_DAEMON_HISTORY_LOG = 200000000
    MAX_DAEMON_HISTORY_ROTATIONS = 5

    # Or, to disable the schedd's daemon history entirely:
    # SCHEDD_DAEMON_HISTORY =

Each record holds more than the ad the collector receives.  The schedd adds its
own verbose statistics, the DaemonCore statistics, and the file transfer queue
statistics before writing, so attributes that are too voluminous to advertise
pool-wide are still available afterwards.  Read the file with
:tool:`condor_history`, whose **-daemon** option displays a table of the
values most often wanted -- when the record was written, the duty cycle, the
number of running, idle and held jobs, and the depth of the transfer queues:

.. code-block:: console

    $ condor_history -daemon

Any other attribute of the record can be printed with the usual options, and
the records can be read from a remote AP with **-name**:

.. code-block:: console

    $ condor_history -daemon -name ap1.example.com -limit 24 \
          -af RecordWriteDate RecentDaemonCoreDutyCycle TotalRunningJobs TotalIdleJobs

Used this way the daemon history answers questions that no single
:tool:`condor_status` query can: whether the duty cycle climbed gradually or
spiked, whether a growing transfer queue preceded the slowdown, and how the
queue depth on this AP has trended over the past weeks.  It is not a substitute
for a real monitoring system -- the records are coarse, local to one AP, and
eventually rotate away -- but it is always there, which the monitoring system
frequently is not on the day it is needed.

.. note::

    Although :macro:`<SUBSYS>_DAEMON_HISTORY` is named for a subsystem, the
    *condor_schedd* is the only daemon that writes a daemon history today.

Horizontal Scaling
''''''''''''''''''

While the *condor_schedd* and the machine it runs on can be tuned to handle a
greater rate of jobs, every machine has some limit of jobs it can support.  The
main strategy for supporting more jobs in the system as a whole is simply by
running more schedds, or horizontal scaling.  This may require partitioning
users onto different access points, or submitting remotely, but at the end
of the day, the best way to scale out a very large HTCondor system is by adding
more *condor_schedd*'s.

Putting the schedd's database on the fastest disk
'''''''''''''''''''''''''''''''''''''''''''''''''

The *condor_schedd* frequently saves state to a file on disk, so that in the event
of a crash, no jobs will be lost on a restart.  The cost of this reliability,
though, is relatively high.  In addition to writing to the disk, the schedd
uses the fsync system call to force all the data onto the disk. By default,
this file named job_queue.log is written to the :macro:`SPOOL` directory.
However, the configuration option :macro:`JOB_QUEUE_LOG` will override this path.  Setting
:macro:`JOB_QUEUE_LOG` to point to a file on a solid state or nvme drive will
make the schedd faster.  Ideally, this path should be on a filesystem that only
holds this file.  Even if this file is on a fast disk, if that disk also holds
user data, the fsync call the schedd must run to ensure data is written to disk
may be delayed by other user activity on that disk.

Avoiding shared filesystems for event logs
''''''''''''''''''''''''''''''''''''''''''

Another type of file the *condor_schedd* frequently writes to are job event
logs, those specified by the :subcom:`log` submit command.  When these are on
NFS or other distributed or slow filesystems, the whole system can slow down
tremendously.  If possible, encourage users not to put their event logs on such
slow filesystems.

Promoting the use of the condor_watch_q tool
''''''''''''''''''''''''''''''''''''''''''''

Users like to see the progress of their work by running :tool:`condor_q`.  This
tool puts load on the *condor_schedd* every time it is run.  If users run this
at a high frequency, it can slow down the whole system.  This is particularly
impactful when run from a looping tool like the "watch" command.  The
:tool:`condor_watch_q` tool is a better choice, as it reads from the job's log,
and does not interact with the *condor_schedd* at all.

Promoting the use of late materializations, where appropriate
'''''''''''''''''''''''''''''''''''''''''''''''''''''''''''''

Each idle job in the schedd consumes some amount of memory.  If a user has
a large bag of jobs in one submit cluster, using late materialization can
dramatically decrease the amount of needed memory, and the time in the
*condor_schedd* to complete these jobs.  See the :tool:`condor_submit` 
commands :subcom:`max_idle` for more information.

Using third party (url / plugin) transfers when able
''''''''''''''''''''''''''''''''''''''''''''''''''''

HTCondor can transfer user's sandboxes to the EP in many ways.  The default
method, called HTCondor file transfer, or "cedar" file transfer, copies files
from the AP to the EP.  Obviously, this uses cpu, disk and network bandwidth on
the AP.  To the degree possible, changing large input file transfers from
cedar, to http transfers from some third party server, moves the load off of
the AP, and onto an http server.  If one http server isn't sufficient there are
many methods for scaling http servers to handle additional load.

Limiting CPU or I/O bound processing on the AP
''''''''''''''''''''''''''''''''''''''''''''''

The machine the *condor_schedd* runs on is typically a machine users can log
into, to prepare and submit jobs.  Sometimes, users will start long-running,
cpu or I/O heavy jobs on the access point, which can slow down the various
HTCondor services on that machine.  We encourage admins to try to limit this,
either by social pressure, or enforced by system limits on the user cpu.

.. _enabling htcondor annex:

Enabling ``htcondor annex`` on an AP
------------------------------------

The macro template :macro:`use feature:HPC_ANNEX` enables the ``annex``
noun of the :doc:`../man-pages/htcondor` command and configures HTCondor
to support it.

.. note::

    The following section is not normative; it reflects the implementation
    at the time of writing.

The annex pilot starts an EP which directly connects to the AP, using an
IDTOKEN generated by :doc:`../man-pages/condor_token_fetch`.  The AP will
only run a job on a directly-connected EP if that token's identifier is
the same as that job's :ad-attr:`Owner` attribute.  Obtaining this token will
naturally fail if the user running ``htcondor annex`` does not have
permission to submit jobs.  (The signing key used to generate the token is
automatically created as a result of the macro template and is used for no
other purpose.)

However, because the schedd does not have a stable address by default (its
shared port ID changes), the annex pilot needs a collector to look the
schedd up in.  So you will notice a small collector on the side; the
macro template calls it the "AP collector".  This collector performs two
other tasks: it generates the random key used to sign the pilot job's
token, and it holds a copy of the slot ads generated by annex EPs so that
``htcondor annex`` does not have to query the schedd for them, reducing
the load on that daemon.

The configuration assumes that IDTOKENS are enabled for both the schedd
and the collector, rather than trying to modify the security configuration
of those two daemons.

Finally, the macro template adds a job transform so that jobs submitted
with a ``TargetAnnexName`` attribute -- as jobs submitted via
``htcondor job submit --annex-name`` will have -- will only run on resources
with the same annex name and with the same owner.

Third-Party Storage for Self-Checkpointing Applications
-------------------------------------------------------

:ref:`users-manual/self-checkpointing-applications:self-checkpointing applications`
require more storage and bandwidth at the AP than equivalent non-checkpointing
jobs.  This can cause problems for both the HTCondor administrator -- having to
deal with the additional load -- and for the submitter, whose self-checkpointing
jobs may run unnecessarily slowly because of the limitations imposed by the AP's
disk and/or network bandwidth, or worse, be unable to run at all because the AP
has run out of storage space.

The solution is for users to set a :subcom:`checkpoint_destination` -- or the
administrator to choose a default for them
(see :macro:`use feature:DefaultCheckpointDestination`).  This allows HTCondor
to store and retrieve checkpoints from third-party storage services (e.g., a
Pelican Platform data federation or S3).  Of course, superseded checkpoints, and
checkpoints from jobs which have completed, must also be deleted.  This
requires additional configuration.  Specifically, although HTCondor's
file-transfer plug-ins know how to upload and download files, they don't know
how to delete them; some other method must be specified to HTCondor.  See
:ref:`self-checkpointing-jobs` for details.

In order to conserve storage space, HTCondor defaults to keeping only one
"extra" checkpoint; each time a new checkpoint finishes uploading,
HTCondor will keep the newly-uploaded checkpoint, the immediately-previous
checkpoint, and remove (or schedule the removal of) all the rest (of which
there will normally be only one).  Note that this means self-checkpoint jobs
which use third-party storage will need three times the storage space of a single checkpoint: one for the current
checkpoint, one for the previous checkpoint, and one for the checkpoint
currently being uploaded.  You can adjust the number of checkpoints to keep
by setting :macro:`DEFAULT_NUM_EXTRA_CHECKPOINTS`.

HTCondor stores this extra checkpoint by default to guard against corrupted
checkpoints: it computes and records the checksum of every file uploaded as
part of a checkpoint and computes and compares the checksum of every file
downloaded from a checkpoint; if any don't match, the checkpoint is considered
invalid and deleted, and the job is rescheduled (and will resume from the
"extra" checkpoint(s), if one remains available).

.. _job-epoch-history:

Job Epoch History
-----------------

:index:`job epoch history`
:index:`epoch history<single: epoch history; job history>`
:index:`run instance`

The history file named by :macro:`HISTORY` holds one record per job, written
when the job leaves the queue.  A job that is evicted and restarted, or that
fails and is retried, still leaves only that single final record, so questions
about *individual run attempts*, how many times did this job start, which machine ran
it the first time, how long did input transfer take on each attempt, which
transfer plugin failed, cannot be answered from the job history at all.  The
*job epoch history* addresses this issue.  Every time a *condor_shadow* runs a job it
appends records describing that one run to a separate archive.  Each run is
called an *epoch*, or a *run instance*, and is numbered in the record attribute
``RunInstanceID``, starting at zero for a job's first run.

Epoch history is written by the AP's shadows, and is enabled by default:
:macro:`JOB_EPOCH_HISTORY` defaults to ``$(SPOOL)/epoch_history``.  The file is
rotated like the job history file, at :macro:`MAX_EPOCH_HISTORY_LOG` bytes (20
MB by default) keeping :macro:`MAX_EPOCH_HISTORY_ROTATIONS` older copies (2 by
default), so it occupies a bounded amount of space and needs no external
cleanup.  :tool:`condor_preen` knows about the configured file and will not
remove it from the spool directory.  To move the archive, or to turn the
feature off entirely by setting it to nothing:

.. code-block:: condor-config

    # Somewhere with more room than SPOOL.
    JOB_EPOCH_HISTORY = /var/log/condor/epoch_history
    MAX_EPOCH_HISTORY_LOG = 200000000
    MAX_EPOCH_HISTORY_ROTATIONS = 5

    # Or, to disable epoch history entirely:
    # JOB_EPOCH_HISTORY =

A single run of a job produces several records, each one a ClassAd followed by
a banner line naming its type, the job id, the run instance, and the time it
was written:

.. code-block:: text

    *** EPOCH ClusterId=12 ProcId=0 RunInstanceId=1 Owner="alice" CurrentTime=1758000000

The types are:

.. list-table::
    :header-rows: 1
    :widths: 15 85

    * - Type
      - Written
    * - ``SPAWN``
      - When the *condor_shadow* starts, before the job runs.  By default this
        is a small ad identifying the job and the run; see
        :macro:`SPAWN_JOB_ATTRS`.
    * - ``INPUT``
      - When input transfer for the run finishes, with the file transfer
        plugin invocations and their results.
    * - ``COMMON``
      - When a common files transfer finishes, with the same plugin
        information plus statistics about the common file transfer.
    * - ``CHECKPOINT``
      - When a self-checkpointing job transfers a checkpoint.
    * - ``OUTPUT``
      - When output transfer for the run finishes.
    * - ``EPOCH``
      - When the run ends, whether the job completed, was held, or was
        evicted.  This is the full job ClassAd as it stood at the end of that
        run, so it carries the exit status, resource usage, and the machine
        the job ran on.

The transfer records describe a transfer, not a job, so only a few job
attributes are copied into them: the job's user, project name, global job id,
DAGMan job id, batch id, batch name, and the machine it ran on are always
included, and :macro:`TRANSFER_JOB_ATTRS` names any others to copy.  A single record type can
override that list with a knob of its own named after the type --
``INPUT_JOB_ATTRS``, ``OUTPUT_JOB_ATTRS``, ``CHECKPOINT_JOB_ATTRS`` or
``COMMON_JOB_ATTRS``.  Attributes that a job does not have are skipped.

Read the archive with :tool:`condor_history`.  The **-epochs** option reads the
epoch history rather than the job history, and by default displays the
``EPOCH`` records:

.. code-block:: console

    $ condor_history -epochs
    $ condor_history -epochs 12.0

The **-transfer-history** option displays the ``INPUT``, ``OUTPUT`` and
``CHECKPOINT`` records instead, optionally narrowed to particular types.  These
records have no default display format, so one must be given:

.. code-block:: console

    $ condor_history -transfer-history -json
    $ condor_history -transfer-history:IO -af RunInstanceID RemoteHost TransferSuccess

Epoch records can also be shipped to Elasticsearch by :tool:`condor_adstash`
with its ``--schedd_job_epoch_history`` and ``--schedd_transfer_epoch_history``
options; see :ref:`admin-manual/monitoring:Searching Job History in Elasticsearch and OpenSearch`.

Per-job epoch files
'''''''''''''''''''

Instead of, or in addition to, the single archive, the shadow can write one
file per job.  Setting :macro:`JOB_EPOCH_HISTORY_DIR` to an existing directory
makes each job's records go to ``job.runs.<cluster>.<proc>.ads`` in that
directory, which is convenient when something outside HTCondor consumes the
records for one job at a time.

These files are neither rotated nor cleaned up, so the directory grows without
bound until something removes them.  Reading them with ``-epochs:d`` deletes
each file once it has been read, which makes :tool:`condor_history` the
consumer that also does the cleanup:

.. code-block:: console

    $ condor_history -epochs:d -directory

Note that :tool:`condor_preen` does not know about this directory, so it should
be placed outside ``$(SPOOL)`` or added to :macro:`VALID_SPOOL_FILES`.

.. _archive-librarian:

Archive Librarian
-----------------

The archive librarian is a daemon that makes an SQLite3 database indexing
historical job records stored within an Access Point's :macro:`HISTORY` file.
The purpose of the librarian's database is:

1. Keep a smaller amount of metadata about what jobs have completed for longer.
2. Allow client tools to quickly locate a full archived record assuming
   the associated file has not been rotated out.

To enable simply set the following in the configuration

.. code-block:: condor-config

    # Version conditional to prevent older versions from failing
    # to read configuration
    if version >= 25.11.0
        use feature:librarian
    endif

The following tools will automatically utilize the librarian in certain cases
when the Access Point is configured with :config:`USING_LIBRARIAN = True`

.. list-table::
    :header-rows: 1
    :widths: 20 15 80

    * - Tool
      - Disable
      - Conditions
    * - :tool:`condor_history`
      - ``-no-librarian``
      - When asked to query final job records for a specific user or cluster,
        a set of specific job ids, or the jobs of a DAGMan workflow or batch
        (``-dagid``, ``-batchid``, ``-batchname``). This includes remote
        queries of a *condor_schedd* (``-name``) version 26.3.0 or newer.
    * - :meth:`htcondor2.Schedd.history`
      - ``use_librarian=False``
      - When given the ``users``, ``jobs``, ``batchnames``, ``batchids``,
        or ``dagids`` filters.

.. note::

    The **Disable** section denotes how to disable the use of the librarian
    database even when enabled. This may be useful for cases of jobs that have
    recently finished but are not indexed yet and thus appear to not exist in
    the history.

Update Process
''''''''''''''

The librarian will periodically scan the archive files reading new entries
and update the database accordingly. The librarian reads from oldest to newest
to reduce the chance of losing record metadata before files are rotated.
The librarian will always begin reading from where it left off or the oldest
point it discovers. During the update process, if the backing database is found
to be over the configured size then it will garbage collect old job id and job
record entries associated with archive files that have already rotated out. This
process will prioritize removing entries associated with the oldest timestamped
history files. Garbage collection also timestamps any user left with no indexed
jobs, and removes users that have had no indexed jobs for longer than
:macro:`LIBRARIAN_USER_RETENTION_DAYS`. A user that has new jobs indexed before
being removed is retained as normal.

.. note::

    The librarian may take some time to initially process any backlog of
    records on startup.

Schema
''''''

The librarian maintains a SQLite database with six tables. Five are persistent;
``Status`` accumulates one row per update cycle and is periodically pruned.

.. tabs::

    .. tab:: Files

        Tracks each archive file the librarian has discovered, including rotated copies.

        .. list-table::
           :header-rows: 1
           :widths: 20 12 8 60

           * - Column
             - Type
             - Default
             - Description
           * - ``FileId``
             - INTEGER
             - —
             - Primary key (auto-increment).
           * - ``FileName``
             - TEXT
             - —
             - Absolute path of the archive file (e.g. ``/var/lib/condor/history`` or ``/var/lib/condor/history.20240101T120000``).
           * - ``FileInode``
             - INTEGER
             - —
             - Inode number used for rotation detection on POSIX systems.
           * - ``FileHash``
             - TEXT
             - —
             - FNV-1a hex hash of the first record; used as the rotation identity on Windows.
           * - ``LastOffset``
             - INTEGER
             - —
             - Byte position after the last record processed in this file.
           * - ``DateOfRotation``
             - INTEGER
             - —
             - Unix timestamp set when the file is rotated. ``NULL`` while the file is active.
           * - ``DateOfDeletion``
             - INTEGER
             - —
             - Unix timestamp set when the file disappears from disk. ``NULL`` while present.
           * - ``FullyRead``
             - INTEGER
             - 0
             - Set to ``1`` once a rotated file reaches clean EOF and its reader is released.
           * - ``AvgRecordSize``
             - REAL
             - 0.0
             - Running mean of compressed ClassAd record sizes in bytes (used for backlog estimation).
           * - ``RecordsRead``
             - INTEGER
             - 0
             - Count of records processed from this file across all cycles.

        **Indexes**

        - ``idx_unique_inode_hash`` — unique on ``(FileInode, FileHash)``; enforces that the same physical file is never registered twice.
        - ``idx_date_of_deletion`` — on ``DateOfDeletion``; speeds up the garbage collection file selection query.

    .. tab:: Users

        One row per unique submitting user, normalized out of ``Jobs`` to save space.

        .. list-table::
           :header-rows: 1
           :widths: 20 12 8 60

           * - Column
             - Type
             - Default
             - Description
           * - ``UserId``
             - INTEGER
             - —
             - Primary key.
           * - ``UserName``
             - TEXT
             - —
             - HTCondor owner string (unique constraint enforced).
           * - ``DateOfLastJob``
             - INTEGER
             - —
             - Unix timestamp set by garbage collection when the user's last indexed job is
               removed. ``NULL`` while the user has indexed jobs, and cleared back to ``NULL``
               when a new job for the user is indexed. Users are removed once this is older
               than :macro:`LIBRARIAN_USER_RETENTION_DAYS`.

    .. tab:: JobLists

        Groups all jobs of a cluster together under a single owner, so cluster-level
        queries can be answered with a single index lookup.

        .. list-table::
           :header-rows: 1
           :widths: 20 12 8 60

           * - Column
             - Type
             - Default
             - Description
           * - ``JobListId``
             - INTEGER
             - —
             - Primary key.
           * - ``ClusterId``
             - INTEGER
             - —
             - HTCondor cluster ID (not null).
           * - ``UserId``
             - INTEGER
             - —
             - Foreign key → ``Users.UserId``.

        **Indexes**

        - ``idx_unique_cluster_user`` — unique on ``(ClusterId, UserId)``; one ``JobList`` per cluster/owner pair.
        - ``idx_UserIdInJobLists`` — on ``UserId``; used by garbage collection to check whether a user has any remaining jobs.

    .. tab:: Jobs

        One row per job (``ClusterId.ProcId``), populated from spawn ads.

        .. list-table::
           :header-rows: 1
           :widths: 20 12 8 60

           * - Column
             - Type
             - Default
             - Description
           * - ``JobId``
             - INTEGER
             - —
             - Primary key (auto-increment).
           * - ``ClusterId``
             - INTEGER
             - —
             - HTCondor cluster ID (not null).
           * - ``ProcId``
             - INTEGER
             - —
             - HTCondor proc ID (not null).
           * - ``UserId``
             - INTEGER
             - —
             - Foreign key → ``Users.UserId``.
           * - ``TimeOfCreation``
             - INTEGER
             - —
             - Unix timestamp when the job was first submitted.
           * - ``JobListId``
             - INTEGER
             - —
             - Foreign key → ``JobLists.JobListId``.

        **Indexes**

        - ``idx_unique_cluster_proc_jobs`` — unique on ``(ClusterId, ProcId)``; prevents duplicate proc entries.
        - ``idx_OwnerInJobs`` — on ``UserId``; accelerates owner-filtered history queries.
        - ``idx_JobListIdInJobs`` — on ``JobListId``; accelerates cluster-level aggregation.

    .. tab:: JobRecords

        One row per completed job ad ingested from an archive file. Multiple records
        for the same ``JobId`` are possible if the ad appears in more than one file
        (e.g. after a rotation).

        .. list-table::
           :header-rows: 1
           :widths: 20 12 8 60

           * - Column
             - Type
             - Default
             - Description
           * - ``JobRecordId``
             - INTEGER
             - —
             - Primary key (auto-increment).
           * - ``Offset``
             - INTEGER
             - —
             - Byte offset within the archive file where this record begins.
           * - ``CompletionDate``
             - INTEGER
             - —
             - Unix timestamp from the job's ``CompletionDate`` ClassAd attribute.
           * - ``JobId``
             - INTEGER
             - —
             - Foreign key → ``Jobs.JobId``.
           * - ``FileId``
             - INTEGER
             - —
             - Foreign key → ``Files.FileId``; identifies which archive file holds the raw ad.
           * - ``JobListId``
             - INTEGER
             - —
             - Foreign key → ``JobLists.JobListId``; denormalized here to speed up cluster-count queries without joining through ``Jobs``.
           * - ``DAGManJobId``
             - INTEGER
             - NULL
             - The ``DAGManJobId`` ClassAd attribute from the job ad. ``NULL`` when the job was not submitted as part of a DAG.
           * - ``JobBatchId``
             - TEXT
             - NULL
             - The ``JobBatchId`` ClassAd attribute from the job ad. ``NULL`` when not present in the record.
           * - ``JobBatchName``
             - TEXT
             - NULL
             - The ``JobBatchName`` ClassAd attribute from the job ad. ``NULL`` when not present in the record.

        **Indexes**

        - ``idx_JobIdInJobRecords`` — on ``JobId``.
        - ``idx_JobListIdInJobRecords`` — on ``JobListId``.
        - ``idx_FileIdInJobRecords`` — on ``FileId``; used by garbage collection to find all records in a file slated for deletion.

    .. tab:: Status

        Append-only cycle log. One row is inserted after every update cycle and rows
        older than :macro:`LIBRARIAN_STATUS_RETENTION_SECONDS` are pruned each cycle.

        .. list-table::
           :header-rows: 1
           :widths: 24 12 8 56

           * - Column
             - Type
             - Default
             - Description
           * - ``StatusId``
             - INTEGER
             - —
             - Primary key (auto-increment).
           * - ``TimeOfUpdate``
             - INTEGER
             - —
             - Unix timestamp for this cycle (not null).
           * - ``FileIdLastRead``
             - INTEGER
             - —
             - ``FileId`` of the last archive file touched in this cycle.
           * - ``FileOffsetLastRead``
             - INTEGER
             - —
             - Byte offset after the last record read in that file.
           * - ``TotalRecordsRead``
             - INTEGER
             - 0
             - Number of records processed during this cycle.
           * - ``DurationMs``
             - INTEGER
             - 0
             - Wall-clock duration of the cycle in milliseconds.
           * - ``JobBacklogEstimate``
             - INTEGER
             - 0
             - Estimated number of unprocessed job ads remaining across all tracked files.
           * - ``HitMaxIngestLimit``
             - BOOLEAN
             - 0
             - ``1`` if the cycle stopped early because :macro:`LIBRARIAN_MAX_UPDATES_PER_CYCLE` was reached.
           * - ``GarbageCollectionRun``
             - BOOLEAN
             - 0
             - ``1`` if garbage collection executed during this cycle.
           * - ``RecordsLostOnInsertFailure``
             - INTEGER
             - 0
             - Count of job ads read from disk but dropped during this cycle because the database
               insert transaction failed and was rolled back.

        **Indexes**

        - ``idx_TimeOfUpdateInStatus`` — on ``TimeOfUpdate``; used by the pruning query to efficiently drop old rows.

    .. tab:: StatusData

        Holds cumulative running statistics across all cycles, updated on every cycle.
        Normally contains a single active row (``StatusDataId = 1``). When any integer
        counter (``TotalCycles``, ``TotalAdsIngested``, or ``TotalRecordsLost``) would
        overflow ``INT64_MAX``, the active row is automatically rotated to
        ``StatusDataId = 2`` and the affected counters reset to ``0``. At most two rows
        exist at any time: row ``1`` (active) and row ``2`` (pre-reset snapshot).

        .. list-table::
           :header-rows: 1
           :widths: 28 12 60

           * - Column
             - Type
             - Description
           * - ``StatusDataId``
             - INTEGER
             - Primary key; ``1`` for the active row, ``2`` for the pre-reset snapshot
               preserved after a counter overflow. CHECK constraint allows only these two values.
           * - ``AvgAdsIngestedPerCycle``
             - REAL
             - Cumulative mean of records processed per cycle.
           * - ``AvgIngestDurationMs``
             - REAL
             - Cumulative mean cycle duration in milliseconds.
           * - ``MeanIngestHz``
             - REAL
             - Cumulative mean ingest rate in ads per second.
           * - ``MeanArrivalHz``
             - REAL
             - Estimated mean arrival rate of new ads (ads/sec), updated when the daemon begins an update cycle.
           * - ``MeanBacklogEstimate``
             - REAL
             - Cumulative mean estimated backlog across all cycles.
           * - ``TotalCycles``
             - INTEGER
             - Total number of update cycles completed. Resets to ``0`` if it would overflow
               ``INT64_MAX``; when this happens all Welford rolling means are also reset to
               ``0`` (since they use the cycle count as their denominator).
           * - ``TotalAdsIngested``
             - INTEGER
             - Cumulative count of job ads successfully ingested across all cycles. Resets to
               ``0`` if it would overflow ``INT64_MAX``.
           * - ``TotalRecordsLost``
             - INTEGER
             - Cumulative count of job ads read from disk but dropped due to a failed database
               insert transaction. Resets to ``0`` if it would overflow ``INT64_MAX``.
           * - ``HitMaxIngestLimitRate``
             - REAL
             - Rolling proportion of cycles that hit :macro:`LIBRARIAN_MAX_UPDATES_PER_CYCLE`.
           * - ``LastRunLeftBacklog``
             - BOOLEAN
             - ``1`` if the most recent cycle did not drain the backlog.
           * - ``TimeOfLastUpdate``
             - INTEGER
             - Unix timestamp of the most recent update.
