:index:`Virtual Machine Options<single: Configuration; Virtual Machine Options>`

.. _virtual_machine_config_options:

Virtual Machine Configuration Options
=====================================

These macros affect how HTCondor runs **vm** universe jobs on a matched
machine within the pool. They specify items related to the
*condor_vm-gahp*.

:macro-def:`VM_GAHP_SERVER[Virtual Machines]`
    The complete path and file name of the *condor_vm-gahp*. The
    default value is ``$(SBIN)``/condor_vm-gahp.

:macro-def:`VM_GAHP_LOG[Virtual Machines]`
    The complete path and file name of the *condor_vm-gahp* log. If not
    specified on a Unix platform, the *condor_starter* log will be used
    for *condor_vm-gahp* log items. There is no default value for this
    required configuration variable on Windows platforms.

:macro-def:`MAX_VM_GAHP_LOG[Virtual Machines]`
    Controls the maximum length (in bytes) to which the
    *condor_vm-gahp* log will be allowed to grow.

:macro-def:`VM_TYPE[Virtual Machines]`
    Specifies the type of supported virtual machine software. It will be
    the value ``kvm`` or ``xen``. There is no default value for this
    required configuration variable.

:macro-def:`VM_MEMORY[Virtual Machines]`
    An integer specifying the maximum amount of memory in MiB to be
    shared among the VM universe jobs run on this machine.

:macro-def:`VM_MAX_NUMBER[Virtual Machines]`
    An integer limit on the number of executing virtual machines. When
    not defined, the default value is the same as :macro:`NUM_CPUS`. When it
    evaluates to ``Undefined``, as is the case when not defined with a
    numeric value, no meaningful limit is imposed.

:macro-def:`VM_STATUS_INTERVAL[Virtual Machines]`
    An integer number of seconds that defaults to 60, representing the
    interval between job status checks by the *condor_starter* to see
    if the job has finished. A minimum value of 30 seconds is enforced.

:macro-def:`VM_GAHP_REQ_TIMEOUT[Virtual Machines]`
    An integer number of seconds that defaults to 300 (five minutes),
    representing the amount of time HTCondor will wait for a command
    issued from the *condor_starter* to the *condor_vm-gahp* to be
    completed. When a command times out, an error is reported to the
    *condor_startd*.

:macro-def:`VM_RECHECK_INTERVAL[Virtual Machines]`
    An integer number of seconds that defaults to 600 (ten minutes),
    representing the amount of time the *condor_startd* waits after a
    virtual machine error as reported by the *condor_starter*, and
    before checking a final time on the status of the virtual machine.
    If the check fails, HTCondor disables starting any new vm universe
    jobs by removing the :ad-attr:`VM_Type` attribute from the machine ClassAd.

:macro-def:`VM_SOFT_SUSPEND[Virtual Machines]`
    A boolean value that defaults to ``False``, causing HTCondor to free
    the memory of a vm universe job when the job is suspended. When
    ``True``, the memory is not freed.

:macro-def:`VM_NETWORKING[Virtual Machines]`
    A boolean variable describing if networking is supported. When not
    defined, the default value is ``False``.

:macro-def:`VM_NETWORKING_TYPE[Virtual Machines]`
    A string describing the type of networking, required and relevant
    only when :macro:`VM_NETWORKING` is ``True``. Defined strings are

    .. code-block:: text

            bridge
            nat
            user
            nat, bridge
            nat, user
            bridge, user
            nat, bridge, user

    The ``user`` type uses passt-based user-mode networking (KVM only).
    It requires libvirt >= 9.0.0 and the ``passt`` binary to be present
    on the execute node. If either is missing, ``user`` is automatically
    removed from the available types at startup.

:macro-def:`VM_NETWORKING_DEFAULT_TYPE[Virtual Machines]`
    Where multiple networking types are given in :macro:`VM_NETWORKING_TYPE`,
    this optional configuration variable identifies which to use.
    Therefore, for

    .. code-block:: condor-config

          VM_NETWORKING_TYPE = nat, bridge, user


    this variable may be defined as ``nat``, ``bridge``, or ``user``. Where
    multiple networking types are given in :macro:`VM_NETWORKING_TYPE`, and
    this variable is not defined, a default of ``user`` is used if user
    networking is available, otherwise ``nat``.

:macro-def:`VM_NETWORKING_BRIDGE_INTERFACE[Virtual Machines]`
    For Xen and KVM only, a required string if bridge networking is to
    be enabled. It specifies the networking interface that vm universe
    jobs will use.

:macro-def:`LIBVIRT_XML_SCRIPT[Virtual Machines]`
    For Xen and KVM only, a path and executable specifying a program.
    When the *condor_vm-gahp* is ready to start a Xen or KVM **vm**
    universe job, it will invoke this program to generate the XML
    description of the virtual machine, which it then provides to the
    virtualization software. The job ClassAd will be provided to this
    program via standard input. This program should print the XML to
    standard output. If this configuration variable is not set, the
    *condor_vm-gahp* will generate the XML itself. The provided script
    in ``$(LIBEXEC)``/libvirt_simple_script.awk will generate the same
    XML that the *condor_vm-gahp* would.
    For KVM on x86-64, the provided script also reads the job attributes
    ``VMGuestOS``, ``VMFirmware`` and ``VMTPM``
    (see :ref:`users-manual/env-of-job:virtual machine jobs`): UEFI firmware
    requires OVMF (the ``edk2-ovmf`` package), and a TPM requires
    ``swtpm``.

