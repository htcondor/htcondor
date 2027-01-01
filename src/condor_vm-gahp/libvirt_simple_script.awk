#!/usr/bin/awk -f

BEGIN {
# So that the awk interpreter does not attempt to read the command
# line as a list of input files.
    ARGC = 1;

# Debugging output is requested
    if(ARGV[1] != "")
    {
	debug_file = ARGV[1];
    }
    else
    {
# By doing this, we ensure that we only need to test for debugging
# output once; if it is not requested, we just write all the debugging
# statements to /dev/null
	debug_file = "/dev/null";
    }

    # Read the architecture that we're running the VM on
    arch_cmd = "arch"
    arch_cmd | getline arch
    close(arch_cmd)

    # Where a VM's private files go when the job has no HTCondor-owned
    # directory of its own; see vm_private_dir.
    vm_root = "/run/condor-vm"
}

# Quotes s as one word for /bin/sh.
function shell_quote(s)
{
    gsub(/'/, "'\\''", s)
    return "'" s "'"
}

# Runs cmd, returning its first line of output.
function first_line(cmd,    line)
{
    line = ""
    cmd | getline line
    close(cmd)
    return line
}

# A job attribute, whatever the case of its name.
function job_attr(name)
{
    return lattrs[tolower(name)]
}

# The user QEMU runs as: libvirt's qemu.conf "user", else the
# distribution's default.
function qemu_user(    conf, line, u)
{
    u = ""
    conf = "/etc/libvirt/qemu.conf"
    while((getline line < conf) > 0)
    {
	if(line ~ /^[ \t]*user[ \t]*=/)
	{
	    sub(/^[ \t]*user[ \t]*=[ \t]*"?/, "", line)
	    sub(/"?[ \t]*(#.*)?$/, "", line)
	    u = line
	}
    }
    close(conf)
    sub(/^\+/, "", u)
    if(u == "")
    {
	if(system("id -u qemu >/dev/null 2>&1") == 0)
	    u = "qemu"
	else if(system("id -u libvirt-qemu >/dev/null 2>&1") == 0)
	    u = "libvirt-qemu"
	else
	    u = "root"
    }
    return u
}

function warn(msg)
{
    print msg > "/dev/stderr"
    print msg >>debug_file
}

function vnc_fail(msg)
{
    warn("VNC console disabled: " msg)
    return ""
}

# Sets job_uid and job_gid from the owner of workdir; returns 1, or 0
# if they cannot be told.
function job_ids(workdir,    ids, n)
{
    if(job_uid != "")
	return 1
    if(workdir == "")
	return 0
    n = split(first_line("stat -c '%u %g' " shell_quote(workdir) " 2>/dev/null"), ids, " ")
    if(n != 2 || ids[1] !~ /^[0-9]+$/ || ids[2] !~ /^[0-9]+$/ || ids[1] == 0)
	return 0
    job_uid = ids[1]
    job_gid = ids[2]
    return 1
}

# A directory for this VM under vm_root, recording the working directory
# it belongs to; directories of VMs whose working directory is gone are
# removed.  Returns "" on failure.
function vm_fallback_dir(workdir,    d, dir)
{
    if(system("mkdir -p " shell_quote(vm_root) " && chmod 0711 " shell_quote(vm_root)) != 0)
	return ""

    # One without a record yet may belong to a VM starting right now.
    while(("ls " shell_quote(vm_root) " 2>/dev/null" | getline d) > 0)
    {
	if(d !~ /^vm\.[A-Za-z0-9]+$/)
	    continue
	d = vm_root "/" d
	if(system("test -s " shell_quote(d "/workdir") " && ! test -d \"$(cat " shell_quote(d "/workdir") ")\"") == 0)
	    system("rm -rf --one-file-system " shell_quote(d))
    }
    close("ls " shell_quote(vm_root) " 2>/dev/null")

    dir = first_line("mktemp -d " shell_quote(vm_root "/vm.XXXXXXXX"))
    if(dir != "")
    {
	system("chmod 0711 " shell_quote(dir))
	print workdir > (dir "/workdir")
	close(dir "/workdir")
    }
    return dir
}

# A directory for the VM's own files (VNC socket, UEFI variables) that
# the job cannot write, or "" if there is none.  It is the HTCondor-owned
# htcondor/ directory beside the job's scratch directory
# (STARTER_NESTED_SCRATCH), which the starter removes with the rest of
# the job's directory, used only if neither it nor its parent belongs to
# the job and its paths are short enough for a Unix socket address.
# Otherwise it is a directory under vm_root.
function vm_private_dir(workdir,    slotdir)
{
    if(vm_private != "")
	return vm_private
    if(!job_ids(workdir))
	return ""
    slotdir = workdir
    if(sub(/\/scratch$/, "", slotdir) && length(slotdir "/htcondor/vnc/vnc.sock") <= 100 &&
       system("test -d " shell_quote(slotdir "/htcondor") " && ! test -L " shell_quote(slotdir "/htcondor") \
	      " && ! stat -c %u " shell_quote(slotdir) " " shell_quote(slotdir "/htcondor") \
	      " | grep -qx " shell_quote(job_uid)) == 0)
	vm_private = slotdir "/htcondor"
    else
	vm_private = vm_fallback_dir(workdir)
    return vm_private
}

# Prepares the VNC console's Unix socket for the VM whose working
# directory is workdir, and returns the socket's path, or "" if the
# console cannot be offered.
#
# QEMU creates the socket as the user libvirt runs it as, in vnc/ in the
# VM's private directory.  An ACL on vnc/ lets QEMU's user create the
# socket, and a default ACL gives the job's UID, the owner of the working
# directory, read and write on the socket, and nobody else any access.
# Nothing here changes the ownership of a path the job could have
# replaced.
#
# The job finds the socket through two entries in its working
# directory, both written as the job's user: vnc.sock, a symbolic link
# to the socket, and vnc.sock.path, which holds the socket's absolute
# path, for when the working directory's path is too long for a Unix
# socket address.
function vnc_socket_prepare(workdir,    private, dir, sock, qemu, as_user)
{
    if(!job_ids(workdir))
	return vnc_fail("cannot tell the job's user from the owner of " workdir)

    qemu = qemu_user()
    if(qemu !~ /^[A-Za-z0-9_][A-Za-z0-9_.-]*$/)
	return vnc_fail("cannot tell which user QEMU runs as")

    private = vm_private_dir(workdir)
    if(private == "")
	return vnc_fail("cannot create a directory in " vm_root)
    dir = private "/vnc"
    if(system("rm -rf --one-file-system " shell_quote(dir) " && mkdir " shell_quote(dir)) != 0)
	return vnc_fail("cannot create " dir)
    sock = dir "/vnc.sock"

    if(system("chmod 0711 " shell_quote(dir) " && setfacl -m " \
	      shell_quote("u:" qemu ":rwx,d:u::rw,d:u:" job_uid ":rw,d:g::-,d:m::rw,d:o::-") " " shell_quote(dir)) != 0)
    {
	system("rm -rf --one-file-system " shell_quote(dir))
	return vnc_fail("cannot set a default ACL on " dir " (is setfacl installed, and does its file system support ACLs?)")
    }

    as_user = "setpriv --reuid=" job_uid " --regid=" job_gid " --clear-groups -- "
    if(system(as_user "ln -sfn " shell_quote(sock) " " shell_quote(workdir "/vnc.sock")) != 0 ||
       system(as_user "sh -c " shell_quote("printf '%s\\n' \"$1\" > \"$2\"") " sh " \
	      shell_quote(sock) " " shell_quote(workdir "/vnc.sock.path")) != 0)
    {
	warn("VNC console socket is " sock ", but it could not be published in " workdir)
    }

    print "VNC console socket: " sock >>debug_file
    return sock
}

# Where the VM's UEFI variable store goes: in its private directory, or
# "" to leave the choice to libvirt.
function nvram_path(workdir, suffix,    private)
{
    private = vm_private_dir(workdir)
    if(private == "")
    {
	warn("UEFI variables kept where libvirt chooses: no private directory for " workdir)
	return ""
    }
    return private "/" attrs["VMPARAM_VM_NAME"] suffix
}

# Escapes s for an XML attribute value in single quotes.
function xml_attr(s)
{
    gsub(/&/, "\\&amp;", s)
    gsub(/</, "\\&lt;", s)
    gsub(/>/, "\\&gt;", s)
    gsub(/'/, "\\&apos;", s)
    return s
}

function vfs_fail(msg)
{
    warn("virtiofs: " msg)
    exit(1)
}

# Reads the directories the starter exports to the guest over virtiofs
# (VM_VOLUME_COUNT, then VM_VOLUME_<i>_TAG, _SOURCE and _READONLY) into
# vfs_tag[], vfs_source[] and vfs_ro[], and the wrapper the VM GAHP wrote
# for each, which libvirt runs in place of virtiofsd, into vfs_binary[].
# Sets vfs_count, and vfs_idmap_uid and vfs_idmap_gid when guest root
# reads and writes as the job's user.  Exits on any error.
function virtiofs_prepare(    i)
{
    vfs_count = job_attr("VM_VOLUME_COUNT")
    if(vfs_count == "" || vfs_count == "undefined")
	vfs_count = 0
    if(vfs_count !~ /^[0-9]+$/)
	vfs_fail("VM_VOLUME_COUNT is '" vfs_count "'")
    vfs_count += 0
    if(vfs_count == 0)
	return

    vfs_idmap_uid = attrs["VMPARAM_VM_Volume_Idmap_UID"]
    vfs_idmap_gid = attrs["VMPARAM_VM_Volume_Idmap_GID"]
    gsub(/ /, "", vfs_idmap_uid)
    gsub(/ /, "", vfs_idmap_gid)
    if(vfs_idmap_uid != "" && (vfs_idmap_uid !~ /^[1-9][0-9]*$/ || vfs_idmap_gid !~ /^[1-9][0-9]*$/))
	vfs_fail("the uid and gid for guest root are '" vfs_idmap_uid "' and '" vfs_idmap_gid "'")

    for(i = 0; i < vfs_count; i++)
    {
	vfs_tag[i] = job_attr("VM_VOLUME_" i "_TAG")
	vfs_source[i] = job_attr("VM_VOLUME_" i "_SOURCE")
	vfs_ro[i] = (tolower(job_attr("VM_VOLUME_" i "_READONLY")) == "true")
	vfs_binary[i] = attrs["VMPARAM_VM_Volume_" i "_Launcher"]
	if(vfs_tag[i] !~ /^[A-Za-z0-9_.-]+$/ || length(vfs_tag[i]) > 36)
	    vfs_fail("volume " i " has tag '" vfs_tag[i] "'")
	if(vfs_source[i] !~ /^\//)
	    vfs_fail("volume " vfs_tag[i] " has a relative source")
	if(vfs_binary[i] !~ /^\//)
	    vfs_fail("volume " vfs_tag[i] " has no launcher")
	print "virtiofs " vfs_tag[i] ": " vfs_source[i] (vfs_ro[i] ? " (read-only)" : "") \
	    " through " vfs_binary[i] >>debug_file
    }
}

# The idea here is to collect the job attributes as they are passed to
# us by the VM GAHP.  The GAHP then outputs a blank line to indicate
# that the entire classad has been sent to us.
{
    gsub(/"/, "")
    key = $1
    # Matching value should be $3-$NR
    $1 = ""
    $2 = ""
    sub(/^  /, "")
    attrs[key] = $0
    lattrs[tolower(key)] = $0
    bootloader = ""
    root = ""
    initrd = ""
    kernel = ""
    kern_params = ""
    print "Received attribute: " key "=" attrs[key] >>debug_file
}

END {
    if(index(attrs["JobVMType"],"xen") != 0) 
    {
	print "<domain type='xen'>";
	os_type = "linux"
	if(index(attrs["VMPARAM_Xen_Kernel"],"included") != 0)
	{
	    bootloader = attrs["VMPARAM_Xen_Bootloader"]
	}
	else
	{
	    kernel = attrs["VMPARAM_Xen_Kernel"]
	    root = attrs["VMPARAM_Xen_Root"]
	    initrd = attrs["VMPARAM_Xen_Initrd"]
            kern_params = attrs["VMPARAM_Xen_Kernel_Params"]
        }
    }
    else if(index(attrs["JobVMType"],"kvm") != 0)
    {
	print "<domain type='kvm'>" ;
        os_type = "hvm"
    }
    else
    {
	print "Unknown VM type: " index(attrs["JobVMType"], "kvm") >>debug_file;
	exit(-1);
    }
    print "<name>" attrs["VMPARAM_VM_NAME"] "</name>" ;

    # Directories exported over virtiofs (kvm only).
    vfs_count = 0
    if(os_type == "hvm")
    {
	virtiofs_prepare()
    }

    # Guest options for KVM on x86, from the job attributes VMGuestOS
    # ("windows"), VMFirmware ("bios", "uefi" or "uefi-secure-boot") and
    # VMTPM.  UEFI implies the q35 machine type.
    windows = 0; efi = 0; secure_boot = 0; tpm = 0
    if(os_type == "hvm" && arch != "aarch64")
    {
	windows = (tolower(job_attr("VMGuestOS")) == "windows")
	firmware = tolower(job_attr("VMFirmware"))
	if(firmware == "" || firmware == "undefined")
	    firmware = windows ? "uefi-secure-boot" : "bios"
	if(firmware != "bios" && firmware != "uefi" && firmware != "uefi-secure-boot")
	{
	    warn("VMFirmware is '" firmware "', not bios, uefi or uefi-secure-boot; using bios")
	    firmware = "bios"
	}
	efi = (firmware != "bios")
	secure_boot = (firmware == "uefi-secure-boot")
	tpm = tolower(job_attr("VMTPM"))
	tpm = (tpm == "" || tpm == "undefined") ? windows : (tpm == "true")
    }
    q35 = efi

    if( attrs["JobVMMemory"] != "" && attrs["JobVMMemory"] != "undefined" ) {
    	print "<memory>" attrs["JobVMMemory"] * 1024 "</memory>" ;
    } else {
	    print "<memory>" attrs["RequestMemory"] * 1024 "</memory>" ;
    }

    # virtiofs needs the guest's memory shared with virtiofsd.
    if(vfs_count > 0)
    {
	print "<memoryBacking><source type='memfd'/><access mode='shared'/></memoryBacking>" ;
    }

    if( attrs["JobVM_VCPUS"] != "" && attrs["JobVM_VCPUS"] != "undefined" ) {
	    vcpus = attrs["JobVM_VCPUS"]
    } else {
	    vcpus = attrs["RequestCpus"]
    }
    print "<vcpu>" vcpus "</vcpu>" ;

    if(windows)
    {
	# One socket: Windows client editions use at most two.
	print "<cpu mode='host-passthrough'><topology sockets='1' cores='" vcpus "' threads='1'/></cpu>" ;
    }
    else
    {
	print "<cpu mode='host-passthrough'/>" ;
    }

    # Aarch64 VMs must be explicitly configured with UEFI boot firmware
    if ( arch == "aarch64" ) {
        print "<os firmware='efi'><type>" os_type "</type>" ;
        print "<firmware>" ;
        print "  <feature enabled='no' name='enrolled-keys'/>" ;
        print "  <feature enabled='no' name='secure-boot'/>" ;
        print "</firmware>" ;
        print "<loader readonly='yes' type='pflash' format='qcow2'>/usr/share/edk2/aarch64/QEMU_EFI-silent-pflash.qcow2</loader>" ;
        nvram = nvram_path(attrs["VM_WORKING_DIR"], "_VARS.qcow2")
        if(nvram == "")
        {
            nvram = attrs["VM_WORKING_DIR"] "/" attrs["VMPARAM_VM_NAME"] ".iso_VARS.qcow2"
        }
        print "<nvram template='/usr/share/edk2/aarch64/vars-template-pflash.qcow2' format='qcow2'>" nvram "</nvram>" ;
    } else if(efi) {
        # libvirt picks the firmware that has these features.
        print "<os firmware='efi'><type machine='q35'>" os_type "</type>" ;
        print "<firmware>" ;
        print "  <feature enabled='" (secure_boot ? "yes" : "no") "' name='enrolled-keys'/>" ;
        print "  <feature enabled='" (secure_boot ? "yes" : "no") "' name='secure-boot'/>" ;
        print "</firmware>" ;
        nvram = nvram_path(attrs["VM_WORKING_DIR"], "_VARS")
        if(nvram != "")
        {
            print "<nvram>" nvram "</nvram>" ;
        }
    } else {
        print "<os><type>" os_type "</type>" ;
    }

    if(kernel != "")
    {
	print "<kernel>" kernel "</kernel>"
    }
    if(initrd != "")
    {
	print "<initrd>" initrd "</initrd>"
    }
    if(root != "")
    {
	print "<root>" root "</root>"
    }
    if(kern_params != "")
    {
	print "<cmdline>" kern_params "</cmdline>"
    }
    print "</os>" ;
    if(bootloader != "")
    {
	print "<bootloader>" bootloader "</bootloader>"
    }

    features = "<acpi/><apic/><pae/>"
    if(secure_boot)
    {
	features = features "<smm state='on'/>"
    }
    if(windows)
    {
	features = features "<hyperv mode='custom'><relaxed state='on'/><vapic state='on'/>" \
	    "<spinlocks state='on' retries='8191'/><vpindex state='on'/><runtime state='on'/>" \
	    "<synic state='on'/><stimer state='on'/><reset state='on'/><frequencies state='on'/></hyperv>"
    }
    print "<features>" features "</features>" ;
    if(windows)
    {
	print "<clock offset='localtime'><timer name='rtc' tickpolicy='catchup'/><timer name='pit' tickpolicy='delay'/>" \
	    "<timer name='hpet' present='no'/><timer name='hypervclock' present='yes'/></clock>" ;
    }

    # Make sure guests destroy on power off
    print "<on_poweroff>destroy</on_poweroff><on_reboot>restart</on_reboot><on_crash>restart</on_crash>" ;

    print "<devices>" ;
    print "<console type='pty'><source path='/dev/ptmx'/></console>" ;

    if(tpm)
    {
	print "<tpm model='" (q35 ? "tpm-crb" : "tpm-tis") "'><backend type='emulator' version='2.0'/></tpm>" ;
    }

    # VNC console: by default on a Unix socket only the job's user can
    # connect to (see vnc_socket_prepare); with VM_VNC_LISTEN = tcp, on
    # a loopback TCP port libvirt chooses.
    if(attrs["JobVMVNCConsole"] == "true" && tolower(attrs["VMPARAM_VNC_Listen"]) == "tcp")
    {
	print "<graphics type='vnc' port='-1' autoport='yes' listen='127.0.0.1'/>" ;
    }
    else if(attrs["JobVMVNCConsole"] == "true")
    {
	vnc_socket = vnc_socket_prepare(attrs["VM_WORKING_DIR"])
	if(vnc_socket != "")
	{
	    print "<graphics type='vnc'><listen type='socket' socket='" vnc_socket "'/></graphics>" ;
	}
    }
    if(attrs["JobVMVNCConsole"] == "true" && os_type == "hvm" && arch != "aarch64")
    {
	# An absolute pointer, so a viewer's mouse lines up with the guest's.
	# (Not on aarch64, which has no USB controller by default.)
	print "<input type='tablet' bus='usb'/>" ;
	if(windows)
	{
	    print "<video><model type='vga'/></video>" ;
	}
    }

    # Windows has no virtio network driver of its own.
    nic_model = windows ? "e1000e" : "virtio"

    # To see full input ad to script set D_FULLDEBUG
    if(attrs["JobVMNetworking"] == "true")
    {
	if(index(tolower(attrs["JobVMNetworkingType"]),"nat") != 0)
	{
	    print "<interface type='network'><source network='default'/>" ;
            if(attrs["JobVM_MACADDR"] != "")
            {
		print"<mac address='" attrs["JobVM_MACADDR"] "'/>" ;
            }
	    print "<model type='" nic_model "'/>" ;
	    print "</interface>" ;
	}
	else if(index(tolower(attrs["JobVMNetworkingType"]),"user") != 0)
	{
	    # virtio, except for Windows: e1000 + QEMU stream backend (used by passt)
	    # causes ~60s carrier detection delay before DHCP fires. virtio has no
	    # carrier detection emulation so link-up is immediate.
	    # No <alias> element: it is libvirt output-only and breaks connectivity
	    # if included in input XML.
	    print "<interface type='user'>" ;
	    print "<model type='" nic_model "'/>" ;
            if(attrs["JobVM_MACADDR"] != "")
            {
		print "<mac address='" attrs["JobVM_MACADDR"] "'/>" ;
            }
	    print "<backend type='passt'/>" ;
	    print "</interface>" ;
	}
	else
	{
	    print "<interface type='bridge'>" ;
            if(attrs["JobVM_MACADDR"] != "")
            {
		print"<mac address='" attrs["JobVM_MACADDR"] "'/>" ;
            }
	    if(attrs["VMPARAM_Bridge_Interface"] != "")
	    {
		print "<source bridge='" attrs["VMPARAM_Bridge_Interface"] "'/>" ;
	    }
	    print "<model type='" nic_model "'/>" ;
	    print "</interface>" ;
	}
    }

    
    n=split(attrs["VMPARAM_vm_Disk"], full_disk, " *, *");

    # With VMBootFrom = "cdrom", boot from the CD images first, then the
    # disks (e.g. to install an operating system from an ISO); otherwise
    # leave the boot order to libvirt, which boots from the first disk.
    boot_cd = (tolower(job_attr("VMBootFrom")) == "cdrom")
    n_cd = 0
    for ( i=1; i<=n; i++ )
    {
        if (index( full_disk[i], "iso") )
            n_cd++
    }
    cd_order = 0
    disk_order = n_cd

    for ( i=1; i<=n; i++ )
    {
        # count is used to determine if format is passed.
        p = split(full_disk[i], disk_string, ":");

        if (index( disk_string[1], "iso") )
        {
            print "<disk type='file' device='cdrom'>";
        }
        else
        {
            print "<disk type='file'>" ;
        }
        
        if ( p == 4 )
        {
            # only an issue w/qemu
            if (attrs["JobVMType"] == "kvm")
            {
                print "<driver name='qemu' type='" disk_string[4] "'/>";
            }
        }

        if ( index( disk_string[1], "/" ) == 1 )
        {
            print "<source file='" disk_string[1] "'/>" ;
        }
        else
        {
            print "<source file='" attrs["VM_WORKING_DIR"] "/" disk_string[1] "'/>" ;
        }
        # q35 has no IDE, and Windows has no SCSI driver for QEMU's
        # default controller: use SATA for those.
        bus = ""
        if((q35 && disk_string[2] ~ /^hd/) || (windows && disk_string[2] ~ /^sd/))
        {
            bus = " bus='sata'"
        }
        print "<target dev='" disk_string[2] "'" bus "/>" ;
        if (boot_cd)
        {
            print "<boot order='" (index( disk_string[1], "iso") ? ++cd_order : ++disk_order) "'/>" ;
        }
        
        if ( disk_string[3] == "r" )
        {
            print "<readonly/>"
        }

        print "</disk>" ;
    }

    # One virtiofs device per exported directory, mounted in the guest by
    # its tag.  virtiofsd runs as the job's user; guest root (or
    # VMVolumeGuestUID) reads and writes as that user.
    for(i = 0; i < vfs_count; i++)
    {
	print "<filesystem type='mount' accessmode='passthrough'>" ;
	print "<driver type='virtiofs'/>" ;
	print "<binary path='" xml_attr(vfs_binary[i]) "'/>" ;
	if(vfs_idmap_uid != "")
	{
	    print "<idmap><uid start='0' target='" vfs_idmap_uid "' count='1'/>" \
		"<gid start='0' target='" vfs_idmap_gid "' count='1'/></idmap>" ;
	}
	print "<source dir='" xml_attr(vfs_source[i]) "'/>" ;
	print "<target dir='" vfs_tag[i] "'/>" ;
	if(vfs_ro[i])
	{
	    print "<readonly/>" ;
	}
	print "</filesystem>" ;
    }

     print "</devices></domain>"

    
    exit(0);
}
