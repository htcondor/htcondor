/***************************************************************
 *
 * Copyright (C) 1990-2007, Condor Team, Computer Sciences Department,
 * University of Wisconsin-Madison, WI.
 * 
 * Licensed under the Apache License, Version 2.0 (the "License"); you
 * may not use this file except in compliance with the License.  You may
 * obtain a copy of the License at
 * 
 *    http://www.apache.org/licenses/LICENSE-2.0
 * 
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ***************************************************************/


#include "condor_common.h"
#include "condor_classad.h"
#include "condor_config.h"
#include "user_proc.h"
#include "starter.h"
#include "condor_attributes.h"
#include "classad_helpers.h"
#include "sig_name.h"
#include "stream_handler.h"
#include "subsystem_info.h"

#include <algorithm>

extern class Starter *starter;

const char* JOB_WRAPPER_FAILURE_FILE = ".job_wrapper_failure";

/* UserProc class implementation */

UserProc::~UserProc()
{
	if( name ) {
		free( name );
	}
	if ( m_deleteJobAd ) {
		delete JobAd;
	}
}


void
UserProc::initialize( void )
{
	JobPid = -1;
	exit_status = -1;
	requested_exit = false;
	m_proc_exited = false;
	m_deleteJobAd = false;
	job_universe = 0;  // we'll fill in a real value if we can...
	timerclear( &pid_start_time );
	timerclear( &pid_exit_time );
	timerclear( &first_start_time );
	int i;
	for(i=0;i<3;i++) {
		m_pre_defined_std_fds[i] = -1;
		m_pre_defined_std_fnames[i] = NULL;
	}
	if( JobAd ) {
		initKillSigs();
		if( ! JobAd->LookupInteger( ATTR_JOB_UNIVERSE, job_universe ) ) {
			job_universe = 0;
		}
	}
}


void
UserProc::initKillSigs( void )
{
	int sig;

	sig = findSoftKillSig( JobAd );
	if( sig >= 0 ) {
		soft_kill_sig = sig;
	} else {
		soft_kill_sig = SIGTERM;
	}

	sig = findRmKillSig( JobAd );
	if( sig >= 0 ) {
		rm_kill_sig = sig;
	} else {
		rm_kill_sig = SIGTERM;
	}

	sig = findHoldKillSig( JobAd );
	if( sig >= 0 ) {
		hold_kill_sig = sig;
	} else {
		hold_kill_sig = SIGTERM;
	}

	const char* tmp = signalName( soft_kill_sig );
	dprintf( D_FULLDEBUG, "%s KillSignal: %d (%s)\n", 
			 name ? name : "Main job", soft_kill_sig, 
			 tmp ? tmp : "Unknown" );

	tmp = signalName( rm_kill_sig );
	dprintf( D_FULLDEBUG, "%s RmKillSignal: %d (%s)\n", 
			 name ? name : "Main job", rm_kill_sig, 
			 tmp ? tmp : "Unknown" );

	tmp = signalName( hold_kill_sig );
	dprintf( D_FULLDEBUG, "%s HoldKillSignal: %d (%s)\n", 
			 name ? name : "Main job", hold_kill_sig, 
			 tmp ? tmp : "Unknown" );
}


ReapResult
UserProc::JobReaper(int pid, int status)
{
	std::string line;
	std::string error_txt;
	std::string filename;
	const char* dir = starter->GetWorkingDir(WD::OUTER);
	FILE* fp;

	dprintf( D_FULLDEBUG, "Inside UserProc::JobReaper()\n" );

	formatstr(filename, "%s%c%s", dir, DIR_DELIM_CHAR, JOB_WRAPPER_FAILURE_FILE);
	if (0 == access(filename.c_str(), F_OK)) {
		// The job wrapper failed, so read the contents of the file
		// and EXCEPT, just as is done when an executable is unable
		// to be run.  Ideally, both failure cases would propagate
		// into the job ad
		{
			// Read the job-owned file as the job owner, but restore
			// our priv before EXCEPT, which runs the starter's
			// cleanup code and never returns here.
			TemporaryPrivSentry sentry(PRIV_USER);
			fp = safe_fopen_wrapper(filename.c_str(), "r");
			if (!fp) {
				dprintf(D_ALWAYS, "Unable to open \"%s\" for reading: "
						"%s (errno %d)\n", filename.c_str(),
						strerror(errno), errno);
			} else {
				while (readLine(line, fp))
				{
					error_txt += line;
				}
				fclose(fp);
			}
		}
		trim(error_txt);
		// Do NOT pass newlines into this exception, since it ends up
		// in corrupting the job event log.
		std::replace(
		    error_txt.begin(), error_txt.end(),
		    '\n', '|'
		);
		EXCEPT("The job wrapper failed to execute the job: %s", error_txt.c_str());
	}

	if (JobPid == pid) {
		m_proc_exited = true;
		exit_status = status;
		condor_gettimestamp( pid_exit_time );

		// Let the base starter know, for file-transfer purposes, what
		// the job's exit status was (as opposed to, for instance, being
		// a script proc or a non-interactive sshd proc).
		if( name == NULL ) {
			starter->RecordJobExitStatus(status);
			return ReapResult::JobNext;
		}
		return ReapResult::JobDone;
	}
	return ReapResult::JobNotFound;
}


