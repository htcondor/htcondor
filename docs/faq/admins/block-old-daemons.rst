Recipe: How to keep daemons older than some version out of the pool
===================================================================

Sometimes, administrators want to prohibit old daemons from joining the pool.
For example, an old version may have a known security problem or a bug, or a
new feature may require that every Execution Point (EP) and Access Point (AP)
run at least some version.

Every HTCondor daemon sends its ClassAd to the *condor_collector*, and every
daemon ad contains a :ad-attr:`CondorVersion[type=machine]` attribute. The
*condor_collector* can test each incoming ad against the
:macro:`COLLECTOR_REQUIREMENTS` expression, and drop any ad where the
expression is not ``True``.  When the *condor_collector* drops the ads of an
old daemon, the rest of the pool can't see that daemon.  The
*condor_negotiator* never matches jobs to the slots of an old *condor_startd*,
and it never negotiates on behalf of an old *condor_schedd*.  Tools like
:tool:`condor_status` don't show the old daemons either.

Writing the expression
----------------------

The value of :ad-attr:`CondorVersion[type=machine]` is a string that looks like

.. code-block:: text

    $CondorVersion: 25.0.1 2025-08-14 BuildID: 123456 PackageID: 25.0.1-1 $

The version number is the second word, which the
:classad-function:`split()` function can pull out. The
:classad-function:`versionGE()` function then compares it to the
minimum version.  Version comparison is not plain string comparison:
it compares each run of digits as a number, so ``25.10.0`` is newer than
``25.9.0``.

Put the following in the configuration of the *condor_collector* (on
the Central Manager, and on every *condor_collector* if the pool has
more than one):

.. code-block:: condor-config

    # Drop ads from any daemon older than this version
    MIN_CONDOR_VERSION = 25.0.0
    COLLECTOR_REQUIREMENTS = TARGET.CondorVersion is undefined || \
        versionGE(split(TARGET.CondorVersion)[1], "$(MIN_CONDOR_VERSION)")

:macro:`COLLECTOR_REQUIREMENTS` refers to the incoming ad as ``TARGET``.

The ``TARGET.CondorVersion is undefined`` clause is needed because some
ads don't have a :ad-attr:`CondorVersion[type=machine]` attribute.  In particular,
the Accounting ads that the *condor_negotiator* sends have none.
Without this clause, the *condor_collector* would drop those ads too.

Then reconfigure the *condor_collector*:

.. code-block:: console

    $ condor_reconfig -collector

If :macro:`COLLECTOR_REQUIREMENTS` is already set, combine the two
expressions with ``&&`` rather than replacing the old one.

Limiting the filter to some daemons
-----------------------------------

:macro:`COLLECTOR_REQUIREMENTS` applies to every ad sent to the
*condor_collector*, including the ads of the *condor_collector* itself.
To filter only some kinds of daemons, also test the :ad-attr:`MyType`
attribute of the ad.  For example, to drop only the ads of old
*condor_startd* daemons and their slots:

.. code-block:: condor-config

    MIN_STARTD_VERSION = 25.0.0
    COLLECTOR_REQUIREMENTS = (TARGET.MyType != "Machine" && TARGET.MyType != "StartD") || \
        TARGET.CondorVersion is undefined || \
        versionGE(split(TARGET.CondorVersion)[1], "$(MIN_STARTD_VERSION)")

Things to know
--------------

- Upgrade the *condor_collector* before setting the minimum version
  to its own version or later.  Otherwise, the *condor_collector* drops
  its own ad.
- The *condor_collector* doesn't tell a daemon that it dropped its ad,
  and by default doesn't log it either.  To see which ads are dropped,
  add ``D_MACHINE`` to :macro:`COLLECTOR_DEBUG`.  The *condor_collector*
  then writes a line like this to its log for each dropped ad:

  .. code-block:: text

      COLLECTOR_REQUIREMENTS VIOLATION: requirements do not match ad from <192.168.1.10:9618>.

- Ads that the *condor_collector* stored before the change aren't
  removed right away.  Since the old daemons' updates are now dropped,
  their ads expire once they go stale, after
  :macro:`CLASSAD_LIFETIME` seconds at the most.
- This is a policy filter, not a security mechanism.  A daemon chooses
  what to put in its ad, so a modified daemon could lie about its
  version.  Use HTCondor's authentication and authorization settings
  to control who can join the pool.
- The filter stops new matches, not existing claims.  Jobs that are
  already running on an old *condor_startd* keep running, and a
  *condor_schedd* may reuse a claim it already holds to run more jobs
  until that claim ends.