:macro-def:`LIBVIRT_XML_SCRIPT_ARGS[Virtual Machines]`
    For Xen and KVM only, the command-line arguments to be given to the
    program specified by :macro:`LIBVIRT_XML_SCRIPT`.

:macro-def:`VM_VNC_LISTEN[Virtual Machines]`
    For Xen and KVM only, where the VNC console of a job that sets
    :subcom:`vm_vnc` listens: ``socket`` or ``tcp``. The default,
    ``socket``, is a Unix socket that only the job's user can connect
    to, published in the job's scratch directory as ``vnc.sock``.
    ``tcp`` is a TCP port on ``127.0.0.1`` chosen by libvirt. The
    default :macro:`LIBVIRT_XML_SCRIPT` reads this setting as the
    attribute ``VMPARAM_VNC_Listen``; with ``socket``, it requires
    ``setfacl`` and ``setpriv`` on the Execution Point.

:macro-def:`VM_ENABLE_VOLUMES[Virtual Machines]`
    A boolean that defaults to ``True``. When ``True``, a **kvm** job's
    guest can mount host directories: the job's scratch directory, as a
    built-in volume with the tag ``scratch``, and the volumes in
    :macro:`VM_MOUNT_VOLUMES`. When ``False``, the guest gets no host
    directories.

    Requirements: the guest gets host directories, and the
    *condor_startd* advertises :ad-attr:`HasVMVolumes` as ``True``, only
    when all of the following hold on the Execution Point.

    - The *condor_vm-gahp* runs as root.
    - libvirt is version 11.0.0 or later.
    - :macro:`VM_VIRTIOFSD` and :macro:`VM_VIRTIOFS_LAUNCHER` are
      installed.
    - Processes without privileges can create user namespaces.

    See :ref:`admin-manual/ep-policy-configuration:sharing host directories with kvm guests`.

:macro-def:`VM_VOLUMES[Virtual Machines]`
    A list of the names of volumes that **kvm** guests may mount, each
    defined by :macro:`VM_VOLUME_DIR_xxx`. The *condor_startd* advertises
    ``HasVMVolume<NAME> = True`` for each one, so that jobs can match on
    it, when it advertises :ad-attr:`HasVMVolumes` as ``True``.

:macro-def:`VM_MOUNT_VOLUMES[Virtual Machines]`
    A list of the volumes, each defined by :macro:`VM_VOLUME_DIR_xxx`, that
    a **kvm** job's guest gets. A volume whose
    :macro:`VM_VOLUME_DIR_xxx_MOUNT_IF` is ``False`` for the job is left
    out. To share the same volumes as the Docker universe, write
    ``VM_MOUNT_VOLUMES = $(DOCKER_MOUNT_VOLUMES)``.

:macro-def:`VM_VOLUME_DIR_xxx[Virtual Machines]`
    Defines the volume named xxx as ``source[:tag[:ro]]``. The source is a
    directory on the Execution Point. The tag is the name the guest mounts
    it by; it defaults to xxx in lower case, is 1 to 36 letters, digits,
    ``_``, ``-`` or ``.``, and may not be ``scratch``. ``ro`` makes the
    volume read-only. The value is evaluated as a ClassAd expression in
    the context of the slot ad, which is the ``SLOT.`` or ``MY.`` name
    space, and the job ad, which is the ``JOB.`` or ``TARGET.`` name
    space; if it is not a valid ClassAd expression, it is used as a
    literal string.

:macro-def:`VM_VOLUME_DIR_xxx_BASE[Virtual Machines]`
    The directory that the source of the volume named xxx must be, or lie
    below. A volume whose :macro:`VM_VOLUME_DIR_xxx` refers to an
    attribute of the job ad must have one, and the base itself must not
    refer to the job ad. No component of the source below the base may be
    a symbolic link. Only root and the HTCondor user may be able to write
    the base (or the source, if there is no base) and every directory
    above it. Attributes written as ``SLOT.x`` or ``MY.x`` are the
    slot's; the *condor_startd* copies some of them from the job or the
    claim (for example those in :macro:`STARTD_JOB_ATTRS`, ``RemoteOwner``
    and ``AccountingGroup``), so a volume without a base should refer only
    to slot attributes the administrator controls.

:macro-def:`VM_VOLUME_DIR_xxx_MOUNT_IF[Virtual Machines]`
    A ClassAd expression, evaluated in the context of the slot ad and the
    job ad, with the same name spaces as :macro:`VM_VOLUME_DIR_xxx`. The
    guest gets the volume named xxx only when it evaluates to ``True``.

:macro-def:`VM_VIRTIOFSD[Virtual Machines]`
    The path to virtiofsd, the program that serves a volume to the guest.
    The default is ``/usr/libexec/virtiofsd``.

:macro-def:`VM_VIRTIOFS_LAUNCHER[Virtual Machines]`
    The program libvirt runs in place of virtiofsd for each volume. It
    checks the volume's directory and runs :macro:`VM_VIRTIOFSD` as
    the job's user. The default is
    ``$(LIBEXEC)/condor_virtiofs_launcher``.

The following configuration variables are specific to the Xen virtual
machine software.

:macro-def:`XEN_BOOTLOADER[Virtual Machines]`
    A required full path and executable for the Xen bootloader, if the
    kernel image includes a disk image.
