*condor_submit*
===============

Place one or more jobs on an HTCondor Access Point for execution.

:index:`condor_submit<double: condor_submit; HTCondor commands>`

Synopsis
--------

**condor_submit** **-help** [*topic*\ [,\ *topic*...]]

**condor_submit** **-capabilities[:N]** [**-name** *name*] [**-pool** *hostname[:port]*]

**condor_submit** [*OPTIONS*] [*<submit-variable>=<value>* ...] [*submit description file* | **-**]
[**-queue** *queue_arguments* | **-iterate** *iterate_arguments* | **-table** *table_file*]

where *OPTIONS* are

[**-terse**] [**-verbose**] [**-unused**] [**-debug[:**\ *categories*\ **]**]
[**-file** *submit_file*] [**-name** *name*] [**-remote** *name*]
[**-addr** *"<a.b.c.d:port>"*] [**-pool** *hostname[:port]*] [**-disable**] [**-spool**]
[**-append** *command* ...] [**-batch-name** *batch_name*] [**-batch-id** *batch_id*]
[**-dump** *filename*] [**-dry-run[:**\ *options*\ **]** *file*] [**-interactive**] [**-factory**]
[**-allow-crlf-script**] [**-maxjobs** *number-of-jobs*] [**-single-cluster**]

Description
-----------

Place one or more jobs described by the :docman:`htcondor-jdl` (JDL) on an
HTCondor Access Point for execution. *condor_submit* requires one or
more JDL commands to direct the queueing of jobs. These commands may come
from any combination of a file, standard input, or the command line.

Multiple jobs can be queued at once, contained in a single set of jobs called
a cluster. It is advantageous to queue multiple jobs into a single cluster
because you can manage all those jobs as a single unit with other commands
such as :docman:`condor_rm` and :docman:`condor_q`.

Upon success, *condor_submit* reports the :ad-attr:`ClusterId` of each
cluster created so that the jobs can be identified by other tools.

.. note::

    Placement of jobs from a Windows machine requires a stashed password
    to allow HTCondor to impersonate the submitting user. To stash a
    password use :docman:`condor_store_cred`.