// construct consensus exit code for all of the tasks
// returned status will be WIFSIGNALED if any task exited by signal
// Otherwise it will be the first non-zero exit code, or zero if all tasked exited with status = 0
// return value is the number of tasks that exited on their own
// the size of the exit_codes vector (if any) will be the number of tasks attempted.
/*static*/ int
UserProc::getTasksExitStatus(std::vector<UserProc *> *proc_list, int & status, classad::ExprList * exit_codes)
{
	int exit_code = 0;
	int signal = 0;
	int completed_tasks = 0;

	// return the consensus
	for (auto *job: *proc_list) {
		if ( ! job->isTask() || job->ThisProcRunsAlongsideMainProc()) continue;
		if (WIFSIGNALED(job->exit_status)) {
			if ( ! signal) signal = job->exit_status;
		} else {
			if ( ! exit_code) exit_code = job->exit_status;
		}
		if ( ! job->m_proc_exited || WIFSIGNALED(job->exit_status)) {
			if (exit_codes) exit_codes->push_back(classad::Literal::MakeUndefined());
		} else {
			completed_tasks += 1;
			if (exit_codes) exit_codes->push_back(classad::Literal::MakeInteger(job->exit_status));
		}
	}
	status = signal ? signal : exit_code;
	return completed_tasks;
}

bool
UserProc::PublishUpdateAd( ClassAd* ad )
{
	if (JobPid >= 0) {
		ad->Assign( prefix_attr(ATTR_JOB_PID), JobPid );
	}

	timeval start_time{0,0};
	if (first_start_time.tv_sec > 0) {
		start_time = first_start_time;
		ad->Assign( prefix_attr(ATTR_JOB_START_DATE), first_start_time.tv_sec );
	} else if (pid_start_time.tv_sec > 0) {
		start_time = pid_start_time;
		ad->Assign( prefix_attr(ATTR_JOB_START_DATE), pid_start_time.tv_sec );
	}

	if (m_proc_exited) {

		double duration = -1;
		if (pid_exit_time.tv_sec > 0 && start_time.tv_sec > 0) {
			duration = timersub_double( pid_exit_time, start_time );
			if (name || finalTask()) {
				ad->Assign( prefix_attr(ATTR_JOB_DURATION), duration );
			}
		}

			/*
			  If we have the exit status, we want to parse it and set
			  some attributes which describe the status in a platform
			  independent way.  This way, we're sure we're analyzing
			  the status integer with the platform-specific macros
			  where it came from, instead of assuming that WIFEXITED()
			  and friends will work correctly on a status integer we
			  got back from a different platform.
			*/
		if( WIFSIGNALED(exit_status) ) {
			ad->Assign( prefix_attr(ATTR_ON_EXIT_BY_SIGNAL), true );
			ad->Assign( prefix_attr(ATTR_ON_EXIT_SIGNAL), WTERMSIG(exit_status) );
			std::string attrv = "died on ";
			attrv += daemonCore->GetExceptionString(WTERMSIG(exit_status));
			ad->Assign( prefix_attr(ATTR_EXIT_REASON), attrv );
		} else {
			ad->Assign( prefix_attr(ATTR_ON_EXIT_BY_SIGNAL), false );
			ad->Assign( prefix_attr(ATTR_ON_EXIT_CODE), WEXITSTATUS(exit_status) );
		}
		if (finalTask()) {
			int d_backtrace = /*finalTask() ? D_BACKTRACE : */ 0;
			dprintf(D_ZKM | d_backtrace, "UserProc::PublishUpdateAd exited=true taskid=%d %s duration=%.2f\n",
				taskid, finalTask() ? "final": "", duration);
		}
	}
	return true;
}

