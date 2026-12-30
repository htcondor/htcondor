from typing import Iterable, Optional, Union, Tuple

from ._common_imports import classad
from .htcondor2_impl import _send_generic_payload_command
from ._schedd import Schedd

import enum

class DagmanConnectionError(Exception):
    """
    Custom error for internal use to be raised when a DAGMan
    connection fails and should be retried one more time.

    :meta private:
    """
    def __init__(self, msg: Optional[str] = None) -> None:
        self.message = msg if msg is not None else "Failed to connect to DAGMan"
        super().__init__(self.message)


class DAGMan():
    """
    The DAGMan client that acts as a connection to a running DAGMan
    process for sending commands.
    """

    # Actual DaemonCore command int from condor_commands.h
    _CMD_DAGMAN_GENERIC = 61500

    # Success return code of low level api calls and internal methods
    _SUCCESS = 0

    # Keep consistent with dagman_commands.h enumeration
    class Command(enum.IntEnum):
        """
        Internal mapping of specific generic payload DAGMan commands.

        :meta private:
        """

        HALT = 1
        RESUME = 2
        SET_THROTTLES = 3
        STATUS = 4

    class Failure(enum.IntEnum):
        """
        Error Codes returned from lower level api calls and internal
        methods.

        :meta private:
        """

        #### Return values from _send_generic_payload
        OPEN_SOCKET = 1        # Failed to open command socker
        SEND_PAYLOAD = 2       # Failed to send request payload to DAGMan
        GET_RESULT = 3         # Failed to get return payload form DAGMan
        #### Internal method failure codes
        NO_ID = 4              # No DAG id set when calling __locate()
        CONNECT_SCHEDD = 5     # Failed to connect with Schedd to get DAGMan contact info
        GET_CONTACT = 6        # Failed to get DAGMan contact info (Schedd failure result ad)
        DENIED = 7             # Failed to get DAGMan contact info (Specifically not permitted)

    class ContactInfo():
        """
        DAGMan contact information. Sinful address to send command
        and secret DAGMan will use to verify trust.

        :meta private:
        """
        def __init__(self, addr: str, secret: str) -> None:
            self.addr = addr
            self.secret = secret


    def __init__(self, dag_id: int) -> None:
        """
        :param dag_id: The :ad-attr:`ClusterId` of a DAGMan job to
                       locate once the first command is issued.
        """
        self._contact = None

        if not isinstance(dag_id, int):
            raise TypeError("dag_id must be an integer")
        self._dag_id = dag_id


    @property
    def dag_id(self) -> int:
        """
        The :ad-attr:`ClusterId` of a DAGMan job this object will send commands.
        """
        return self._dag_id


    # Note: Pause is not a public option
    def halt(self, reason: Optional[str] = None, pause: Optional[bool] = None) -> Tuple[bool, str]:
        """halt(reason = None) -> tuple[bool, str]
        Inform DAGMan to halt a DAGs progress.

        :param reason: A message for why the DAG was halted to be
                       printed in the DAGs debug log.
        :return: Command success and result message.
        """
        request = classad.ClassAd({"DagCommand" : self.Command.HALT})

        if pause is not None:
            request["IsPause"] = pause

        if reason is not None:
            request["HaltReason"] = reason

        result, ret, err = self.__contact_dagman(self._CMD_DAGMAN_GENERIC, request)

        if ret != self._SUCCESS:
            return (False, err)

        if not result.get("Result", False):
            return (False, result.get('ErrorString', 'Unknown'))

        action = "Paused" if pause is not None and pause else "Halted"

        return (True, f"{action} DAG {self.dag_id}")


    def resume(self) -> Tuple[bool, str]:
        """
        Inform DAGMan to resume a hatled DAGs progress.

        :return: Command success and result message.
        """
        request = classad.ClassAd({"DagCommand" : self.Command.RESUME})

        result, ret, err = self.__contact_dagman(self._CMD_DAGMAN_GENERIC, request)

        if ret != self._SUCCESS:
            return (False, err)

        if not result.get("Result", False):
            return (False, result.get('ErrorString', 'Unknown'))

        return (True, f"Resumed DAG {self.dag_id}")


    def throttle(self, **kwargs) -> Union[classad.ClassAd, str]:
        """
        Set DAGMan throttles.

        :param max_nodes: Set maximum number of submitted nodes (Optional).
        :type max_nodes: int
        :param max_idle: Set maximum number of idle jobs (Optional).
        :type max_idle: int
        :param max_pre: Set maximum number of executing Pre-Scripts (Optional).
        :type max_pre: int
        :param max_hold: Set maximum number of executing Hold-Scripts (Optional).
        :type max_hold: int
        :param max_post: Set maximum number of executing Post-Scripts (Optional).
        :type max_post: int
        :param max_submits: Set maximum number of job submissions per submit interval (Optional).
        :type max_submits: int

        .. note::
            At least one of the parameters must be provided.

        :return: ClassAd containing the DAGMan's set throttles or an error message.
        """
        request = classad.ClassAd({"DagCommand" : self.Command.SET_THROTTLES})

        ARGS_TO_AD_ATTR = {
            "max_nodes": "DAGMan_MaxJobs",
            "max_idle": "DAGMan_MaxIdle",
            "max_pre": "DAGMan_MaxPreScripts",
            "max_hold": "DAGMan_MaxHoldScripts",
            "max_post": "DAGMan_MaxPostScripts",
            "max_submits": "DAGMan_MaxSubmitsPerInterval",
        }

        has_throttle = False

        # Add new throttle values to request ad
        for key, attr in ARGS_TO_AD_ATTR.items():
            throttle = kwargs.get(key)
            if throttle is not None:
                has_throttle = True
                request[attr] = throttle

        if not has_throttle:
            return "No valid throttle specified"

        result, ret, err = self.__contact_dagman(self._CMD_DAGMAN_GENERIC, request)

        if ret != self._SUCCESS:
            return err

        if not result.get("Result", False):
            return result.get('ErrorString', 'Unknown')

        # Copy over all set DAGMan throttles
        throttles = classad.ClassAd()
        for attr in ARGS_TO_AD_ATTR.values():
            throttles[attr] = result.get(attr)

        return throttles


    def status(
        self,
        dag: Optional[bool] = None,
        nodes: Union[bool, str, Iterable[str]] = False,
        categories: Union[None, str, Iterable[str]] = None,
    ) -> Union[dict, str]:
        """
        Query DAGMan directly for the current status of the DAG.  Any combination
        of information can be requested at once.

        :param dag: Request information about the entire DAG. Defaults to ``True``
                    when no nodes are requested.
        :param nodes: Request information about specific nodes by an iterable of names
                      (or a single name), or ``True`` for all nodes.
        :param categories: Request information about all nodes in specific categories
                           by an iterable of category names (or a single name).
                           Ignored when requesting all nodes.

        .. note::
            DAGMan makes no progress on the DAG while it responds, so avoid
            frequently requesting all nodes of a very large DAG.

        :return: Dictionary of the requested information or an error message. DAG
                 information uses the DAGMan job ad attribute names. ``Nodes`` maps
                 node names to a :class:`classad2.ClassAd`, which only has attributes
                 that apply to the node. Names that don't exist are listed in
                 ``UnknownNodes`` and ``UnknownCategories``.
        """
        def name_list(names):
            # A string is also an iterable of strings, but is meant as a single name
            # Note: dict removes duplicates while keeping the order
            names = [names] if isinstance(names, str) else list(dict.fromkeys(names))
            # DAGMan expects comma separated names, so it would see this as multiple names
            for name in names:
                if "," in name:
                    raise ValueError(f"Can not query name containing a comma: {name}")
            return ",".join(names)

        request = classad.ClassAd({"DagCommand" : self.Command.STATUS})

        if isinstance(nodes, bool):
            request["AllNodes"] = nodes
        else:
            request["Nodes"] = name_list(nodes)

        if categories is not None:
            request["Categories"] = name_list(categories)

        if dag is not None:
            request["DagInfo"] = dag

        result, ret, err = self.__contact_dagman(self._CMD_DAGMAN_GENERIC, request)

        if ret != self._SUCCESS:
            return err

        if not result.get("Result", False):
            return result.get('ErrorString', 'Unknown')

        # Remove details about the command itself
        info = {attr: value for attr, value in result.items() if attr not in ("Result", "Trusted")}

        # DAGMan sends a list of node ads, so convert it to a dictionary to allow looking up
        # nodes by name. This (and thus the result holding it) can't be a ClassAd because its
        # attribute names are case-insensitive, but node names are not (i.e. nodes "a" and "A")
        if "Nodes" in info:
            info["Nodes"] = {ad["Node"]: ad for ad in info["Nodes"]}

        for attr in ("UnknownNodes", "UnknownCategories"):
            if attr in info:
                info[attr] = info[attr].split(",")

        return info


    def __contact_dagman(self, cmd: int, request: classad.ClassAd) -> Tuple[classad.ClassAd, int, Optional[str]]:
        """
        Attempt to send command with payload to DAGMan and recieve a result ClassAd.

        :param cmd: DAGMan command integer.
        :param request: The :class:`classad.ClassAd` containing the specific
                        commands information.

        :return: Result ClassAd, error code, and failure reason.

        :meta private:
        """

        # Get the DAGMan contact information if we don't already have it
        if self._contact is None:
            ret, err = self.__locate()
            if ret != self._SUCCESS:
                return (None, ret, err)

        # Add the contact secret to the request ad so DAGMan can verify us
        request["Secret"] = self._contact.secret

        # Attempt to send command to DAGMan
        try:
            result, ret, err = _send_generic_payload_command(self._contact.addr, int(cmd), request._handle)

            # Specific errors (initial connection and not trusted) may be a result of DAGMan going away
            if ret in [self.Failure.OPEN_SOCKET, self.Failure.SEND_PAYLOAD]:
                raise DagmanConnectionError(f"Connection to {self._contact.addr} ({self.dag_id}) failed: {err}")
            elif not result.get("Trusted", False):
                raise DagmanConnectionError(f"Connection to {self._contact.addr} ({self.dag_id}) failed: {result.get('ErrorString')}")
        except DagmanConnectionError as e:
            # Reset DAGMan contact information and retry command
            ret, err = self.__locate()
            if ret != self._SUCCESS:
                return (None, ret, err)

            result, ret, err = _send_generic_payload_command(self._contact.addr, int(cmd), request._handle)

        return (result, ret, err)


    def __locate(self) -> Tuple[int, str]:
        """
        Query the local Schedd for DAGMan contact information.

        :return: Error code and failure reason.

        :meta private:
        """

        # Reset contact information
        self._contact = None

        if self.dag_id is None:
            return (self.Failure.NO_ID, "No DAG ID specified")

        try:
            schedd = Schedd()
            ad = schedd._get_dag_contact_info(self.dag_id)
        except Exception as e:
            return (self.Failure.CONNECT_SCHEDD, f"Failed to get contact information: {str(e)}")

        if not ad.get("Result", False):
            ret = self.Failure.DENIED if ad.get("Permitted", False) else self.Failure.GET_CONTACT
            return (ret, ad.get("ErrorString", "Unknown"))

        self._contact = DAGMan.ContactInfo(ad["Address"], ad["Secret"])
        return (self._SUCCESS, None)

