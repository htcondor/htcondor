from typing import (
    Union,
    Callable,
    Any,
    Iterator,
    List,
    Optional,
)

import re

# We'll be able to just use `|` when our minimum Python version becomes 3.10.
from typing import Union

from ._common_imports import (
    classad,
    Collector,
    DaemonType,
)

from ._job_action import JobAction
from ._transaction_flag import TransactionFlag
from ._submit import Submit
from ._submit_result import SubmitResult
# So that the typehints match version 1.
from ._query_opt import QueryOpt as QueryOpts

from ._history_helper import (
    _history_internal,
    HistorySrc,
    CMD_SCHEDD_HISTORY
)

from .htcondor2_impl import (
    _schedd_query,
    _schedd_userrec_query,
    _schedd_act_on_job_ids,
    _schedd_act_on_job_constraint,
    _schedd_act_on_userrec_list,
    _schedd_act_on_userrec_constraint,
    _schedd_edit_job_ids,
    _schedd_edit_job_constraint,
    _schedd_reschedule,
    _schedd_request_controller_token,
    _schedd_register_controlled_ep,
    _schedd_get_controlled_eps,
    _schedd_export_job_ids,
    _schedd_export_job_constraint,
    _schedd_import_exported_job_results,
    _schedd_unexport_job_ids,
    _schedd_unexport_job_constraint,
    _schedd_submit,
    _schedd_retrieve_job_constraint,
    _schedd_retrieve_job_ids,
    _schedd_spool,
    _schedd_refresh_gsi_proxy,
    _schedd_get_dag_contact_info,
    _schedd_get_claims,
    _schedd_create_ocu,
    _schedd_remove_ocu,
    _schedd_query_ocu,
)


DefaultItemData = object()


def job_spec_hack(
    addr : str,
    job_spec : Union[List[str], str, classad.ExprTree],
    f_job_ids : callable,
    f_constraint : callable,
    args : list,
):
    if isinstance(job_spec, list):
        if not all([isinstance(i, str) for i in job_spec]):
            raise TypeError("All elements of the job_spec list must be strings.")
        if all([re.fullmatch(r'\d+\.\d+', i) for i in job_spec]):
            job_spec_string = ", ".join(job_spec)
            return f_job_ids(addr, job_spec_string, *args)

        constraints = []
        for i in job_spec:
            if re.fullmatch(r'\d+', i):
                constraints.append(f"(ClusterID == {i})")
            elif re.fullmatch(r'\d+\.\d+', i):
                (clusterID, procID) = i.split('.')
                constraints.append(f"(ClusterID == {clusterID} && ProcID == {procID})")
            else:
                raise ValueError("All elements of the job_spec list must be strings of the form clusterID[.procID]")
        job_spec_string = " || ".join(constraints)
        return f_constraint(addr, job_spec_string, *args)
    elif isinstance(job_spec, int):
        job_spec_string = f'ClusterID == {job_spec}'
        return f_constraint(addr, job_spec_string, *args)
    elif isinstance(job_spec, classad.ExprTree):
        job_spec_string = str(job_spec)
        return f_constraint(addr, job_spec_string, *args)
    elif isinstance(job_spec, str):
        if re.fullmatch(r'\d+\.\d+', job_spec):
            return f_job_ids(addr, job_spec, *args)
        if re.fullmatch(r'\d+', job_spec):
            job_spec_string = f'ClusterID == {job_spec}'
            return f_constraint(addr, job_spec_string, *args)
        try:
            job_spec_expr = classad.ExprTree(job_spec)
        except classad.ClassAdException:
            raise ValueError("The job_spec string must be a clusterID[.procID] or the string form of an ExprTree.");
        return f_constraint(addr, job_spec, *args);
    else:
        raise TypeError("The job_spec must be list of strings, a string, an int, or an ExprTree." );


# helper method that routes various types of userrec_spec
# to the correct userrec act function
def userrec_act_dispatcher(
    addr : str,
    userrec_spec : Union[List[str], str, classad.ExprTree, List[classad.ClassAd] ],
    f_name_list : callable,
    f_constraint : callable,
    args : list,
):
    if isinstance(userrec_spec, list):
        if all([isinstance(i, str) for i in userrec_spec]):
            return f_name_list(addr, userrec_spec, *args)
        elif all([isinstance(i, classad.ClassAd) for i in userrec_spec]):
            return f_name_list(addr, userrec_spec, args[0] + 0x20000, args[1])
        else:
            raise TypeError("All elements of the userrec list must be strings or classads");
    elif isinstance(userrec_spec, classad.ExprTree):
        job_spec_string = str(userrec_spec)
        return f_constraint(addr, job_spec_string, *args)
    elif isinstance(userrec_spec, str):
        return f_name_list(addr, [userrec_spec], *args);
    else:
        raise TypeError("The userrec_spec must be list of strings, a list of ClassAd, a string, or an ExprTree." );