void
UserProc::PublishToEnv( Env* proc_env )
{
	if (m_proc_exited) {
			// TODO: what should these really be called?  use
			// myDistro?  get_mySubSystem()?  hard to say...
		std::string base("_condor_");
		if( name ) {
			base += name;
		} else {
			base += "MAINJOB";
		}
		base += '_';
		upper_case(base);
 
		std::string env_name;

		if( WIFSIGNALED(exit_status) ) {
			env_name = base;
			env_name += "EXIT_SIGNAL";
			proc_env->SetEnv( env_name, std::to_string( WTERMSIG(exit_status) ) );
		} else {
			env_name = base;
			env_name += "EXIT_CODE";
			proc_env->SetEnv( env_name, std::to_string( WEXITSTATUS(exit_status) ) );
		}
	}
}

bool
UserProc::getStdFile( std_file_type type,
                      const char* attr,
                      bool allow_dash,
                      const char* log_header,
                      int* out_fd,
                      std::string & out_name)
{
		// we're going to return true on success, false on error.
		// if we succeed, then if we have an open FD that should
		// be passed down to the job, return it in the descriptor
		// argument. otherwise, return -1 in the descriptor
		// argument and return the name of the file that should
		// be opened for the child in the name argument
	ASSERT(out_fd != NULL);
	*out_fd = -1;

	const char* filename = NULL;
	bool wants_stream = false;
	const char* stream_name = NULL;
	const char* phrase = NULL;
	bool is_output = true;
	bool is_null_file = false;

		///////////////////////////////////////////////////////
		// Initialize some settings depending on the type
		///////////////////////////////////////////////////////

	switch( type ) {
	case SFT_IN:
		is_output = false;
		phrase = "standard input";
		stream_name = "stdin";
		break;
	case SFT_OUT:
		is_output = true;
		phrase = "standard output";
		stream_name = "stdout";
		break;
	case SFT_ERR:
		is_output = true;
		phrase = "standard error";
		stream_name = "stderr";
		break;
	default:
		EXCEPT("Programmer error in getStdFile, type =%d", type);
	}

		///////////////////////////////////////////////////////
		// Figure out what we're trying to open, if anything
		///////////////////////////////////////////////////////

	if( m_pre_defined_std_fds[type] != -1 ||
		m_pre_defined_std_fnames[type] != NULL )
	{
		filename = m_pre_defined_std_fnames[type];
		*out_fd = m_pre_defined_std_fds[type];
		if( *out_fd != -1 ) {
				// we must dup() the file descriptor because our caller
				// will take ownership of it (i.e. they should close it)
			*out_fd = dup(*out_fd);
			if( *out_fd == -1 ) {
				dprintf(D_ALWAYS,"Failed to dup fd %d for %s\n",
						m_pre_defined_std_fds[type],phrase);
				return false;
			}
		}
		wants_stream = false;
	} else if( attr ) {
		filename = starter->jic->getJobStdFile( attr );
		wants_stream = starter->jic->streamStdFile( attr );
	} else {
		switch( type ) {
		case SFT_IN:
			filename = starter->jic->jobInputFilename();
			wants_stream = starter->jic->streamInput();
			break;
		case SFT_OUT:
			filename = starter->jic->jobOutputFilename();
			wants_stream = starter->jic->streamOutput();
			break;
		case SFT_ERR:
			filename = starter->jic->jobErrorFilename();
			wants_stream = starter->jic->streamError();
			break;
		}
	}

	if( ! filename && *out_fd == -1) {
			// If there's nothing specified, we always want to open
			// the system-appropriate NULL file (/dev/null or NUL).
			// Otherwise, we can mostly treat this as if the job
			// defined a real local filename.  For the few cases were
			// we have to behave differently, record it in a bool. 
		filename = NULL_FILE;
		is_null_file = true;
	}

		///////////////////////////////////////////////////////
		// Deal with special cases
		///////////////////////////////////////////////////////

		//////////////////////
		// Use streaming I/O
		//////////////////////
	if( wants_stream && ! is_null_file ) {
		StreamHandler *handler = new StreamHandler;
		if( !handler->Init(filename, stream_name, is_output, streamingOpenFlags( is_output ) ) ) {
			std::string err_msg;
			formatstr( err_msg, "unable to establish %s stream", phrase );
			starter->jic->notifyStarterError( err_msg.c_str(), true,
			    is_output ? CONDOR_HOLD_CODE::UnableToOpenOutputStream :
			                CONDOR_HOLD_CODE::UnableToOpenInputStream, 0 );
			return false;
		}
		*out_fd = handler->GetJobPipe();
		dprintf( D_ALWAYS, "%s: streaming %s remote file %s\n",
				 log_header, is_output ? "to" : "from", filename );
		return true;
	}

		////////////////////////////////////
		// Use the starter's equivalent fd
		////////////////////////////////////
	if( allow_dash && filename && (filename[0] == '-') && !filename[1] )
	{
			// use the starter's fd
		switch( type ) {
		case SFT_IN:
			*out_fd = starter->starterStdinFd();
			dprintf( D_ALWAYS, "%s: using STDIN of %s\n", log_header,
					 get_mySubSystem()->getName() );
			break;
		case SFT_OUT:
			*out_fd = starter->starterStdoutFd();
			dprintf( D_ALWAYS, "%s: using STDOUT of %s\n", log_header,
					 get_mySubSystem()->getName() );
			break;
		case SFT_ERR:
			*out_fd = starter->starterStderrFd();
			dprintf( D_ALWAYS, "%s: using STDERR of %s\n", log_header,
					 get_mySubSystem()->getName() );
			break;
		}
		return true;
	}

		///////////////////////////////////////////////////////
		// The regular case of a local file
		///////////////////////////////////////////////////////
	out_name = filename ? filename : "";
	return true;
}