Options
-------

 *submit description file*
    Path to the file of submit commands. If ``-``, commands are read from
    standard input and **-verbose** is implied (override with **-terse**).
 **<submit-variable>=<value>**
    Set a submit command or variable as if it were the first line of the
    submit description file. Use no white space around the ``=``, or quote
    the entire argument.
 **-help** [*topic*\ [,\ *topic*...]]
    Display usage information and exit. Given one or more comma separated
    *topic*\ s, instead print what *condor_submit* knows about:

    - ``commands``: all submit commands.
    - ``attributes``: job attributes set by submit commands. Combine with
      ``commands`` to show each command, its attribute, and how it is processed.
 **-terse**
    Display only the range of job ids submitted.
 **-verbose**
    Display the full ClassAd of each job submitted.
 **-unused**
    Toggle the warnings about submit variables that are defined but never
    used, which often reveal misspelled submit commands. Warnings are on
    unless :macro:`WARN_ON_UNUSED_SUBMIT_FILE_MACROS` is ``False``.
 **-debug[:**\ *categories*\ **]**
    Causes debugging information to be sent to ``stderr``, based on the
    value of the configuration variable :macro:`TOOL_DEBUG`. If
    *categories* is given, it is used instead of :macro:`TOOL_DEBUG`, and
    takes the same form (e.g. ``-debug:D_SECURITY,D_NETWORK``).
 **-file** *submit_file*
    Same as giving *submit_file* as the *submit description file* argument.
 **-name** *name*
    Submit to the named *condor_schedd* rather than the local one.
 **-remote** *name*
    Same as **-name** *name* **-spool**.
 **-addr** *"<a.b.c.d:port>"*
    Submit to the *condor_schedd* at the given sinful string address.
 **-pool** *hostname[:port]*
    Use the central manager *hostname* and optional port to locate the
    *condor_schedd* given by **-name** or **-remote**.
 **-capabilities[:**\ *N*\ **]**
    Display the *condor_schedd*'s submit capabilities, such as late
    materialization, job sets, and administrator defined extended submit
    commands, then exit. When *N* is greater than 1, also print the raw
    capabilities ClassAd.
 **-disable**
    Skip the checks that input files are readable and output files (such
    as :subcom:`output` and :subcom:`log`) are writable. Implied by
    **-spool**, **-remote**, **-factory**, and **-dump**.
 **-spool**
    Transfer the input files, job event log, and credentials to the
    *condor_schedd* at submit time, so local copies may then change without
    affecting the jobs. Retrieve output with :tool:`condor_transfer_data`.
 **-a/-append** *command*
    Add *command* after all commands in the submit description file but
    before its **queue** statement. May be given multiple times. An
    appended **queue** statement is treated as **-queue**. The file is not
    modified.
 **-batch-name** *batch_name*
    Set :ad-attr:`JobBatchName`, which :tool:`condor_q` uses to group jobs.
    Overrides :subcom:`batch_name` in the submit description file.
 **-batch-id** *batch_id*
    Set :ad-attr:`JobBatchId`. Overrides :subcom:`batch_id` in the submit
    description file.
 **-queue** *queue_arguments*
    Supply the **queue** statement, which the submit description file must
    then not contain. Arguments are consumed until one begins with ``-``,
    so place this option last.

    .. note::
        On a Unix command line, the shell expands file globs before parsing
        occurs.

 **-iterate** *iterate_arguments*
    Like **-queue**, but supply an **Iterate** statement instead of a
    **Queue** statement.
 **-table** *table_file*
    Supply an **Iterate FROM TABLE** *table_file* statement, which the
    submit description file must then not contain.
 **-factory**
    Submit the jobs as a single late materialization job factory, the same
    as setting :subcom:`max_materialize`.
 **-maxjobs** *N*
    Submit nothing and fail if more than *N* jobs would be queued.
    ``0`` or ``-1`` means no limit. Has no effect when the jobs are
    submitted as a late materialization factory (**-factory**,
    :subcom:`max_materialize`, or :subcom:`max_idle`).
 **-single-cluster**
    Submit nothing and fail if more than one cluster would be created.

    .. warning::

        The use of multiple :subcom:`queue` statements in a submit
        file is deprecated.

 **-interactive**
    Submit a sleeping vanilla universe job and, once it runs, open a shell
    on it with :tool:`condor_ssh_to_job`. Policy expressions such as
    :subcom:`requirements` from a given submit description file are kept,
    but :subcom:`executable` and :subcom:`universe` are replaced. Sets
    :classad:`InteractiveJob = True` in the job ClassAd.

    .. note::
        Not available on Windows.

 **-allow-crlf-script**
    Downgrade the error for an executable script whose ``#!`` line ends in
    Windows (CRLF) line endings to a warning. Unix systems cannot run such
    a script.
 **-dry-run[:options]** *file*
    Process the submit description file and write the result to *file*
    (``-`` for ``stdout``) without submitting anything. By default, the
    output is the attributes that would be sent to the *condor_schedd*,
    where each job lists only what differs from its cluster. *options* is a
    comma separated list of:

    - ``full``: write each job's complete ClassAd instead.
    - ``hash``: also print the submit variables, without defaults.
    - ``def``: include default values when printing submit variables.
    - ``tpl`` or ``template``: also print the submit templates in use.
    - ``digest``: also print the late materialization digest.
    - ``jobset``: also print the job set ClassAd.
    - ``cluster=``\ *N*: pretend the next cluster id is *N*.
    - ``oauth=``\ *N*: pretend OAuth credential checks succeed when *N* is
      non-zero, or fail when it is zero.

    Requires an explicit *submit description file* argument (``-`` for
    ``stdin``), so that *file* is not mistaken for the submit description
    file. Cannot be combined with **-dump**.
 **-dump** *filename*
    Write the job ClassAds to *filename* (``-`` for ``stdout``) instead of
    submitting them. Requires an explicit *submit description file* argument
    (``-`` for ``stdin``). Cannot be combined with **-dry-run**.

.. hidden::

    Hidden Options
    ~~~~~~~~~~~~~~

    The following options are not printed by **condor_submit -help** and
    are subject to change without notice.

    **-digest** *file*
        With **-factory**, write the late materialization digest to *file*.
    **-generator**
        Same as **-factory**.
    **-force-mpi-universe**
        Allow submission of the obsolete MPI universe.

General Remarks
---------------

If no *submit description file* argument is given and none of **-queue**,
**-iterate**, or **-table** is given, commands are taken automatically from
standard input.

Lengthy lines within a *submit description file* can be split onto multiple
lines using the backslash ``\`` line continuation character.

Any line beginning with the pound character ``#`` will be treated as a comment
within the *submit description file*.

For security reasons, HTCondor will refuse to run any jobs submitted
by user root (UID = 0) or by a user whose default group is group
wheel (GID = 0). Jobs submitted by user root or a user with a default
group of wheel will appear to sit forever in the queue in an idle
state.

All path names specified in the submit description file must be less
than 256 characters in length, and command line arguments must be
less than 4096 characters in length; otherwise, *condor_submit*
gives a warning message but the jobs will not execute properly.

Custom job attributes are set with ``My.<attribute> = <expression>`` (or
``+<attribute> = <expression>``), either in the *submit description file* or
on the command line (e.g. ``My.Project='"Genomics"'``). The value is a ClassAd
expression, so strings need double quotes.