class Schedd():
    '''
    Client object for a *condor_schedd*.
    '''

    def __init__(self, location : Optional[classad.ClassAd] = None):
        '''
        :param location:  A :class:`classad2.ClassAd` specifying a remote
            *condor_schedd* daemon, as returned by :meth:`Collector.locate`.
            If `None`, the client will connect to the local *condor_schedd*.
        '''
        if location is None:
            c = Collector()
            location = c.locate(DaemonType.Schedd)

        if not isinstance(location, classad.ClassAd):
            raise TypeError("location must be a ClassAd")

        self._addr = location['MyAddress']
        # Used to verify the schedd supports newer history filters
        self._version = location['CondorVersion']


    def query(self,
        constraint : Union[str, classad.ExprTree] = 'True',
        projection : List[str] = [],
        callback : Callable[[classad.ClassAd], Any] = None,
        limit : int = -1,
        opts : QueryOpts = QueryOpts.Default
    ) -> List[classad.ClassAd]:
        '''
        Query the *condor_schedd* daemon for job ads.

        :param constraint:  A query constraint.  Only jobs matching this
            constraint will be returned.  The default will return all jobs.
        :param projection:  A list of job attributes.  These attributes will
            be returned for each job in the list.  (Others may be as well.)
            The default (an empty list) returns all attributes.
        :param callback:  A filtering function.  It will be invoked for
            each job ad which matches the constraint.  The value returned
            by *callback* will replace the corresponding job ad in the
            list returned by this method unless that value is `None`, which
            will instead be omitted.
        :param limit:  The maximum number of ads to return.  The default
            (``-1``) is to return all ads.
        :param opts:  Special query options; see the enumeration for details.
        '''
        results = _schedd_query(self._addr, str(constraint), projection, int(limit), int(opts))
        if callback is None:
            return results

        # We could pass `None` as the first argument to filter() if we
        # were sure that nothing coming back from callback() was false-ish.
        #
        # The parentheses make the second argument a generator, which is
        # probably a little more efficient than a list comprehension even
        # though we immediately turn it back into a list.
        return list(
            filter(
                lambda r: r is not None,
                (callback(result) for result in results)
            )
        )


    def queryUserAds(self,
        constraint : Union[str, classad.ExprTree] = "",
        projection : List[str] = [],
        callback : Callable[[classad.ClassAd], Any] = None,
        limit : int = -1,
    ) -> List[classad.ClassAd]:
        '''
        Query the *condor_schedd* daemon for user ads.

        :param constraint:  A query constraint.  Only user ads matching this
            constraint will be returned.  The default will return all user ads
        :param projection:  A list of classad attributes.  These attributes will
            be returned for each ad in the list.  (Others may be as well.)
            The default (an empty list) returns all attributes.
        :param callback:  A filtering function.  It will be invoked for
            each user ad which matches the constraint.  The value returned
            by *callback* will replace the corresponding user ad in the
            list returned by this method unless that value is `None`, which
            will instead be omitted.
        :param limit:  The maximum number of user ads to return.  The default
            (``-1``) is to return all ads.
        '''
        results = _schedd_userrec_query(self._addr, str(constraint), projection, int(limit), 0)
        if callback is None:
            return results

        # We could pass `None` as the first argument to filter() if we
        # were sure that nothing coming back from callback() was false-ish.
        #
        # The parentheses make the second argument a generator, which is
        # probably a little more efficient than a list comprehension even
        # though we immediately turn it back into a list.
        return list(
            filter(
                lambda r: r is not None,
                (callback(result) for result in results)
            )
        )


    def queryProjectAds(self,
        constraint : Union[str, classad.ExprTree] = "",
        projection : List[str] = [],
        callback : Callable[[classad.ClassAd], Any] = None,
        limit : int = -1,
    ) -> List[classad.ClassAd]:
        '''
        Query the *condor_schedd* daemon for project ads.

        :param constraint:  A query constraint.  Only project ads matching this
            constraint will be returned.  The default will return all project ads
        :param projection:  A list of classad attributes.  These attributes will
            be returned for each ad in the list.  (Others may be as well.)
            The default (an empty list) returns all attributes.
        :param callback:  A filtering function.  It will be invoked for
            each project ad which matches the constraint.  The value returned
            by *callback* will replace the corresponding project ad in the
            list returned by this method unless that value is `None`, which
            will instead be omitted.
        :param limit:  The maximum number of project ads to return.  The default
            (``-1``) is to return all ads.
        '''
        project_flag = 1 # 0=default/user, 1=project
        results = _schedd_userrec_query(self._addr, str(constraint), projection, int(limit), project_flag)
        if callback is None:
            return results

        # We could pass `None` as the first argument to filter() if we
        # were sure that nothing coming back from callback() was false-ish.
        #
        # The parentheses make the second argument a generator, which is
        # probably a little more efficient than a list comprehension even
        # though we immediately turn it back into a list.
        return list(
            filter(
                lambda r: r is not None,
                (callback(result) for result in results)
            )
        )


    def act(self,
        action : JobAction,
        job_spec : Union[List[str], str, classad.ExprTree, int],
        reason : str = None,
    ) -> classad.ClassAd:
        """
        Change the status of job(s) in the *condor_schedd* daemon.

        :param action:  The action to perform.
        :param job_spec: Which job(s) to act on.  A :class:`str`
             of the form ``clusterID[.procID]``, a :class:`list` of such
             strings, a :class:`classad2.ExprTree` constraint, the
             the string form of such a constraint, or the :class:`int` cluster ID.
        :param reason:  A free-form justification.  Defaults to
            "Python-initiated action".
        :return:  A ClassAd describing the number of jobs changed.  This
                  ClassAd is currently undocumented.
        """
        if not isinstance(action, JobAction):
            raise TypeError("action must be a JobAction")

        reason_code = None
        reason_string = None

        if reason is None:
            reason_string = "Python-initiated action"
        elif isinstance(reason, tuple):
            (reason_string, reason_code) = reason

        result = job_spec_hack(self._addr, job_spec,
            _schedd_act_on_job_ids, _schedd_act_on_job_constraint,
            (int(action), reason_string, str(reason_code))
        )

        if result is None:
            return None

        # Why did we do this in version 1?
        pyResult = classad.ClassAd()
        pyResult["TotalError"] = result["result_total_0"]
        pyResult["TotalSuccess"] = result["result_total_1"]
        pyResult["TotalNotFound"] = result["result_total_2"]
        pyResult["TotalBadStatus"] = result["result_total_3"]
        pyResult["TotalAlreadyDone"] = result["result_total_4"]
        pyResult["TotalPermissionDenied"] = result["result_total_5"]
        pyResult["TotalJobAds"] = result["TotalJobAds"]
        pyResult["TotalChangedAds"] = result["ActionResult"]

        return pyResult


    def addUserRec(self,
        user_spec : Union[List[str], str, List[classad.ClassAd] ],
    ) -> classad.ClassAd:
        """
        Add User record(s) to the *condor_schedd* daemon if a User
        record with the given name does not already exist.

        :param user_spec: Which user(s) to add.  A :class:`str`
             of the username, a :class:`list` of such
             strings, or a list of the initial User records in :class:`classad2.ClassAd` form.
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        result = userrec_act_dispatcher(self._addr, user_spec,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (0x10000 + 541, None)
        )
        return result;


    def enableUserRec(self,
        user_spec : Union[List[str], str, classad.ExprTree],
    ) -> classad.ClassAd:
        """
        Enable User record(s) to the *condor_schedd* daemon.

        :param user_spec: Which user(s) to enable.  A :class:`str`
             of the username, a :class:`list` of such
             strings, or a :class:`classad2.ExprTree` constraint.
             When a constraint is used, only User records that
             match the constraint will be enabled.
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        result = userrec_act_dispatcher(self._addr, user_spec,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (541, None)
        )
        return result;


    def disableUserRec(self,
        user_spec : Union[List[str], str, classad.ExprTree],
        reason : str = None
    ) -> classad.ClassAd:
        """
        Disable User record(s) in the *condor_schedd* daemon.

        :param user_spec: Which user(s) to disable.  A :class:`str`
             of the username, a :class:`list` of such
             strings, or a :class:`classad2.ExprTree` constraint.
             When a constraint is used, only User records that match
             the constraint will be disabled.
        :param reason: A free-form justification.  Defaults to
            "Python-initiated action".
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        if reason is None:
            reason = "Python-initiated action"

        result = userrec_act_dispatcher(self._addr, user_spec,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (542, reason)
        )
        return result;


    def removeUserRec(self,
        user_spec : Union[List[str], str, classad.ExprTree],
        reason : str = None
    ) -> classad.ClassAd:
        """
        Remove User record(s) in the *condor_schedd* daemon.

        :param user_spec: Which user(s) to remove.  A :class:`str`
             of the username, a :class:`list` of such
             strings, or a :class:`classad2.ExprTree` constraint.
             When a constraint is used, only User records that match
             the constraint will be removed.
        :param reason: A free-form justification that is used when
             the record cannot be removed.  Defaults to "Python-initiated action".
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        if reason is None:
            reason = "Python-initiated action"

        result = userrec_act_dispatcher(self._addr, user_spec,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (549, reason)
        )
        return result;

    def updateUserRec(self,
        user_attributes : List[classad.ClassAd],
    ) -> classad.ClassAd:
        """
        Edit/Update User record(s) in the *condor_schedd* daemon

        :param user_attributes: Which attributes to update. A list of the new User record
             attribute values in :class:`classad2.ClassAd` form. Each ad must have a User or
             Requirements attribute to indentify which User records to update.
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        result = userrec_act_dispatcher(self._addr, user_attributes,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (543, None)
        )
        return result;


    def addProjectRec(self,
        project_spec : Union[List[str], str, List[classad.ClassAd] ],
    ) -> classad.ClassAd:
        """
        Add Project record(s) to the *condor_schedd* daemon.

        :param project_spec: Which projects(s) to add.  A :class:`str`
             of the project name, a :class:`list` of such
             strings, or a list of the initial Project records in :class:`classad2.ClassAd` form.
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        result = userrec_act_dispatcher(self._addr, project_spec,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (0x10000 + 0x80000 + 541, None)
        )
        return result;


    def removeProjectRec(self,
        user_spec : Union[List[str], str, classad.ExprTree],
        reason : str = None
    ) -> classad.ClassAd:
        """
        Remove Project record(s) in the *condor_schedd* daemon.

        :param Project_spec: Which projects(s) to remove.  A :class:`str`
             of the project name, a :class:`list` of such
             strings, or a :class:`classad2.ExprTree` constraint.
             When a constraint is used, only User records that match
             the constraint will be removed.
        :param reason: A free-form justification that is used when
             the record cannot be removed.  Defaults to "Python-initiated action".
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        if reason is None:
            reason = "Python-initiated action"

        result = userrec_act_dispatcher(self._addr, user_spec,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (0x80000 + 549, reason)
        )
        return result;


    def updateProjectRec(self,
        project_attributes : List[classad.ClassAd],
    ) -> classad.ClassAd:
        """
        Edit/Update Project record(s) in the *condor_schedd* daemon

        :param project_attributes: Which attributes to update. A list of the new Project record
             attribute values in :class:`classad2.ClassAd` form. Each ad must have a Name or
             Requirements attribute to indentify which Project records to update.
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        result = userrec_act_dispatcher(self._addr, project_attributes,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (0x80000 + 543, None)
        )
        return result;

    def enableProjectRec(self,
        project_spec : Union[List[str], str, classad.ExprTree],
    ) -> classad.ClassAd:
        """
        Enable Project record(s) to the *condor_schedd* daemon.

        :param user_spec: Which project(s) to enable.  A :class:`str`
             of the project name, a :class:`list` of such
             strings, or a :class:`classad2.ExprTree` constraint.
             When a constraint is used, only Project records that
             match the constraint will be enabled.
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        result = userrec_act_dispatcher(self._addr, project_spec,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (0x80000 + 541, None)
        )
        return result;


    def disableProjectRec(self,
        project_spec : Union[List[str], str, classad.ExprTree],
        reason : str = None
    ) -> classad.ClassAd:
        """
        Disable Project record(s) in the *condor_schedd* daemon.

        :param user_spec: Which user(s) to disable.  A :class:`str`
             of the username, a :class:`list` of such
             strings, or a :class:`classad2.ExprTree` constraint.
             When a constraint is used, only Project records that match
             the constraint will be disabled.
        :param reason: A free-form justification.  Defaults to
            "Python-initiated action".
        :return:  A ClassAd describing the changes made.  This
                  ClassAd is currently undocumented.
        """

        if reason is None:
            reason = "Python-initiated action"

        result = userrec_act_dispatcher(self._addr, project_spec,
            _schedd_act_on_userrec_list, _schedd_act_on_userrec_constraint,
            (0x80000 + 542, reason)
        )
        return result;


    # In version 1, edit(ClassAd) and edit_multiple() weren't documented,
    # so they're not implemented in version 2.
    def edit(self,
        job_spec : Union[List[str], str, classad.ExprTree, int],
        attr : str,
        value : Union[str, classad.ExprTree],
        flags : TransactionFlag = TransactionFlag.Default,
    ) -> int:
        """
        Change the value of an attribute in zero or more jobs.

        :param job_spec: Which job(s) to act on.  A :class:`str`
             of the form ``clusterID[.procID]``, a :class:`list` of such
             strings, a :class:`classad2.ExprTree` constraint, the
             the string form of such a constraint, or the :class:`int` cluster ID.
        :param attr:  Which attribute to change.
        :param value:  The new value for the attribute.
        :param flags:  Optional flags specifying alternate transaction behavior.
        :return:  The number of jobs that were edited.
        """
        if not isinstance(flags, TransactionFlag):
            raise TypeError("flags must be a TransactionFlag")

        if isinstance(value, classad.ExprTree):
            str_value = repr(value)
        else:
            str_value = str(value)

        # We pass the list into C++ so that we don't have to (re)connect to
        # the schedd for each job ID.  We don't want to avoid that with a
        # handle_t stored in `self` because that would imply leaving a socket
        # open to the schedd while Python code has control, which we think
        # is a really bad idea.

        match_count = job_spec_hack(self._addr, job_spec,
            _schedd_edit_job_ids, _schedd_edit_job_constraint,
            (attr, str_value, flags),
        )

        # In version 1, this was an undocumented and mostly pointless object.
        return match_count


    # In version 1, history() returned a HistoryIterator which kept a
    # socket around to read results from; this was OK, because the socket
    # usually required no, and at most minimal, attention from the schedd
    # before being handed entirely off to the history helper process.
    #
    # This can certainly be done in version 2, but I'd like to see where
    # else we'd like to keep a socket open before implementing anything.
    #
    # `match` should be `limit` for consistency with `query()`.
    def history(self,
        constraint : Optional[Union[str, classad.ExprTree]] = None,
        projection : List[str] = [],
        match : int = -1,
        since : Union[int, str, classad.ExprTree] = None,
        users : Optional[Union[str, List[str]]] = None,
        jobs : Optional[Union[str, int, List[Union[str, int]]]] = None,
        batchnames : Optional[Union[str, List[str]]] = None,
        batchids : Optional[Union[str, int, List[Union[str, int]]]] = None,
        dagids : Optional[Union[int, str, List[Union[int, str]]]] = None,
        use_librarian : bool = True,
    ) -> List[classad.ClassAd]:
        """
        Query this schedd's job history.

        :param constraint:  A query constraint.  Only jobs matching this
            constraint will be returned.  :py:obj:`None` will match all jobs.
        :param projection:  A list of job attributes.  These attributes will
            be returned for each job in the list.  (Others may be as well.)
            The default (an empty list) returns all attributes.
        :param match:  The maximum number of ads to return.  The default
            (``-1``) is to return all ads.
        :param since:  A cluster ID, job ID, or expression.  If a cluster ID
            (passed as an integer) or job ID (passed as a string in the format
            ``{clusterID}.{procID}``), only jobs recorded in the history
            file after (and not including) the matching ID will be
            returned.  If an expression (including strings that aren't
            job IDs), jobs will be returned, most-recently-recorded first,
            until the expression becomes true; the job making the expression
            become true will not be returned.  Thus, ``1038`` and
            ``"clusterID == 1038"`` return the same set of jobs.

            If :py:obj:`None`, return all (matching) jobs.
        :param users:  A username, or list of usernames.  Return jobs whose
            :ad-attr:`Owner` matches one of the given names (case-insensitive).
        :param jobs:  A cluster ID or job ID, or a list of them.  A cluster ID
            is an integer or a string of digits (``1038`` or ``"1038"``)
            and matches every job in that cluster; a job ID is a string in
            the format ``{clusterID}.{procID}`` (``"1038.2"``).
        :param batchnames:  A batch name, or list of batch names.  Return jobs
            whose :ad-attr:`JobBatchName` matches one of the given names
            exactly (case-sensitive).
        :param batchids:  A batch ID, or list of batch IDs, as integers or
            strings.  Return jobs whose :ad-attr:`JobBatchId` matches one of the
            given IDs exactly (case-sensitive).  DAGMan sets the batch ID
            of every job in a workflow, including jobs of nested sub-DAGs,
            to the :ad-attr:`ClusterId` of the root DAGMan job.
        :param dagids:  A DAGMan job's :ad-attr:`ClusterId`, or list of them,
            as integers or strings of digits.
            Return jobs whose :ad-attr:`DAGManJobId` matches one of the given
            IDs, i.e. the node jobs submitted directly by that DAGMan job
            (not the jobs of its nested sub-DAGs).
        :param use_librarian:  If :py:obj:`False`, do not use the librarian
            index (:macro:`USING_LIBRARIAN`) to answer this query; read the
            history file(s) instead.  This finds jobs that completed
            after the librarian's last update, but may be much slower.

        :return: List of ClassAds.
        :raises HTCondorException:  If a problem occurs querying the
            *condor_schedd*'s history.
        :raises TypeError:  If an argument is of the wrong type.
        :raises ValueError:  If an argument has an invalid value.

        .. note::

            A job is returned if it matches any of the ``users``, ``jobs``,
            ``batchnames``, ``batchids``, or ``dagids`` values and also
            matches ``constraint``.  With the librarian (:macro:`USING_LIBRARIAN`),
            these filters are much faster than an equivalent ``constraint``.
            For a *condor_schedd* older than version 26.3.0, the filters are
            sent as the equivalent ``constraint`` instead.
        """
        return _history_internal(
            addr=self._addr,
            cmd=CMD_SCHEDD_HISTORY,
            src=HistorySrc.ScheddJob,
            constraint=constraint,
            projection=projection,
            match=match,
            since=since,
            remote_version=self._version,
            users=users,
            jobs=jobs,
            batchnames=batchnames,
            batchids=batchids,
            dagids=dagids,
            use_librarian=use_librarian,
        )


    def jobEpochHistory(self,
        constraint : Optional[Union[str, classad.ExprTree]] = None,
        projection : List[str] = [],
        match : int = -1,
        since : Union[int, str, classad.ExprTree] = None,
        users : Optional[Union[str, List[str]]] = None,
        jobs : Optional[Union[str, int, List[Union[str, int]]]] = None,
        batchnames : Optional[Union[str, List[str]]] = None,
        batchids : Optional[Union[str, int, List[Union[str, int]]]] = None,
        dagids : Optional[Union[int, str, List[Union[int, str]]]] = None,
        **kwargs
    ) -> List[classad.ClassAd]:
        """
        Query this schedd's
        `job epoch <https://htcondor.readthedocs.io/en/latest/admin-manual/configuration-macros.html#JOB_EPOCH_HISTORY>`_
        history.

        :param constraint:  A query constraint.  Only jobs matching this
            constraint will be returned.  :py:obj:`None` will match all jobs.
        :param projection:  A list of job attributes.  These attributes will
            be returned for each job in the list.  (Others may be as well.)
            The default (an empty list) returns all attributes.
        :param match:  The maximum number of ads to return.  The default
            (``-1``) is to return all ads.
        :param since:  A cluster ID, job ID, or expression.  If a cluster ID
            (passed as an integer) or job ID (passed as a string in the format
            ``{clusterID}.{procID}``), only jobs recorded in the history
            file after (and not including) the matching ID will be
            returned.  If an expression (including strings that aren't
            job IDs), jobs will be returned, most-recently-recorded first,
            until the expression becomes true; the job making the expression
            become true will not be returned.  Thus, ``1038`` and
            ``"clusterID == 1038"`` return the same set of jobs.

            If :py:obj:`None`, return all (matching) jobs.
        :param users:  A username, or list of usernames.  Return jobs whose
            :ad-attr:`Owner` matches one of the given names (case-insensitive).
        :param jobs:  A cluster ID or job ID, or a list of them.  A cluster ID
            is an integer or a string of digits (``1038`` or ``"1038"``)
            and matches every job in that cluster; a job ID is a string in
            the format ``{clusterID}.{procID}`` (``"1038.2"``).
        :param batchnames:  A batch name, or list of batch names.  Return jobs
            whose :ad-attr:`JobBatchName` matches one of the given names
            exactly (case-sensitive).
        :param batchids:  A batch ID, or list of batch IDs, as integers or
            strings.  Return jobs whose :ad-attr:`JobBatchId` matches one of the
            given IDs exactly (case-sensitive).  DAGMan sets the batch ID
            of every job in a workflow, including jobs of nested sub-DAGs,
            to the :ad-attr:`ClusterId` of the root DAGMan job.
        :param dagids:  A DAGMan job's :ad-attr:`ClusterId`, or list of them,
            as integers or strings of digits.
            Return jobs whose :ad-attr:`DAGManJobId` matches one of the given
            IDs, i.e. the node jobs submitted directly by that DAGMan job
            (not the jobs of its nested sub-DAGs).
        :return: List of ClassAds.
        :raises HTCondorException:  If a problem occurs querying the
            *condor_schedd*'s history.
        :raises TypeError:  If an argument is of the wrong type.
        :raises ValueError:  If an argument has an invalid value.

        .. note::

            A job is returned if it matches any of the ``users``, ``jobs``,
            ``batchnames``, ``batchids``, or ``dagids`` values and also
            matches ``constraint``.  For a *condor_schedd* older than version
            26.3.0, the filters are sent as the equivalent ``constraint``.
        """
        return _history_internal(
            addr=self._addr,
            cmd=CMD_SCHEDD_HISTORY,
            src=HistorySrc.JobEpoch,
            constraint=constraint,
            projection=projection,
            match=match,
            since=since,
            ad_type=kwargs.get("ad_type", ""),
            remote_version=self._version,
            users=users,
            jobs=jobs,
            batchnames=batchnames,
            batchids=batchids,
            dagids=dagids,
        )


    def daemonHistory(self,
        constraint : Optional[Union[str, classad.ExprTree]] = None,
        projection : List[str] = [],
        match : int = -1,
        since : Optional[classad.ExprTree] = None,
    ) -> List[classad.ClassAd]:
        """
        Query this schedd's historical records from its local
        `daemon <https://htcondor.readthedocs.io/en/latest/admin-manual/configuration-macros.html#SCHEDD_DAEMON_HISTORY>`_
        history file.

        :param constraint:  A query constraint.  Only ClassAds matching this
            constraint will be returned.  :py:obj:`None` will match all ads.
        :param projection:  A list of ClassAd attributes.  These attributes will
            be returned for each ad in the list.  (Others may be as well.)
            The default (an empty list) returns all attributes.
        :param match:  The maximum number of ads to return.  The default
            (``-1``) is to return all ads.
        :param since:  A ClassAd expression representing when the query should
            stop scanning historical ClassAd records. The query stops when the
            expression evaluates to true.

            If :py:obj:`None`, return all (matching) ClassAds.
        :return: List of ClassAds.
        """
        if since is not None and not isinstance(since, classad.ExprTree):
            raise TypeError("since must be an ExprTree")

        return _history_internal(
            addr=self._addr,
            cmd=CMD_SCHEDD_HISTORY,
            src=HistorySrc.Daemon,
            constraint=constraint,
            projection=projection,
            match=match,
            since=since,
            ad_type="SCHEDD"
        )


    def submit(self,
        description : Submit,
        #
        # The version 1 documentation claims this is "the number of jobs
        # to submit to the cluster."  That is true only if we don't do
        # submit with itemdata, which we want to do from here if the
        # submit object has any.  If we do submit with itemdata, `count`
        # is the number of jobs per itemdatum, e.g. `QUEUE 5 FROM *.dat`
        # submit five jobs per `.dat` file.
        #
        # If `itemdata` is `None` and `count` is 0, the count should
        # come from the QUEUE statement.  In version 1, a `count` of 0
        # always functions as if `count` were 1, so we can safely change
        # the default to 0.  That allows
        #
        # In any case, `None` should not raise an exception.
        #
        count : int = 0,
        spool : bool = False,
        # This was undocumented in version 1, but it became necessary when
        # we removed Submit.queue_with_itemdata().
        itemdata : Optional[ Union[ Iterator[str], Iterator[dict] ] ] = DefaultItemData,
        queue : str = None,
    ) -> SubmitResult:
        '''
        Submit one or more jobs.

        .. note::
            This function presently uses :mod:`warnings` to pass along
            the warnings generated about the submit.  Python by default
            suppresses the second and subsequent reports of a warning
            for the same line of code.

        :param description:  The job(s) to submit.
        :param count:  Every valid queue statement in the submit language
            has an associated count, which is implicitly 1, but may be
            set explicitly, e.g., ``queue 3 dat_file matching *.dat`` has
            a count of 3.  If specified, this parameter overrides the count
            in ``description``.
        :param spool:  If :py:obj:`True`, submit the job(s) on hold and in
            such a way that its input files can later be uploaded to this
            schedd's `SPOOL <https://htcondor.readthedocs.io/en/latest/admin-manual/configuration-macros.html#SPOOL>`_ directory, using :meth:`spool`.
        :param itemdata:  If your submit description includes a queue statement
            which requires item data, you may supply (or override) that item
            data with this parameter.  If you provide an iterator over strings,
            each string will be parsed as its own item data line.  If you
            provide an iterator over dictionaries, the dictionary's key-value
            pairs will become submit variable name-value pairs; only the first
            dictionary's keys will be used.  In either case, leading and
            trailing whitespace will be trimmed for each individual item.
            Lines (and items) may not contain newlines (``\\n``) or the ASCII
            unit separator character (``\\x1F``).  Keys, if specified, must be
            valid submit-language variable names.
        :param queue:  Arguments to a queue statement to be used (instead
            of the one supplied in ``description``, if any).  Mutually
            exclusive with ``itemdata`` and/or ``count``.  (You may preface the
            the keyword's string value with "queue ", if you
            prefer.)
        '''
        if not isinstance(description, Submit):
            raise TypeError( "description must be an htcondor2.Submit object")

        submit_file = ''
        for key, value in description.items():
            submit_file = submit_file + f"{key} = {value}\n"
        submit_file = submit_file + "\n"

        q = queue is not None
        i = itemdata is not DefaultItemData
        c = count != 0
        if q and (i or c):
            raise ValueError("queue and count/itemdata are mutually exclusive")

        # Currently, the unit separator works for all itemdata serializations
        # except FROM TABLE, which is presently documented to accept
        # only commas.  However, duplicating the C++ parser is Python is
        # wrong, and FROM TABLE may allow the separator to be specified
        # in the future; see HTCONDOR-2868 for when this hack can go.
        separator = "\x1F"

        if itemdata is DefaultItemData:
            if queue is None:
                submit_file = submit_file + "queue " + description.getQArgs() + "\n"
                queue_args = description.getQArgs().casefold()
            else:
                queue_args = queue.casefold()

            first_from = queue_args.find("FROM".casefold())
            if first_from != -1:
                if first_from == 0 or queue_args[first_from - 1] == " ":
                    parts = queue_args[first_from:].partition("TABLE".casefold())
                    if parts[1] != "" and parts[0].endswith(" "):
                        separator = ","

            # If the original itemdata wasn't inline, there's not only no
            # need to repeat it, but it's technically syntactically invalid.
            if submit_file.strip().endswith("("):
                projection = None
                original_item_data = description.itemdata()
                if original_item_data is not None:
                    first = next(original_item_data)
                    projection = first.keys()
                    submit_file = _add_line_from_itemdata(submit_file, first, separator, projection)
                    for item in original_item_data:
                        submit_file = _add_line_from_itemdata(submit_file, item, separator, projection)
                    submit_file = submit_file + ")\n"

        elif itemdata is None:
            submit_file = submit_file + "queue\n"

        else:
            projection = None
            first = next(itemdata)
            if isinstance(first, str):
                submit_file = submit_file + "QUEUE item FROM "
            elif isinstance(first, dict):
                if any(not isinstance(x, str) for x in first.keys()):
                    raise TypeError("itemdata dictionaries must have string keys")
                projection = first.keys()
                submit_file = submit_file + f"QUEUE {','.join(projection)} FROM "
            else:
                raise TypeError("itemdata must be a list of strings or dictionaries")

            submit_file = submit_file + "(\n"
            submit_file = _add_line_from_itemdata(submit_file, first, separator, projection)
            for item in itemdata:
                submit_file = _add_line_from_itemdata(submit_file, item, separator, projection)
            submit_file = submit_file + ")\n"

        # This assumes that None is the default value for the queue parameter.
        real = Submit(submit_file, queue=queue)
        real.setSubmitMethod(
            description.getSubmitMethod(),
            allow_reserved_values=True,
        )

        return _schedd_submit(self._addr, real._handle, count, spool)


    # Let's not support submitMany() unless we have to, since it
    # requires a ClassAd like the one we're deprecating out of submit().


    def spool(self,
        result : SubmitResult
    ) -> None:
        """
        Upload the input files corresponding to a given :meth:`submit`
        for which the ``spool`` flag was set.
        """
        if result._spooledProcAds is None:
            raise ValueError("result must have come from submit() with spool set")

        _schedd_spool(self._addr, result._clusterad._handle, result._spooledProcAds._handle)


    def retrieve(self,
        job_spec : Union[List[str], str, classad.ExprTree, int],
    ) -> None:
        #
        # In version 1, this function was documented as accepting either
        # a constraint expression as a string or a list of ClassAds, but
        # the latter was not implemented.
        #
        # This was presumably intended to be the output from Submit.jobs(),
        # but since that may never be implemented in version 2, let's not
        # worry about it.
        #
        """
        Retrieve the output files from the job(s) in a given :meth:`submit`.

        :param job_spec: Which job(s) to act on.  A :class:`str`
             of the form ``clusterID[.procID]``, a :class:`list` of such
             strings, a :class:`classad2.ExprTree` constraint, the
             the string form of such a constraint, or the :class:`int` cluster ID.
        """
        result = job_spec_hack(self._addr, job_spec,
            _schedd_retrieve_job_ids, _schedd_retrieve_job_constraint,
            []
        )


    def refreshGSIProxy(self, cluster : int, proc : int, proxy_filename : str, lifetime : int = -1) -> int:
        """
        Refresh a (running) job's GSI proxy.

        :param cluster:  The job's cluster ID.
        :param proc:  The job's proc ID.
        :param proxy_filename:  The name of the file containing the refreshed proxy.
        :param lifetime:  The desired lifetime (in seconds) of the refreshed proxy.
            Specify ``0`` to avoid changing the proxy's lifetime.  Specify
            ``-1`` to use the value specific by :macro:`DELEGATE_JOB_GSI_CREDENTIALS_LIFETIME`.
        :return:  The remaining lifetime.
        """
        return _schedd_refresh_gsi_proxy(self._addr, int(cluster), int(proc), str(proxy_filename), int(lifetime))


    def reschedule(self) -> None:
        """
        Sends the reschedule command to this schedd, which asks the schedd
        to ask the negotiator to consider starting the next negotiation
        cycle.  Frequently has no effect, because the negotiator is either
        already busy or waiting out the minimum cycle time.
        """
        _schedd_reschedule(self._addr)


    def request_controller_token(self) -> dict:
        """
        Ask this schedd (acting as an access point) to mint a *controller*
        capability token.  Delivered to an execution point via
        :meth:`htcondor2.Startd.set_controller`, the token establishes this AP
        as the controller of that EP, permitting it to evict any claim there.

        The caller must be authorized at ``ADMINISTRATOR`` level on the
        schedd; if so, the token is issued immediately.

        :return:  A dictionary with keys ``Token``, ``ControllerName``,
            ``ControllerIdentity``, and ``ControllerPool``, suitable for
            passing to :meth:`htcondor2.Startd.set_controller`.
        """
        token, name, identity, pool = _schedd_request_controller_token(self._addr)
        return {
            "Token": token,
            "ControllerName": name,
            "ControllerIdentity": identity,
            "ControllerPool": pool,
        }


    def register_controlled_ep(self,
        ep_name : str,
        ep_pool : Optional[str] = None,
        remove : bool = False,
    ) -> None:
        """
        Inform this schedd (acting as an access point) that it is now the
        controller of the named execution point, or -- when *remove* is
        :py:obj:`True` -- that it no longer is.  This is called after the EP
        itself has accepted (or been cleared of) the relationship, so the AP
        can report the EPs it controls via :meth:`get_controlled_eps`.

        The caller must be authorized at ``ADMINISTRATOR`` level on the
        schedd.

        :param ep_name:  The name of the execution point.
        :param ep_pool:  The collector pool used to reach the EP, if any.
        :param remove:  If :py:obj:`True`, forget the EP instead of recording it.
        """
        _schedd_register_controlled_ep(self._addr, ep_name, ep_pool, remove)


    def get_controlled_eps(self) -> List[classad.ClassAd]:
        """
        Return the execution points this schedd (acting as an access point)
        currently controls, as recorded via :meth:`register_controlled_ep`.
        Each entry is a :class:`classad.ClassAd` with at least a ``Name``
        attribute.

        Note that being an EP's controller is distinct from holding a claim on
        it (see :meth:`get_claims`): the controller may evict any claim on the
        EP but need not have a claim -- or a job -- there itself.

        :return:  A list of :class:`classad.ClassAd`, one per controlled EP.
        """
        return _schedd_get_controlled_eps(self._addr)


    def export_jobs(self,
        job_spec : Union[List[str], str, classad.ExprTree, int],
        export_dir : str,
        new_spool_dir : str,
    ) -> classad.ClassAd:
        """
        Export one or more job clusters from the queue to put those jobs
        into the externally managed state.

        :param job_spec: Which job(s) to act on.  A :class:`str`
             of the form ``clusterID[.procID]``, a :class:`list` of such
             strings, a :class:`classad2.ExprTree` constraint, the
             the string form of such a constraint, or the :class:`int` cluster ID.
        :param export_dir:  Write the exported job(s) into this directory.
        :param new_spool_dir:  The IWD of the export job(s).
        :return:  A ClassAd containing information about the export operation.
            This type of ClassAd is currently undocumented.
        """
        return job_spec_hack(self._addr, job_spec,
            _schedd_export_job_ids, _schedd_export_job_constraint,
            (str(export_dir), str(new_spool_dir)),
        )


    def import_exported_job_results(self,
        import_dir : str
    ) -> classad.ClassAd:
        """
        Import results from previously exported jobs, and take those jobs
        back out of the externally managed state.

        :param import_dir:  Read the imported jobs from this directory.
        :return:  A ClassAd containing information about the import operation.
            This type of ClassAd is currently undocumented.
        """
        return _schedd_import_exported_job_results(self._addr, import_dir)


    def unexport_jobs(self,
        job_spec : Union[List[str], str, classad.ExprTree, int],
    ) -> classad.ClassAd:
        """
        Unexport one or more job clusters that were previously exported
        from the queue.

        :param job_spec: Which job(s) to act on.  A :class:`str`
             of the form ``clusterID[.procID]``, a :class:`list` of such
             strings, a :class:`classad2.ExprTree` constraint, the
             the string form of such a constraint, or the :class:`int` cluster ID.
        :return:  A ClassAd containing information about the unexport operation.
            This type of ClassAd is currently undocumented.
        """
        return job_spec_hack(self._addr, job_spec,
            _schedd_unexport_job_ids, _schedd_unexport_job_constraint,
            (),
        )


    def _get_dag_contact_info(self,
        cluster: int
    ) -> classad.ClassAd:
        if not isinstance(cluster, int):
            raise TypeError("cluster must be an integer")
        return _schedd_get_dag_contact_info(self._addr, cluster)


    def get_claims(self,
        constraint : Optional[Union[str, classad.ExprTree]] = None,
        projection : List[str] = []
    ) -> List[classad.ClassAd]:
        """
        Query the schedd for the list of classads that represent claimed slots

        :param constraint: Constraint expression to return only the
            matching claims.  If empty, return all matches.
        :param projection: List of specific ClassAd attributes to return
            from each match. If not specified the full match is returned.
        """
        projection_string = ",".join(projection)
        # str(None) is "None", a bare attribute reference that matches
        # nothing, so convert to the empty string, which means "all claims".
        if constraint is None:
            constraint = ""
        return _schedd_get_claims(self._addr, str(constraint), projection_string)


    def create_ocu(self,
        request : classad.ClassAd,
        time_limit : Optional[int] = None,
        borrower_requirements : Optional[Union[str, classad.ExprTree]] = None,
    ) -> classad.ClassAd:
        """
        Send a classad representing an OCU claim request to the schedd.

        :param request: ClassAd representing the OCU claim request
            must contain Owner, and RequestCpu, Memory, maybe disk
        :param time_limit: If set, the maximum number of seconds any one
            job may run on this OCU's claim before the *condor_schedd*
            evicts it.  The OCU keeps its claim, and the evicted job may be
            matched to it again.  Sets ``OCUTimeLimit`` in the request.
        :param borrower_requirements: If set, a ClassAd expression (or a
            string holding one) that another user's job must satisfy to
            borrow this OCU's claim while the OCU's owner has nothing to
            run on it.  It is evaluated with the slot as ``MY`` and the
            job as ``TARGET``.  Defaults to ``TARGET.OCUWilling``.  Sets
            ``OCUBorrowerRequirements`` in the request.
        :return:  A ClassAd containing information about the create operation.
        """
        if time_limit is not None:
            if isinstance(time_limit, bool) or not isinstance(time_limit, int) or time_limit <= 0:
                raise ValueError("time_limit must be a positive integer number of seconds")
        if borrower_requirements is not None:
            if isinstance(borrower_requirements, str):
                borrower_requirements = classad.ExprTree(borrower_requirements)
            elif not isinstance(borrower_requirements, classad.ExprTree):
                raise TypeError("borrower_requirements must be a string or an ExprTree")
        if time_limit is not None or borrower_requirements is not None:
            # Don't modify the caller's ad.
            request = classad.ClassAd(repr(request))
            if time_limit is not None:
                request["OCUTimeLimit"] = time_limit
            if borrower_requirements is not None:
                request["OCUBorrowerRequirements"] = borrower_requirements
        return _schedd_create_ocu(self._addr, request._handle)


    def remove_ocu(self,
        request : classad.ClassAd
    ) -> classad.ClassAd:
        """
        Send a classad representing an existing OCU id request to be removed.

        :param request: ClassAd representing the OCU claim request
            must contain the OCU id
        :return:  A ClassAd containing information about the remove operation.
        """
        return _schedd_remove_ocu(self._addr, request)


    def query_ocu(self,
        request : classad.ClassAd
    ) -> classad.ClassAd:
        """
        Query the schedd for all the OCU ads

        :param request: ClassAd representing the query
        :return:  A list of OCU ClassAds
        """
        return _schedd_query_ocu(self._addr, request._handle)


def _add_line_from_itemdata(submit_file, item, separator, projection):
    if isinstance(item, str):
        if "\n" in item:
            raise ValueError("itemdata strings must not contain newlines")
        submit_file = submit_file + item + "\n"
    elif isinstance(item, dict):
        if any(["\n" in x for x in item.keys()]):
            raise ValueError("itemdata keys must not contain newlines")
        if any(["\n" in x for x in item.values()]):
            raise ValueError("itemdata values must not contain newlines")
        submit_file = submit_file + separator.join([item.get(k, "") for k in projection]) + "\n"
    return submit_file


# Sphinx whines about forward references in the type hints if this isn't here.
from ._submit_result import SubmitResult