#ifdef WIN32
// open a stdout/err file via the win32 api so we can open in actual append mode if needed.
static int open_stdFile_win32(const char * file, int flags, bool inheritable, DWORD & err)
{
	int fd = -1;

	// if we want Win32 file handle in append mode, we have to open the handle in a diffent file mode
	// than what the c-runtime uses:  FILE_APPEND_DATA but NOT FILE_WRITE_DATA or GENERIC_WRITE.
	// Note that we do NOT pass _O_APPEND to _open_osfhandle() since what that does in the current (broken)
	// c-runtime is tell it to call seek before every write, but you *can't* seek an append-only file...
	DWORD access_mode = GENERIC_READ;
	if (flags & _O_APPEND) {
		access_mode = FILE_APPEND_DATA; // append but not GENERIC_WRITE !!
	} else if (flags & _O_RDWR) {
		access_mode = GENERIC_READ | GENERIC_WRITE;
	} else if (flags & _O_WRONLY) {
		access_mode = GENERIC_WRITE;
	}

	// set create mode based in input flags
	DWORD create_mode = OPEN_ALWAYS;
	switch (flags & (_O_CREAT | _O_TRUNC)) {
	case 0:                 create_mode = OPEN_EXISTING; break;
	case _O_CREAT:          create_mode = OPEN_ALWAYS; break;
	case _O_TRUNC:          create_mode = TRUNCATE_EXISTING; break;
	case _O_CREAT|_O_TRUNC: create_mode = CREATE_ALWAYS; break;
	}

	// allow others unrestricted open of the file and
	// set the inherit flag, since we will want to pass this to another process.
	DWORD share_mode = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
	DWORD attrib = FILE_ATTRIBUTE_NORMAL;

	// use a security attributes structure to set the inheritable flag of the file
	SECURITY_ATTRIBUTES sa_inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, true};
	LPSECURITY_ATTRIBUTES inherit = inheritable ? &sa_inherit : nullptr;

	// TODO: consider using CreateFile3 which has FILE_FLAG_DISALLOW_PATH_REDIRECTS
	// which prevents following symbolic links, but would necessitate that we convert
	// drive letters into path prefixes ourselves.

	HANDLE hf = CreateFile(file, access_mode, share_mode, inherit, create_mode, attrib, NULL);
	if (hf == INVALID_HANDLE_VALUE) {
		fd = -1;
		err = GetLastError();
	} else {
		err = 0;
		fd = _open_osfhandle((intptr_t)hf, flags & (/*_O_APPEND | */_O_RDONLY | _O_RDWR | _O_TEXT | _O_WTEXT));
		if (fd < 0) {
			// open_osfhandle can sometimes set errno and sometimes _doserrno (i.e. GetLastError()),
			// the only non-windows error code it sets is EMFILE when the c-runtime fd table is full.
			if (errno == EMFILE) {
				err = ERROR_TOO_MANY_OPEN_FILES;
			} else {
				err = _doserrno;
				if (err == NO_ERROR) err = ERROR_INVALID_FUNCTION; // make sure we get an error code
			}
		}
	}

	return fd;
}
#endif

