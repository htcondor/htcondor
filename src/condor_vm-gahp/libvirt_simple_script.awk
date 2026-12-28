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

    # Where VNC console sockets go when the job has no HTCondor-owned
    # directory of its own; see vnc_socket_prepare.
    vnc_root = "/run/condor-vm-vnc"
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

function vnc_fail(msg)
{
    print "VNC console disabled: " msg > "/dev/stderr"
    print "VNC console disabled: " msg >>debug_file
    return ""
}

# The directory for a VM's socket when the starter gave the job no
# directory of its own that the job cannot write: one per VM under
# vnc_root, recording the working directory it belongs to.  Returns ""
# on failure.
function vnc_fallback_dir(workdir,    d, dir)
{
    if(system("mkdir -p " shell_quote(vnc_root) " && chmod 0711 " shell_quote(vnc_root)) != 0)
	return ""

    # Remove the directories of VMs whose working directory is gone.
    # One without a record yet may belong to a VM starting right now.
    while(("ls " shell_quote(vnc_root) " 2>/dev/null" | getline d) > 0)
    {
	if(d !~ /^vm\.[A-Za-z0-9]+$/)
	    continue
	d = vnc_root "/" d
	if(system("test -s " shell_quote(d "/workdir") " && ! test -d \"$(cat " shell_quote(d "/workdir") ")\"") == 0)
	    system("rm -rf " shell_quote(d))
    }
    close("ls " shell_quote(vnc_root) " 2>/dev/null")

    dir = first_line("mktemp -d " shell_quote(vnc_root "/vm.XXXXXXXX"))
    if(dir != "")
    {
	print workdir > (dir "/workdir")
	close(dir "/workdir")
    }
    return dir
}