.. warning::

    Requesting multiple jobs to write/modify the same file or altering
    any files accessed by a job in the queue will likely lead to incorrect
    or bizarre behavior.

Submit Description File Commands
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

For the full list of submit description file commands, see
:docman:`htcondor-jdl`.

.. Redirect old URL JDL command references to new location

.. raw:: html

    <script src="../_static/generated/js/subcom-redirect.js" defer></script>

Exit Status
-----------

0  -  Success

1  -  Failure, including exceeding **-maxjobs**, **-single-cluster**, or the
:macro:`MAX_JOBS_PER_OWNER` / :macro:`MAX_JOBS_PER_SUBMISSION` limits

255  -  The number of jobs in a single cluster exceeded
:macro:`SUBMIT_MAX_PROCS_IN_CLUSTER` (appears as ``-1`` on Windows)

Examples
--------

Submit the jobs described in the submit description file ``job.sub``:

.. code-block:: console

    $ condor_submit job.sub

A simple submit description file that queues 10 jobs, each with its own
input, output, and error files:

.. code-block:: condor-submit

    executable     = analyze.sh
    arguments      = $(Process)
    input          = in.$(Process)
    output         = out.$(Process)
    error          = err.$(Process)
    log            = analyze.log

    request_cpus   = 1
    request_memory = 1GB
    request_disk   = 1GB

    queue 10

Read the submit commands from standard input:

.. code-block:: console

    $ cat job.sub | condor_submit -

Print only the submitted job ids (e.g. ``42.0 - 42.9``), which is easy to
parse in scripts:

.. code-block:: console

    $ condor_submit -terse job.sub

Queue 100 jobs from a submit description file that has no **queue** statement:

.. code-block:: console

    $ condor_submit job.sub -queue 100

Queue one job per ``.dat`` file in the current directory, with the file name
available as ``$(infile)``:

.. code-block:: console

    $ condor_submit job.sub -queue infile matching *.dat

Queue one job per line of ``inputs.txt``:

.. code-block:: console

    $ condor_submit job.sub -queue infile from inputs.txt

Queue one job for each item of a list:

.. code-block:: console

    $ condor_submit job.sub -queue name in alpha, beta, gamma

Queue one job per row of a table of item data:

.. code-block:: console

    $ condor_submit job.sub -table params.tbl

Override submit commands from the command line without editing the file:

.. code-block:: console

    $ condor_submit request_memory=4GB request_cpus=2 job.sub

Add a custom attribute to every job ClassAd. String values must be quoted
for both the shell and ClassAds:

.. code-block:: console

    $ condor_submit job.sub My.Project='"Genomics"'

Add commands to the end of the submit description file. Each command is
quoted because it contains spaces:

.. code-block:: console

    $ condor_submit -append "log = out.log" -append "error = error.log" job.sub

Group the jobs under a batch name for display by :tool:`condor_q`:

.. code-block:: console

    $ condor_submit -batch-name nightly-run job.sub

Refuse to submit anything if a submit description file (that is not a late
materialization factory) would queue more than 1000 jobs:

.. code-block:: console

    $ condor_submit -maxjobs 1000 job.sub

Submit the jobs as a late materialization factory, so the Access Point
creates jobs gradually rather than all at once:

.. code-block:: console

    $ condor_submit -factory job.sub

Submit to a specific *condor_schedd* in another pool:

.. code-block:: console

    $ condor_submit -name ap2.example.com -pool cm.example.com job.sub

Submit to a remote *condor_schedd*, spooling the input files, then retrieve
the output once the jobs complete:

.. code-block:: console

    $ condor_submit -remote ap2.example.com job.sub
    $ condor_transfer_data -name ap2.example.com 42

Show the complete job ClassAds that would be created, without submitting
anything:

.. code-block:: console

    $ condor_submit -dry-run:full - job.sub

Write the job ClassAds to a file instead of submitting them:

.. code-block:: console

    $ condor_submit -dump jobs.ads job.sub

Start an interactive shell on an Execution Point:

.. code-block:: console

    $ condor_submit -interactive

Start an interactive shell on an Execution Point that matches the
requirements and resource requests in ``job.sub``:

.. code-block:: console

    $ condor_submit -interactive job.sub

Show the submit capabilities of the local *condor_schedd*:

.. code-block:: console

    $ condor_submit -capabilities

List every submit command and the job attribute it sets:

.. code-block:: console

    $ condor_submit -help commands,attributes

Turn off the warnings about unused submit variables and print debugging
messages for this submission:

.. code-block:: console

    $ condor_submit -unused -debug job.sub

See Also
--------

:docman:`htcondor-jdl`, :docman:`condor_q`, :docman:`condor_rm`

Availability
------------

Linux, MacOS, Windows