int
UserProc::openStdFile( std_file_type type,
                       const char* attr,
                       bool allow_dash,
                       const char* log_header)
{
		// most of the work gets done by our helper, getStdFile
	int fd;
	std::string filename;
	if (!getStdFile(type,
	                attr,
	                allow_dash,
	                log_header,
	                &fd,
	                filename))
	{
		return -1;
	}

		// if getStdFile came back with an FD, just return it
	if (fd != -1) {
		return fd;
	}

		// otherwise, we need to perform an open on the name
		// we got back
	bool is_output = (type != SFT_IN);
#ifdef WIN32
	// FDs that we want to pass to child processes have to be opened using Win32 API
	// and not the c-runtime (in particular for O_APPEND). so we call a function
	// here that does a W32 open, then wraps a c-runtime fd around it.
	// Closing the fd will close the Win32 handle. We want Win32 inheritable handles
	// here although daemonCore will can also add that when we try and pass them to a child process.
	DWORD open_err = 0;
	int flags = O_RDONLY | O_LARGEFILE; // LARGEFILE is a noop on windows
	if (is_output) { flags = outputOpenFlags(); }
	if (filename == NULL_FILE) { flags &= ~_O_TRUNC; } // can't truncate NUL
	const bool Inheritable = true; // inheritable by child processes
	fd = open_stdFile_win32(filename.c_str(), flags, Inheritable, open_err);
#else // ! WIN32
	if( is_output ) {
		int flags = outputOpenFlags();

#ifdef LINUX
		if (param_boolean("LIGO_NFS_SERVER_HACKS", false)) {
			int r = chmod(filename.c_str(), 0664);
			if (r < 0) {
				dprintf(D_FULLDEBUG, "LIGO_NFS_SERVER_HACKS: chmod failed (%d) with errno %d\n", r, errno);
			}
		}
#endif
		fd = safe_open_wrapper_follow( filename.c_str(), flags, 0666 );
		if( fd < 0 ) {
				// if failed, try again without O_TRUNC
			flags &= ~O_TRUNC;
			fd = safe_open_wrapper_follow( filename.c_str(), flags, 0666 );
		}
	} else {
		fd = safe_open_wrapper_follow( filename.c_str(), O_RDONLY | O_LARGEFILE );
	}
#endif // ! WIN32

	if( fd < 0 ) {
	#ifdef WIN32
		const char * errno_str = GetLastErrorString(open_err);
		// Win32 has richer error codes, conversion to errno would loose information
		// and be confusing on Windows only pools, so return Win32 codes.
		// Note this ends up as the hold subcode.
		// Conveniently ERROR_FILE_NOT_FOUND == ENOENT
		// Windows also has ERROR_PATH_NOT_FOUND (which == 3 == ESRCH)
		// Sadly ERROR_ACCESS_DENIED == 5 has value of EIO and not EACCES
		// Also sadly EACCES has the same value as ERROR_INVALID_DATA.
		int hold_subcode = open_err;
	#else
		int hold_subcode = errno;
		const char * errno_str = strerror( errno );
	#endif
		std::string err_msg;
		const char* phrase;
		if (type == SFT_IN) {
			phrase = "standard input";
		}
		else if (type == SFT_OUT) {
			phrase = "standard output";
		}
		else {
			phrase = "standard error";
		}
		formatstr(err_msg, "Failed to open '%s' as %s: %s", filename.c_str(), phrase, errno_str);
	#ifdef WIN32
		formatstr_cat(err_msg, " (error %u)", open_err);
	#else
		formatstr_cat(err_msg, " (errno %d)", hold_subcode);
	#endif
		dprintf( D_ALWAYS, "%s\n", err_msg.c_str() );
		starter->jic->notifyStarterError( err_msg.c_str(), true,
		  is_output ? CONDOR_HOLD_CODE::UnableToOpenOutput :
		              CONDOR_HOLD_CODE::UnableToOpenInput,
		  hold_subcode );
		return -1;
	}
	dprintf( (filename == NULL_FILE) ? D_FULLDEBUG : D_ALWAYS,
	         "%s: %s\n", log_header, filename.c_str() );
	return fd;
}

void
UserProc::SetStdFiles(const int std_fds[], char const *std_fnames[])
{
		// store the pre-defined std files for use by getStdFile()
	int i;
	for(i=0;i<3;i++) {
		m_pre_defined_std_fds[i] = std_fds[i];
		m_pre_defined_std_fname_buf[i] = std_fnames[i];
		m_pre_defined_std_fnames[i] = std_fnames[i] ? m_pre_defined_std_fname_buf[i].c_str() : NULL;
	}
}

bool
UserProc::ThisProcRunsAlongsideMainProc()
{
	return false;
}

char const *
UserProc::getArgv0()
{
	return 0;
}