# Prepares the VNC console's Unix socket for the VM whose working
# directory is workdir, and returns the socket's path, or "" if the
# console cannot be offered.
#
# QEMU creates the socket as the user libvirt runs it as, in a
# root-owned directory the job cannot write.  An ACL on that directory
# lets QEMU's user create the socket, and a default ACL gives the job's
# UID, the owner of the working directory, read and write on the
# socket, and nobody else any access.  Nothing here changes the
# ownership of a path the job could have replaced.
#
# The directory is vnc/ in the HTCondor-owned htcondor/ directory
# beside the job's scratch directory (STARTER_NESTED_SCRATCH), which
# the starter removes with the rest of the job's directory.  Without
# one, it is a directory under vnc_root.
#
# The job finds the socket through two entries in its working
# directory, both written as the job's user: vnc.sock, a symbolic link
# to the socket, and vnc.sock.path, which holds the socket's absolute
# path, for when the working directory's path is too long for a Unix
# socket address.
function vnc_socket_prepare(workdir,    ids, n, uid, gid, slotdir, dir, sock, qemu, as_user)
{
    if(workdir == "")
	return vnc_fail("VM_WORKING_DIR is not set")

    n = split(first_line("stat -c '%u %g' " shell_quote(workdir) " 2>/dev/null"), ids, " ")
    uid = ids[1]
    gid = ids[2]
    if(n != 2 || uid !~ /^[0-9]+$/ || gid !~ /^[0-9]+$/ || uid == 0)
	return vnc_fail("cannot tell the job's user from the owner of " workdir)

    qemu = qemu_user()
    if(qemu !~ /^[A-Za-z0-9_][A-Za-z0-9_.-]*$/)
	return vnc_fail("cannot tell which user QEMU runs as")

    dir = ""
    slotdir = workdir
    # Use htcondor/ only if neither it nor its parent is the job's.
    if(sub(/\/scratch$/, "", slotdir) && length(slotdir "/htcondor/vnc/vnc.sock") <= 100 &&
       system("test -d " shell_quote(slotdir "/htcondor") " && ! test -L " shell_quote(slotdir "/htcondor") \
	      " && ! stat -c %u " shell_quote(slotdir) " " shell_quote(slotdir "/htcondor") \
	      " | grep -qx " shell_quote(uid)) == 0)
    {
	dir = slotdir "/htcondor/vnc"
	if(system("rm -rf " shell_quote(dir) " && mkdir " shell_quote(dir)) != 0)
	    return vnc_fail("cannot create " dir)
    }
    else
    {
	dir = vnc_fallback_dir(workdir)
	if(dir == "")
	    return vnc_fail("cannot create a directory in " vnc_root)
    }
    sock = dir "/vnc.sock"

    if(system("chmod 0711 " shell_quote(dir) " && setfacl -m " \
	      shell_quote("u:" qemu ":rwx,d:u::rw,d:u:" uid ":rw,d:g::-,d:m::rw,d:o::-") " " shell_quote(dir)) != 0)
    {
	system("rm -rf " shell_quote(dir))
	return vnc_fail("cannot set a default ACL on " dir " (is setfacl installed, and does its file system support ACLs?)")
    }

    as_user = "setpriv --reuid=" uid " --regid=" gid " --clear-groups -- "
    if(system(as_user "ln -sfn " shell_quote(sock) " " shell_quote(workdir "/vnc.sock")) != 0 ||
       system(as_user "sh -c " shell_quote("printf '%s\\n' \"$1\" > \"$2\"") " sh " \
	      shell_quote(sock) " " shell_quote(workdir "/vnc.sock.path")) != 0)
    {
	print "VNC console socket is " sock ", but it could not be published in " workdir > "/dev/stderr"
    }

    print "VNC console socket: " sock >>debug_file
    return sock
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

    if( attrs["JobVMMemory"] != "" && attrs["JobVMMemory"] != "undefined" ) {
    	print "<memory>" attrs["JobVMMemory"] * 1024 "</memory>" ;
    } else {
	    print "<memory>" attrs["RequestMemory"] * 1024 "</memory>" ;
    }

    if( attrs["JobVM_VCPUS"] != "" && attrs["JobVM_VCPUS"] != "undefined" ) {
	    print "<vcpu>" attrs["JobVM_VCPUS"] "</vcpu>" ;
    } else {
	    print "<vcpu>" attrs["RequestCpus"] "</vcpu>" ;
    }

    print "<cpu mode='host-passthrough'/>" ;

    # Aarch64 VMs must be explicitly configured with UEFI boot firmware
    if ( arch == "aarch64" ) {
        print "<os firmware='efi'><type>" os_type "</type>" ;
        print "<firmware>" ;
        print "  <feature enabled='no' name='enrolled-keys'/>" ;
        print "  <feature enabled='no' name='secure-boot'/>" ;
        print "</firmware>" ;
        print "<loader readonly='yes' type='pflash' format='qcow2'>/usr/share/edk2/aarch64/QEMU_EFI-silent-pflash.qcow2</loader>" ;
        print "<nvram template='/usr/share/edk2/aarch64/vars-template-pflash.qcow2' format='qcow2'>" attrs["VM_WORKING_DIR"] "/" attrs["VMPARAM_VM_NAME"] ".iso_VARS.qcow2</nvram>" ;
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

    # Make sure guests destroy on power off
    print "<features><acpi/><apic/><pae/></features>" ;
    print "<on_poweroff>destroy</on_poweroff><on_reboot>restart</on_reboot><on_crash>restart</on_crash>" ;

    print "<devices>" ;
    print "<console type='pty'><source path='/dev/ptmx'/></console>" ;

    # VNC console: by default on a Unix socket only the job's user can
    # connect to (see vnc_socket_prepare); with VM_VNC_LISTEN = tcp, on
    # a loopback TCP port libvirt chooses.
    if(attrs["JobVMVNCConsole"] == "true" && tolower(attrs["VMPARAM_VNC_Listen"]) == "tcp")
    {
	print "<graphics type='vnc' port='-1' autoport='yes' listen='127.0.0.1' keymap='en-us'/>" ;
    }
    else if(attrs["JobVMVNCConsole"] == "true")
    {
	vnc_socket = vnc_socket_prepare(attrs["VM_WORKING_DIR"])
	if(vnc_socket != "")
	{
	    print "<graphics type='vnc' keymap='en-us'><listen type='socket' socket='" vnc_socket "'/></graphics>" ;
	}
    }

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
	    print "<model type='virtio'/>" ;
	    print "</interface>" ;
	}
	else if(index(tolower(attrs["JobVMNetworkingType"]),"user") != 0)
	{
	    # virtio is required: e1000 + QEMU stream backend (used by passt) causes
	    # ~60s carrier detection delay before DHCP fires. virtio has no carrier
	    # detection emulation so link-up is immediate.
	    # No <alias> element: it is libvirt output-only and breaks connectivity
	    # if included in input XML.
	    print "<interface type='user'>" ;
	    print "<model type='virtio'/>" ;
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
	    print "<model type='virtio'/>" ;
	    print "</interface>" ;
	}
    }

    
    n=split(attrs["VMPARAM_vm_Disk"], full_disk, " *, *");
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
        print "<target dev='" disk_string[2] "'/>" ;
        
        if ( disk_string[3] == "r" )
        {
            print "<readonly/>"
        }

        print "</disk>" ;
    }

     print "</devices></domain>"

    
    exit(0);
}
