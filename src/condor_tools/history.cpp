/***************************************************************
 *
 * Copyright (C) 1990-2025, Condor Team, Computer Sciences Department,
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
#include "condor_config.h"
#include "condor_classad.h"
#include "condor_debug.h"
#include "condor_attributes.h"
#include "condor_distribution.h"
#include "condor_environ.h"
#include "dc_collector.h"
#include "dc_schedd.h"
#include "internet.h"
#include "print_wrapped_text.h"
#include "metric_units.h"
#include "ad_printmask.h"
#include "directory.h"
#include "iso_dates.h"
#include "basename.h" // for condor_dirname
#include "match_prefix.h"
#include "subsystem_info.h"
#include "historyFileFinder.h"
#include "condor_id.h"
#include "userlog_to_classads.h"
#include "setenv.h"
#include "condor_daemon_core.h" // for extractInheritedSocks
#include "console-utils.h"
#include <algorithm> //for std::reverse
#include <charconv> // for std::from_chars
#include <utility> // for std::move
#include <map>
#include <tuple>
#include <chrono>

#include "classad_helpers.h"
#include "history_utils.h"
#include "archive_reader.h"
#include "librarian_client.h"
#include <fcntl.h>  // for O_BINARY

void Usage(const char* name, int iExitCode=1);

void Usage(const char* name, int iExitCode) 
{
	printf ("Usage: %s [source] [restriction-list] [options]\n"
		"\n   where [source] is one of\n"
		"\t-file <file>\t\tRead history data from specified file\n"
		"\t-search <path>\t\tRead history data from all matching HTCondor time rotated files\n"
		"\t-local\t\t\tRead history data from the configured files\n"
		"\t-schedd\t\t\tRead history data from Schedd (default)"
		"\t-startd\t\t\tRead history data for the Startd\n"
		"\t-epochs\t\t\tRead epoch (per job run instance) history data\n"
		"\t-transfer-history\tRead historical transfer ClassAds from the epoch history\n"
		"\t-daemon\t\t\tRead historical Daemon ClassAds. Note: Only contains Schedd Ads currently\n"
		"\t-userlog <file>\t\tRead job data specified userlog file\n"
		"\t-directory\t\tRead history data from per job epoch history directory"
		"\t-name <schedd-name>\tRemote schedd to read from\n"
		"\t-pool <collector-name>\tPool remote schedd lives in.\n"
		"   If neither -file, -local, -userlog, nor -name is specified, then the\n"
		"   schedd identified by SCHEDD_HOST or SCHEDD_NAME is located (as\n"
		"   condor_q and condor_submit do).  If that schedd is on another host it\n"
		"   is queried remotely; otherwise, or if no schedd can be located, the\n"
		"   local history file(s) are read.\n"
		"\n   and [restriction-list] is one or more of\n"
		"\t<cluster>\t\tGet information about specific cluster\n"
		"\t<cluster>.<proc>\tGet information about specific job\n"
		"\t<owner>\t\t\tInformation about jobs owned by <owner>\n"
		"\t-dagid <id>\t\tInformation about jobs whose DAGManJobId is <id>\n"
		"\t-batchid <id>\t\tInformation about jobs whose JobBatchId is <id>\n"
		"\t-batchname <name>\tInformation about jobs whose JobBatchName is <name>\n"
		"\t-constraint <expr>\tInformation about jobs matching <expr>\n"
		"\t-scanlimit <num>\tStop scanning when <num> jobs have been read\n"
		"\t-timeout <seconds>\tStop the query after <seconds>; results may be incomplete\n"
		"\t-since <jobid>|<expr>\tStop scanning when <expr> is true or <jobid> is read\n"
		"\t-completedsince <time>\tDisplay jobs completed on/after time\n"
		"\n   and [options] are one or more of\n"
		"\t-help\t\t\tDisplay this screen\n"
		"\t-backwards\t\tList jobs in reverse chronological order\n"
		"\t-forwards\t\tList jobs in chronological order\n"
	//	"\t-inherit\t\tWrite results to a socket inherited from parent\n" // for use only by schedd when invoking HISTORY_HELPER
	//  "\t-stream-results\tWrite an EOM into the socket after each result\n" // for use only by schedd when invoking HISTORY_HELPER
		"\t-limit <number>\t\tLimit the number of jobs displayed\n"
		"\t-match <number>\t\tOld name for -limit\n"
		"\t-long\t\t\tDisplay entire classads\n"
		"\t-xml\t\t\tDisplay classads in XML format\n"
		"\t-json\t\t\tDisplay classads in JSON format\n"
		"\t-jsonl\t\t\tDisplay classads in JSON-Lines format: one ad per line\n"
		"\t-attributes <attr-list>\tDisplay only the given attributes\n"
		"\t-wide[:<width>]\t\tDon't truncate fields to fit into 80 columns\n"
		"\t-format <fmt> <attr>\tDisplay attr using printf formatting\n"
		"\t-autoformat[:jlhVr,tng] <attr> [<attr2> [...]]\n"
		"\t-af[:jlhVr,tng] <attr> [attr2 [...]]\n"
		"\t    Print attr(s) with automatic formatting\n"
		"\t    the [jlhVr,tng] options modify the formatting\n"
		"\t        j   display Job Id\n"
		"\t        l   attribute labels\n"
		"\t        h   attribute column headings\n"
		"\t        V   %%V formatting (string values are quoted)\n"
		"\t        r   %%r formatting (raw/unparsed values)\n"
		"\t        ,   comma after each value\n"
		"\t        t   tab before each value (default is space)\n"
		"\t        n   newline after each value\n"
		"\t        g   newline between ClassAds, no space before values\n"
		"\t    use -af:h to get tabular values with headings\n"
		"\t    use -af:lrng to get -long equivalent format\n"
		"\t-print-format <file>\tUse <file> to specify the attributes and formatting\n"
		"\t-extract <file>\t\tCopy historical ClassAd entries into the specified file\n"
		"\t-no-librarian\t\tDisable librarian index lookups\n"
		, name);
  exit(iExitCode);
}

static void readHistoryRemote(classad::ExprTree *constraintExpr, std::string subsys, bool want_startd, bool read_dir, bool no_librarian, Daemon& daemon);
static void readHistoryFromFiles(const char* matchFileName, const char* constraint, ExprTree *constraintExpr);
static void readHistoryFromDirectory(const char* searchDirectory, const char* constraint, ExprTree *constraintExpr);
static void readHistoryFromSingleFile(bool fileisuserlog, const char *JobHistoryFileName, const char* constraint, ExprTree *constraintExpr);
static void readHistoryFromFileEx(const char *JobHistoryFileName, const char* constraint, ExprTree *constraintExpr, bool read_backwards);
static bool readHistoryFromLibrarian(const char* search_path, const char* constraint, ExprTree *constraintExpr);
static void printJobAds(std::vector<ClassAd*> & jobs);
static void printJob(ClassAd & ad);

static int set_print_mask_from_stream(AttrListPrintMask & print_mask, std::string & constraint, classad::References & attrs, const char * streamid, bool is_filename);
static int getDisplayWidth();
//------------------------------------------------------------------------
// Default historical ClassAd record formats and necessary attribute projections

const char * const defaultJob_PrintFormat = "SELECT\n"
"ClusterId         AS ' ID         '  WIDTH AUTO PRINTAS JOB_ID\n"
"Owner             AS OWNER           WIDTH  -14 PRINTAS OWNER OR ??\n"
"QDate             AS '  SUBMITTED'   WIDTH   11 PRINTAS QDATE OR ??\n"
"RemoteWallClockTime ?:(RemoteUserCpu?:0) AS '  RUN_TIME  ' WIDTH 12 PRINTF %T\n"
"JobStatus         AS ST                         PRINTAS JOB_STATUS\n"
"CompletionDate    AS '  COMPLETED'   WIDTH   11 PRINTAS QDATE\n"
"Cmd               AS CMD             WIDTH    0 PRINTAS JOB_DESCRIPTION\n"
"SUMMARY NONE\n";

const char* const defaultScheddAd_PrintFormat = "SELECT\n"
"RecordWriteDate  AS 'TIMESTAMP  ' WIDTH -11 PRINTAS QDATE OR ??\n"
"RecentDaemonCoreDutyCycle?:0 * 100 AS DUTY_CYCLE  PRINTF '%7.2f%%'\n"
"TotalRunningJobs AS RunningJobs  PRINTF %11d\n"
"TotalIdleJobs    AS '  IdleJobs' PRINTF %10d\n"
"TotalHeldJobs    AS '  HeldJobs' PRINTF %10d\n"
"TransferQueueNumDownloading        AS 'Download'  PRINTF %8d\n"
"TransferQueueNumWaitingToDownload  AS    Waiting  PRINTF %7d\n"
"FileTransferMBWaitingToDownload    AS  WaitingMB  PRINTF %9.2f\n"
"TransferQueueNumUploading          AS '  Upload'  PRINTF %8d\n"
"TransferQueueNumWaitingToUpload    AS    Waiting  PRINTF %7d\n"
"FileTransferMBWaitingToUpload      AS  WaitingMB  PRINTF %9.2f\n"
"SUMMARY NONE\n";

//------------------------------------------------------------------------
//Structure to hold info needed for ending search once all matches are found
struct ClusterMatchInfo {
	time_t QDate = -1; //QDate of cluster (same for all procs) to be compared against CompletionDate
	JOB_ID_KEY jid;    //Cluster & Proc info for job
	int numProcs = -1; //TotalSubmitProcs of cluster (same for all procs) to be counted for found cluster procs
	bool isDoneMatching = false;
};
// What kind of source file we are reading ads from
enum HistoryRecordSource {
	HRS_AUTO = -1,          //Base value if not overwritten will default to schedd or startd history
	HRS_SCHEDD_JOB_HIST,    //Standard job history from Schedd
	HRS_STARTD_HIST,        //Standard job history from a startd
	HRS_JOB_EPOCH,          //Job Epoch (run instance) history
	HRS_DAEMON_HIST,        //Historical daemon ads (note currently only Schedd)
};

//Source information: Holds Source knob in above enum order
static const char* source_knobs[] = {
	"HISTORY",
	"STARTD_HISTORY",
	"JOB_EPOCH_HISTORY",
	"DAEMON_HISTORY",
};

//------------------------------------------------------------------------
static  bool longformat=false;
static  bool diagnostic = false;
static  bool use_xml=false;
static  bool use_json = false;
static  bool use_json_lines = false;
static  bool wide_format=false;
static  int  wide_format_width = 0;
static  bool customFormat=false;
static  bool disable_user_print_files=false;
static  bool backwards=true;
static  AttrListPrintMask mask;
// Tolerance for clock skew between the times individual history records were written
static const time_t HISTORY_WRITE_DATE_SLOP_SECS = 5;
static int cluster=-1, proc=-1;
static int matchCount = 0, adCount = 0;
static int printCount = 0;
static int specifiedMatch = -1, maxAds = -1;
static std::string g_name, g_pool;
static Stream* socks[2] = { NULL, NULL };
static bool writetosocket = false;
static bool streamresults = false;
static bool streamresults_specified = false; // set to true if -stream-results:<bool> argument is supplied
static int writetosocket_failcount = 0;
static bool abort_transfer = false;
// -timeout <seconds>: wall clock limit on the whole query; 0 means no limit.
// queryDeadline is only meaningful when queryTimeout > 0.
static int queryTimeout = 0;
static std::chrono::steady_clock::time_point queryDeadline;
static bool timedOut = false; // query stopped early at its time limit: results are incomplete
// Exit code when the query timed out and the displayed results are incomplete
static const int EXIT_QUERY_TIMED_OUT = 124;
// How long past -timeout a remote client waits for the daemon to end the query itself
static const int REMOTE_TIMEOUT_GRACE_SECS = 5;
static classad::References projection;
static ExprTree *sinceExpr = NULL;
static bool want_startd_history = false;
static bool usedLibrarian = false; // query answered from the librarian index (reported to remote clients)
static bool delete_epoch_ads = false;
static std::deque<ClusterMatchInfo> jobIdFilterInfo;
static std::deque<std::string> ownersList;
static std::deque<std::string> batchNameList;
static std::deque<std::string> batchIdList;
static std::deque<int> dagIdList;

// True once the -timeout deadline has passed (and stays true): the scan should stop
static bool deadlinePassed() {
	if ( ! timedOut && queryTimeout > 0 && std::chrono::steady_clock::now() >= queryDeadline) {
		timedOut = true;
	}
	return timedOut;
}

// Seconds a remote client should keep waiting for the daemon: until the -timeout
// deadline plus a grace period. Zero or less means the client should give up.
static time_t remoteSecondsLeft() {
	auto hard_deadline = queryDeadline + std::chrono::seconds(REMOTE_TIMEOUT_GRACE_SECS);
	return std::chrono::ceil<std::chrono::seconds>(hard_deadline - std::chrono::steady_clock::now()).count();
}

// True if the restriction list has DAGMan job ID, batch ID, or batch name terms
static bool hasDagBatchSearch() {
	return ! dagIdList.empty() || ! batchIdList.empty() || ! batchNameList.empty();
}

// True if the restriction list has terms (owner, DAGMan job ID, batch ID, batch name)
// that can match jobs outside the requested clusters, so finding every requested
// cluster/cluster.proc is not a reason to stop searching.
static bool hasNonJobIdSearch() {
	return ! ownersList.empty() || hasDagBatchSearch();
}

// True if the whole argument is a job id. Anything else (i.e. "1abc") is not
// a job id. The argument must start with a digit because StrIsProcId skips
// leading whitespace and signs.
static bool isJobIdArg(const char *arg, PROC_ID &jid) {
	if ( ! isdigit(static_cast<unsigned char>(*arg))) { return false; }
	const char *pend = nullptr;
	return StrIsProcId(arg, jid.cluster, jid.proc, &pend) && ! *pend;
}

static std::set<std::string> filterAdTypes; // Allow filter of Ad types specified in history banner (different from MyType)
static HistoryRecordSource recordSrc = HRS_AUTO;
static std::set<std::string> ALL_XFER_TYPES = {"INPUT", "OUTPUT", "CHECKPOINT"};

static std::deque<std::string> historyCopyAds;
static const char* extractionFile = nullptr;
static FILE* extractionFP = nullptr;

int getInheritedSocks(Stream* socks[], size_t cMaxSocks, pid_t & ppid)
{
	const char *envName = ENV_CONDOR_INHERIT;
	const char *inherit = GetEnv(envName);

	dprintf(D_FULLDEBUG, "condor_history: getInheritedSocks from %s is '%s'\n", envName, inherit ? inherit : "NULL");

	if ( ! inherit || ! inherit[0]) {
		socks[0] = NULL;
		return 0;
	}

	std::string psinful;
	std::vector<std::string> remaining_items; // for the remainder which we expect to be empty.
	int cSocks = extractInheritedSocks(inherit, ppid, psinful, socks, (int)cMaxSocks, remaining_items);
	UnsetEnv(envName); // prevent this from being passed on to children.
	return cSocks;
}

//Condense the match filter info based on jid information to the minimal checks we need
static void condenseJobFilterList(bool sort = false) {
	if (sort) {
		//Sort info by jid from lowest to highest (Note: Just clusters will be first with JID = X.-1)
		std::sort(jobIdFilterInfo.begin(),jobIdFilterInfo.end(),
				  [](const ClusterMatchInfo& left, const ClusterMatchInfo& right) { return left.jid < right.jid; });
		//Here we check for a cluster search and any following cluster.proc searches with the same ClusterId
		int searchCluster = -1;
		for(auto& item : jobIdFilterInfo) {
			//If search cluster = curr filter items cluster and a procid is set then mark as done
			if (searchCluster == item.jid.cluster) {
				if (item.jid.proc >= 0) {
					item.isDoneMatching = true;
				}
			} else if (item.jid.proc < 0) { //New clusterid check if ther is no proc (just cluster match)
				searchCluster = item.jid.cluster;
			}
		}
	}

	// Erase JobId filters that are completed (All possible Cluster.Procs found)
	std::erase_if(jobIdFilterInfo, [](const ClusterMatchInfo& inf){ return inf.isDoneMatching; });
}

//Use passed info to determine if we can set a record source: do so then return or error out
static void SetRecordSource(HistoryRecordSource src, const char* curr_flag, const char* new_flag) {
	ASSERT(src != HRS_AUTO); //Dont set source to AUTO
	//Check if we have already set a source with a flag
	if (curr_flag && recordSrc != src) {
		fprintf(stderr, "Error: %s can not be used in association with %s.\n", curr_flag, new_flag);
		exit(1);
	} else if (recordSrc == src) { return; }
	//check to make sure recordSrc isn't pre set
	if (recordSrc == HRS_AUTO) {
		recordSrc = src;
		return;
	}
	//Something is wrong at this point no previous user setting of source
	//but source enum is set to a value already (future proofing)
	fprintf(stderr,"Error: Failed to set history record source with %s flag.\n", new_flag);
	exit(1);
}

int
main(int argc, const char* argv[])
{
  const char *owner=NULL;
  bool readfromfile = true;
  bool fileisuserlog = false;
  bool dash_local = false; // set if -local is passed
  bool readFromDir = false;

  const char* JobHistoryFileName=NULL;
  const char* searchPath=NULL;
  const char* setRecordSrcFlag=NULL;
  const char * pcolon=NULL;
  std::string subsys;
  auto_free_ptr matchFileName;
  auto_free_ptr searchDirectory;

  bool hasSince = false;
  bool hasForwards = false;
  bool noLibrarian = false;
  bool transferAds = false;
  bool limitSet = false;

  GenericQuery constraint; // used to build a complex constraint.
  ExprTree *constraintExpr=NULL;

  std::string tmp;

  int i;

  set_priv_initialize(); // allow uid switching if root
  config();

  // Whether to read the local history file(s) versus querying a schedd is
  // decided below.  Flags like -file/-userlog/-local force local reading and
  // -name/-pool force a remote query; those set source_is_explicit so we skip
  // the automatic local-vs-remote detection done after argument parsing.
  bool source_is_explicit = false;

  for(i=1; i<argc; i++) {
    if (is_dash_arg_prefix(argv[i],"long",1)) {
      longformat=TRUE;   
    }
    
    else if (is_dash_arg_prefix(argv[i],"xml",3)) {
		use_xml = true;	
		longformat = true;
	}
    
    else if (is_dash_arg_prefix(argv[i],"jsonl",5)) {
		use_json_lines = true;
		longformat = true;
	}

    else if (is_dash_arg_prefix(argv[i],"json",4)) {
		use_json = true;
		longformat = true;
	}

    else if (is_dash_arg_prefix(argv[i],"backwards",1)) {
        backwards=TRUE;
    }

	// must be at least -forw to avoid conflict with -f (for file) and -format
    else if (is_dash_arg_prefix(argv[i],"nobackwards",3) ||
			 is_dash_arg_prefix(argv[i],"forwards",4)) {
		if ( hasSince ) {
			fprintf(stderr,
				"Error: Argument -forwards cannot be combined with -since.\n");
			exit(1);
		}
		backwards=FALSE;
		hasForwards = true;
	}

    else if (is_dash_arg_colon_prefix(argv[i],"wide", &pcolon, 1)) {
        wide_format=TRUE;
        if (pcolon) {
            wide_format_width = atoi(++pcolon);
            if ( ! mask.IsEmpty()) mask.SetOverallWidth(getDisplayWidth()-1);
            if (wide_format_width <= 80) wide_format = FALSE;
        }
    }

    else if (is_dash_arg_prefix(argv[i],"match",1) || is_dash_arg_prefix(argv[i],"limit",3)) {
        i++;
        if (argc <= i) {
            fprintf(stderr,
                    "Error: Argument -match requires a number value as a parameter.\n");
            exit(1);
        }
        specifiedMatch = atoi(argv[i]);
        limitSet = true;
    }

    else if (is_dash_arg_prefix(argv[i],"scanlimit",4)) {
        i++;
        if (argc <= i) {
            fprintf(stderr,
                    "Error: Argument %s requires a number value  as a parameter.\n", argv[i]);
            exit(1);
        }
        maxAds = atoi(argv[i]);
    }

    else if (is_dash_arg_prefix(argv[i],"timeout",4)) {
        i++;
        // Whole argument must be a non-negative int (from_chars also rejects overflow)
        int secs = -1;
        bool valid = false;
        if (argc > i) {
            const char *arg_end = argv[i] + strlen(argv[i]);
            auto [ptr, ec] = std::from_chars(argv[i], arg_end, secs);
            valid = ec == std::errc() && ptr == arg_end && secs >= 0;
        }
        if ( ! valid) {
            fprintf(stderr,
                    "Error: Argument -timeout requires a non-negative number of seconds as a parameter.\n");
            exit(1);
        }
        queryTimeout = secs;
        queryDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(secs);
    }

    else if (is_dash_arg_prefix(argv[i],"file",2)) {
		if (i+1==argc || JobHistoryFileName) break;
		i++;
		JobHistoryFileName=argv[i];
		readfromfile = true;
		source_is_explicit = true;
    }
	else if (is_dash_arg_prefix(argv[i],"userlog",1)) {
		if (i+1==argc || JobHistoryFileName) break;
		i++;
		JobHistoryFileName=argv[i];
		readfromfile = true;
		source_is_explicit = true;
		fileisuserlog = true;
	}
	else if (is_dash_arg_prefix(argv[i],"local",2)) {
		// -local overrides the existance of SCHEDD_HOST/SCHEDD_NAME and forces a local query
		if ( ! g_name.empty()) {
			fprintf(stderr, "Error: Arguments -local and -name cannot be used together\n");
			exit(1);
		}
		readfromfile = true;
		source_is_explicit = true;
		dash_local = true;
	}
	else if (is_dash_arg_prefix(argv[i],"startd",3)) {
		// causes "STARTD_HISTORY" to be queried, rather than "HISTORY"
		want_startd_history = true;
		SetRecordSource(HRS_STARTD_HIST, setRecordSrcFlag, "-startd");
		setRecordSrcFlag = argv[i];
	}
	else if (is_dash_arg_prefix(argv[i],"schedd",3)) {
		// causes "HISTORY" to be queried, this is the default
		want_startd_history = false;
		SetRecordSource(HRS_SCHEDD_JOB_HIST, setRecordSrcFlag, "-schedd");
		setRecordSrcFlag = argv[i];
	}
	else if (is_dash_arg_colon_prefix(argv[i],"stream-results", &pcolon, 6)) { // Purposefully undocumented (used by history helper)
		streamresults = true;
		streamresults_specified = true;
		if (pcolon) {
			// permit optional -stream:false argument to force streaming off, but default to on unless it parses as a bool.
			++pcolon;
			if ( ! string_is_boolean_param(pcolon, streamresults)) {
				streamresults = true;
			}
		}
	}
	else if (is_dash_arg_prefix(argv[i],"inherit",-1)) { // Purposefully undocumented (used by history helper)

		// Start writing to the ToolLog
		dprintf_config("Tool");

		if (IsFulldebug(D_ALWAYS)) {
			std::string myargs;
			for (int ii = 0; ii < argc; ++ii) { formatstr_cat(myargs, "[%d]%s ", ii, argv[ii]); }
			dprintf(D_FULLDEBUG, "args: %s\n", myargs.c_str());
		}

		pid_t ppid;
		if ( ! getInheritedSocks(socks, COUNTOF(socks), ppid)) {
			fprintf(stderr, "could not parse inherited sockets from environment\n");
			exit(1);
		}
		if ( ! socks[0] || socks[0]->type() != Stream::reli_sock) {
			fprintf(stderr, "first inherited socket is not a ReliSock, aborting\n");
			exit(1);
		}
		readfromfile = true;
		source_is_explicit = true;
		writetosocket = true;
		backwards = true;
		longformat = true;
	}
	else if (is_dash_arg_prefix(argv[i],"attributes",2)) {
		if (argc <= i+1 || *(argv[i+1]) == '-') {
			fprintf(stderr, "Error: Argument -attributes must be followed by a list of attributes\n");
			exit(1);
		}
		i++;
		projection = SplitAttrNames(argv[i]);
	}
    else if (is_dash_arg_prefix(argv[i],"help",1)) {
		Usage(argv[0],0);
    }
    else if (is_dash_arg_prefix(argv[i],"format",1)) {
		if (argc <= i + 2) {
			fprintf(stderr,
					"Error: Argument -format requires a spec and "
					"classad attribute name as parameters.\n");
			fprintf(stderr,
					"\t\te.g. condor_history -format '%%d' ClusterId\n");
			exit(1);
		}
		mask.registerFormatF(argv[i + 1], argv[i + 2], FormatOptionNoTruncate);
		customFormat = true;
		i += 2;
    }
	else if (*(argv[i]) == '-' && 
				(is_arg_colon_prefix(argv[i]+1,"af", &pcolon, 2) ||
				 is_arg_colon_prefix(argv[i]+1,"autoformat", &pcolon, 5))) {
		// make sure we have at least one argument to autoformat
		if (argc <= i+1 || *(argv[i+1]) == '-') {
			fprintf (stderr, "Error: Argument %s requires at least one attribute parameter\n", argv[i]);
			fprintf(stderr, "\t\te.g. condor_history %s ClusterId\n", argv[i]);
			exit(1);
		}
		if (pcolon) ++pcolon; // if there are options, skip over the colon to the options.
		classad::References refs;
		int ixNext = parse_autoformat_args(argc, argv, i+1, pcolon, mask, refs, diagnostic);
		if (ixNext < 0) {
			fprintf(stderr, "Error: invalid expression : %s\n", argv[-ixNext]);
			exit(1);
		}
		projection.insert(refs.begin(), refs.end());
		if (ixNext > i)
			i = ixNext-1;
		customFormat = true;
	}
	else if (is_dash_arg_colon_prefix(argv[i], "print-format", &pcolon, 2)) {
		if ( (argc <= i+1)  || (*(argv[i+1]) == '-' && (argv[i+1])[1] != 0)) {
			fprintf( stderr, "Error: Argument -print-format requires a filename argument\n");
			exit( 1 );
		}
		// hack allow -pr ! to disable use of user-default print format files.
		if (MATCH == strcmp(argv[i+1], "!")) {
			++i;
			disable_user_print_files = true;
			continue;
		}
		if ( ! wide_format) mask.SetOverallWidth(getDisplayWidth()-1);
		customFormat = true;
		++i;
		std::string where_expr;
		if (set_print_mask_from_stream(mask, where_expr, projection, argv[i], true) < 0) {
			fprintf(stderr, "Error: cannot execute print-format file %s\n", argv[i]);
			exit (1);
		}
		if ( ! where_expr.empty()) {
			constraint.addCustomAND(where_expr.c_str());
		}
	}
	else if (is_dash_arg_colon_prefix(argv[i], "daemon", &pcolon, 3)) {
		SetRecordSource(HRS_DAEMON_HIST, setRecordSrcFlag, "-daemon");
		setRecordSrcFlag = argv[i];
		searchDirectory.clear();
		matchFileName.clear();

		// Allow -daemon:<subsys> for future queries
		if (pcolon) { ++pcolon; }

		// Default to querying Schedd history
		std::string daemon = (pcolon && *pcolon != '\0') ? pcolon : "schedd";
		upper_case(daemon);

		std::string knob;
		formatstr(knob, "%s_DAEMON_HISTORY", daemon.c_str());

		matchFileName.set(param(knob.c_str()));
		if ( ! matchFileName) {
			fprintf(stderr, "Error: No daemon history to read: %s undefined\n", knob.c_str());
			exit(1);
		}

		filterAdTypes.clear();
		filterAdTypes.insert(daemon);

		// For remote queries
		subsys = daemon;
	}
	else if (is_dash_arg_colon_prefix(argv[i], "epochs", &pcolon, 2)) {
		SetRecordSource(HRS_JOB_EPOCH, setRecordSrcFlag, "-epochs");
		setRecordSrcFlag = argv[i];
		searchDirectory.clear();
		matchFileName.clear();
		//Get aggregate epoch history file
		matchFileName.set(param("JOB_EPOCH_HISTORY"));
		//Get epoch directory
		searchDirectory.set(param("JOB_EPOCH_HISTORY_DIR"));
		if (!matchFileName && !searchDirectory) {
			fprintf( stderr, "Error: No Job Run Instance recordings to read.\n");
			exit(1);
		}
		//Check for :d option (Only applies for epoch dir files)
		while ( pcolon && *pcolon != '\0' ) {
			++pcolon;
			if ( *pcolon == 'd' || *pcolon == 'D' ) { delete_epoch_ads = true; break; }
		}
	}
	else if (is_dash_arg_colon_prefix(argv[i], "transfer-history", &pcolon, 2)) {
		SetRecordSource(HRS_JOB_EPOCH, setRecordSrcFlag, "-transfer-history");
		setRecordSrcFlag = argv[i];
		searchDirectory.clear();
		matchFileName.clear();
		//Get aggregate epoch history file
		matchFileName.set(param("JOB_EPOCH_HISTORY"));
		transferAds = true;
		if ( ! matchFileName) {
			fprintf(stderr, "Error: Job Epoch History file is not configured");
		}

		filterAdTypes.clear();
		if (pcolon) {
			pcolon++; // Increment past actual colon
			while ( pcolon && *pcolon != '\0' ) {
				if ( *pcolon == 'i' || *pcolon == 'I' ) { filterAdTypes.insert("INPUT"); }
				else if ( *pcolon == 'o' || *pcolon == 'O' ) { filterAdTypes.insert("OUTPUT"); }
				else if ( *pcolon == 'c' || *pcolon == 'C' ) { filterAdTypes.insert("CHECKPOINT"); }
				else {
					fprintf(stderr, "Error: Unknown -transfer-history extra attribute '%c'\n", *pcolon);
					exit(1);
				}
				++pcolon;
			}
		} else {
			filterAdTypes.merge(ALL_XFER_TYPES);
		}
	}
	else if (is_dash_arg_prefix(argv[i], "type", 2)) { // Purposefully undocumented (Intended internal use)
		if (argc <= i+1 || *(argv[i+1]) == '-') {
			fprintf(stderr, "Error: Argument %s requires another parameter\n", argv[i]);
			exit(1);
		}
		++i; // Claim the next argument for this option even if we don't use it
		// Process passed Filter Ad Types if 'ALL' has not been specified
		if ( ! filterAdTypes.contains("ALL")) {
			StringTokenIterator adTypes(argv[i]);
			for (auto type : adTypes) {
				upper_case(type);
				if (type == "ALL") {
					// 'ALL' will not filter out any ad types so add to set and break
					filterAdTypes.insert(type);
					break;
				} else if (type == "TRANSFER") {
					// Special handling to specify Plugin Transfer return ads
					filterAdTypes.merge(ALL_XFER_TYPES);
				} else { // Insert specified type
					filterAdTypes.insert(type);
				}
			}
		}
	}
	else if (is_dash_arg_prefix(argv[i],"directory",3)) {
		readFromDir = true;
	}
	else if (is_dash_arg_prefix(argv[i],"search",3)) {
		if (argc <= i+1) {
			fprintf( stderr, "Error: Argument %s requires another parameter\n", argv[i]);
			exit(1);
		}
		searchPath = argv[++i];
	}
    else if (is_dash_arg_prefix(argv[i],"constraint",1)) {
		// make sure we have at least one more argument
		if (argc <= i+1) {
			fprintf( stderr, "Error: Argument %s requires another parameter\n", argv[i]);
			exit(1);
		}
		i++;
		constraint.addCustomAND(argv[i]);
    }
	else if (is_dash_arg_prefix(argv[i],"since",4)) {
		if ( hasForwards ) {
			fprintf(stderr,
				"Error: Argument -forwards cannot be combined with -since.\n");
			exit(1);
		}
		// make sure we have at least one more argument
		if (argc <= i+1) {
			fprintf( stderr, "Error: Argument %s requires another parameter\n", argv[i]);
			exit(1);
		}
		delete sinceExpr; sinceExpr = NULL;

		++i;

		classad::Value val;
		if (0 != ParseClassAdRvalExpr(argv[i], sinceExpr) || ExprTreeIsLiteral(sinceExpr, val)) {
			delete sinceExpr; sinceExpr = NULL;
			// if the stop constraint doesn't parse, or is a literal.
			// then there are a few special cases...
			// it might be a job id. or it might be a time value
			PROC_ID jid;
			const char * pend;
			if (StrIsProcId(argv[i], jid.cluster, jid.proc, &pend) && !*pend) {
				std::string buf;
				if (jid.proc >= 0) {
					formatstr(buf, "ClusterId == %d && ProcId == %d", jid.cluster, jid.proc);
				} else {
					formatstr(buf, "ClusterId == %d", jid.cluster);
				}
				ParseClassAdRvalExpr(buf.c_str(), sinceExpr);
			}
		}
		if ( ! sinceExpr) {
			fprintf( stderr, "Error: invalid -since constraint: %s\n\tconstraint must be a job-id, or expression.", argv[i] );
			exit(1);
		}
		hasSince = true;
	}
    else if (is_dash_arg_prefix(argv[i],"completedsince",3)) {
		i++;
		if (argc <= i) {
			fprintf(stderr, "Error: Argument -completedsince requires another parameter.\n");
			exit(1);
		}
		
		delete sinceExpr; sinceExpr = NULL;
		std::string buf; formatstr(buf, "CompletionDate <= %s", argv[i]);
		if (0 != ParseClassAdRvalExpr(buf.c_str(), sinceExpr)) {
			fprintf( stderr, "Error: '%s' not valid parameter for -completedsince ", argv[i]);
			exit(1);
		}
    }
	else if (is_dash_arg_prefix(argv[i], "extract", 2)) {
		i++;
		if (argc <= i) {
			fprintf(stderr, "Error: Argument -extract requires another parameter.\n");
			exit(1);
		}

		extractionFile = argv[i];
	}
	else if (is_dash_arg_prefix(argv[i], "batchname", 6)) {
		if (++i >= argc) {
			fprintf(stderr, "Error: Argument -batchname requires another parameter.\n");
			exit(1);
		}

		std::string batch(argv[i]);
		std::string batchconst, quoted;
		formatstr(batchconst, "%s =?= %s", ATTR_JOB_BATCH_NAME, QuoteAdStringValue(batch.c_str(), quoted));
		batchNameList.push_back(batch);
		constraint.addCustomOR(batchconst.c_str());
	}
	else if (is_dash_arg_prefix(argv[i], "batchid", 6)) {
		if (++i >= argc) {
			fprintf(stderr, "Error: Argument -batchid requires another parameter.\n");
			exit(1);
		}

		std::string batch(argv[i]);
		std::string batchconst, quoted;
		formatstr(batchconst, "%s =?= %s", ATTR_JOB_BATCH_ID, QuoteAdStringValue(batch.c_str(), quoted));
		batchIdList.push_back(batch);
		constraint.addCustomOR(batchconst.c_str());
	}
	else if (is_dash_arg_prefix(argv[i], "dagid", 3)) {
		if (++i >= argc) {
			fprintf(stderr, "Error: Argument -dagid requires another parameter.\n");
			exit(1);
		}

		// Whole argument must be a positive integer (reject trailing junk like "12abc")
		int dagid = -1;
		const char* arg_end = argv[i] + strlen(argv[i]);
		auto [ptr, ec] = std::from_chars(argv[i], arg_end, dagid);
		if (ec != std::errc() || ptr != arg_end || dagid <= 0) {
			fprintf(stderr, "Error: Invalid DAGMan job id '%s' provided to -dagid. Valid cluster id for DAGMan job expected\n", argv[i]);
			exit(1);
		}

		std::string dagconst;
		formatstr(dagconst, "%s == %d", ATTR_DAGMAN_JOB_ID, dagid);
		dagIdList.push_back(dagid);
		constraint.addCustomOR(dagconst.c_str());
	}
	else if (PROC_ID jid{}; isJobIdArg(argv[i], jid)) {
		// N.M or N (a non job id argument like "1abc" is an owner below)
		cluster = jid.cluster;
		proc = jid.proc;
		std::string jobconst;
		if (proc >= 0) {
			formatstr(jobconst, "%s == %d && %s == %d", ATTR_CLUSTER_ID, cluster, ATTR_PROC_ID, proc);
		} else {
			formatstr(jobconst, "%s == %d", ATTR_CLUSTER_ID, cluster);
		}
		constraint.addCustomOR(jobconst.c_str());
		ClusterMatchInfo jobIdMatch;
		jobIdMatch.jid = JOB_ID_KEY(cluster, proc);
		jobIdFilterInfo.push_back(jobIdMatch);
	}
    else if (is_dash_arg_colon_prefix(argv[i],"debug",&pcolon,3)) {
          // dprintf to console
          dprintf_set_tool_debug("TOOL", (pcolon && pcolon[1]) ? pcolon+1 : nullptr);
    }
    else if (is_dash_arg_prefix(argv[i],"diagnostic",4)) { // Purposefully undocumented (Intended internal use)
          // dprintf to console
          diagnostic = true;
    }
    else if (is_dash_arg_prefix(argv[i], "no-librarian", 12)) {
          noLibrarian = true;
    }
    else if (is_dash_arg_prefix(argv[i], "name", 1)) {
        i++;
        if (argc <= i)
        {
            fprintf(stderr,
                "Error: Argument -name requires name of a remote schedd\n");
            fprintf(stderr,
                "\t\te.g. condor_history -name submit.example.com \n");
            exit(1);
        }
        if (dash_local) {
            fprintf(stderr, "Error: -local and -name cannot be used together\n");
            exit(1);
        }
        g_name = argv[i];
        readfromfile = false;
        source_is_explicit = true;
    }
    else if (is_dash_arg_prefix(argv[i], "pool", 1)) {
        i++;    
        if (argc <= i)
        {
            fprintf(stderr,
                "Error: Argument -name requires name of a remote schedd\n");
            fprintf(stderr,
                "\t\te.g. condor_history -name submit.example.com \n");
            exit(1);    
        }       
        g_pool = argv[i];
        readfromfile = false;
        source_is_explicit = true;
    }
	else if (argv[i][0] == '-') {
		fprintf(stderr, "Error: Unknown argument %s\n", argv[i]);
		break; // quitting now will print usage and exit with an error below.
	}
	else {
		std::string ownerconst;
		owner = argv[i];
		ownersList.push_back(owner);
		formatstr(ownerconst, "%s == \"%s\"", ATTR_OWNER, owner);
		constraint.addCustomOR(ownerconst.c_str());
    }
  }
  if (i<argc) Usage(argv[0]);

  if (fileisuserlog && queryTimeout > 0) {
	// Ads built from a partially read job event log would be out of date
	fprintf(stderr, "Error: Arguments -userlog and -timeout cannot be used together\n");
	exit(1);
  }

  condenseJobFilterList(true);

  // Build the Daemon we would query for a remote history read.  This same
  // object is reused by readHistoryRemote() below, so we only ever locate once.
  daemon_t history_dt = want_startd_history ? DT_STARTD : DT_SCHEDD;
  Daemon history_daemon(history_dt,
                        g_name.empty() ? nullptr : g_name.c_str(),
                        g_pool.empty() ? nullptr : g_pool.c_str());

  // If the user did not explicitly select a source (-file/-userlog/-local, or
  // -name/-pool), decide between reading the local history file(s) and querying
  // a schedd the same way condor_q and condor_submit choose their schedd:
  // locate the daemon (honoring SCHEDD_HOST first, then SCHEDD_NAME).  If it
  // resolves to a daemon on this machine (its address came from a local
  // address file) then read the local file(s); if it resolves to a remote
  // daemon, query it.  If no daemon can be located at all (e.g. nothing
  // configured, or the daemon is not running), fall back to the local file(s).
  if ( ! source_is_explicit) {
    if (history_daemon.locate(Daemon::LOCATE_FOR_LOOKUP) && ! history_daemon.locatedViaLocalFile()) {
      readfromfile = false;
    }
  }

  //If record source is still AUTO then set to original history based on want_startd_history
  if (recordSrc == HRS_AUTO) {
    recordSrc = want_startd_history ? HRS_STARTD_HIST : HRS_SCHEDD_JOB_HIST;
  }

  // for remote queries, default to requesting streamed results
  // unless the -stream-results flag was passed explicitly.
  if ( ! readfromfile && ! writetosocket && ! streamresults_specified) {
	streamresults = true;
  }

	if (transferAds && !longformat && !customFormat) {
		fprintf(stderr, "Error: -transfer-history does not have a default print table. Please use -long, -json, -xml, or a custom print format.\n");
		exit(1);
	}

	// Since we only deal with one ad at a time, this doubles the speed of parsing
  classad::ClassAdSetExpressionCaching(false);
 
  std::string my_constraint;
  constraint.makeQuery(my_constraint);
  if (diagnostic) {
	  fprintf(stderr, "Using effective constraint: %s\n", my_constraint.c_str());
  }
  if ( ! my_constraint.empty() && ParseClassAdRvalExpr( my_constraint.c_str(), constraintExpr ) ) {
	  fprintf( stderr, "Error:  could not parse constraint %s\n", my_constraint.c_str() );
	  exit( 1 );
  }

  if ( use_xml + use_json + use_json_lines > 1 ) {
    fprintf( stderr, "Error: Cannot use more than one of XML and JSON[L]\n" );
    exit( 1 );
  }

  if (extractionFile) {
	if ( ! readfromfile) {
		fprintf(stderr, "Error: -extract can only be used when reading directly from a history file\n");
		exit(1);
	} else if (my_constraint.empty()) {
		fprintf(stderr, "Error: -extract requires a constraint for which ClassAds to copy\n");
		exit(1);
	}

	// Set default match limit for extraction
	if ( ! limitSet && specifiedMatch < 0) { specifiedMatch = 100'000; }
  }

  if (writetosocket && streamresults) {
	ClassAd ad;
	ad.InsertAttr(ATTR_OWNER, 1);
	ad.InsertAttr("StreamResults", true);
	dprintf(D_FULLDEBUG, "condor_history: sending streaming ACK header ad:\n");
	dPrintAd(D_FULLDEBUG, ad);
	if ( ! putClassAd(socks[0], ad) || ! socks[0]->end_of_message()) {
		dprintf(D_ALWAYS, "condor_history: Failed to write streaming ACK header ad\n");
		exit(1);
	}
  }

  if(readfromfile == true) {
      // Set Default expected Ad type to be filtered for display per history source
      if (filterAdTypes.empty()) {
          switch(recordSrc) {
              case HRS_SCHEDD_JOB_HIST:
              case HRS_STARTD_HIST:
                  filterAdTypes.insert("JOB");
                  break;
              case HRS_JOB_EPOCH:
                  filterAdTypes.insert("EPOCH");
                  break;
              case HRS_AUTO:
              default:
                  fprintf(stderr,
                          "Error: Invalid history record source (%d) selected for default ad types.\n",
                          (int)recordSrc);
                  exit(1);
          }
      }

      // Attempt to open extraction file before doing laborous reading of history
      if (extractionFile) {
          extractionFP = safe_fopen_wrapper_follow(extractionFile, "w");
          if ( ! extractionFP) {
              fprintf(stderr, "Error: Failed ot open extraction file %s (%d): %s\n",
                      extractionFile, errno, strerror(errno));
              exit(1);
          }
      }

      // Direct-seek path: resolve the restriction list via the librarian DB instead
      // of scanning the history files. See readHistoryFromLibrarian(). The librarian
      // only indexes its active history file (and rotations), so an explicit -search
      // path only uses the librarian when it is that file (i.e. the remote history
      // helper is always given -search).
      bool tookDirectPath = false;
      if (recordSrc == HRS_SCHEDD_JOB_HIST && ! JobHistoryFileName && ! readFromDir && ! noLibrarian
          && (! jobIdFilterInfo.empty() || hasNonJobIdSearch())) {
          tookDirectPath = readHistoryFromLibrarian(searchPath, my_constraint.c_str(), constraintExpr);
      }
      usedLibrarian = tookDirectPath;

      // Read from single file, matching files, or a directory (if valid option)
    if ( ! tookDirectPath) {
      if (JobHistoryFileName) { //Single file to be read passed
      readHistoryFromSingleFile(fileisuserlog, JobHistoryFileName, my_constraint.c_str(), constraintExpr);
      } else if (readFromDir) { //Searching for files in a directory
      readHistoryFromDirectory(searchPath ? searchPath : searchDirectory, my_constraint.c_str(), constraintExpr);
      } else { //Normal search with files
      readHistoryFromFiles(searchPath ? searchPath : matchFileName, my_constraint.c_str(), constraintExpr);
      }
    }
  }
  else {
      readHistoryRemote(constraintExpr, subsys, want_startd_history, readFromDir, noLibrarian, history_daemon);
  }
  delete constraintExpr;

  if (extractionFile) {
	ASSERT(extractionFP);
	if (backwards) {
		fprintf(stdout, "\nWriting %zu matched ads to %s...\n", historyCopyAds.size(), extractionFile);
		for (const auto& ad : historyCopyAds) {
			size_t bytes = fwrite(ad.c_str(), sizeof(char), ad.size(), extractionFP);
			if (bytes != ad.size()) {
				fprintf(stderr, "Warning: Failed to write ad to extraction file %s\n", extractionFile);
			}
		}
	}
	fclose(extractionFP);
  }

  if (writetosocket) {
	ClassAd ad;
	ad.InsertAttr(ATTR_OWNER, 0);
	ad.InsertAttr(ATTR_NUM_MATCHES, matchCount);
	ad.InsertAttr("MalformedAds", writetosocket_failcount);
	ad.InsertAttr("AdCount", adCount);
	ad.InsertAttr("UsedLibrarian", usedLibrarian);
	if (timedOut) { ad.InsertAttr(ATTR_HISTORY_TIMED_OUT, true); }
	dprintf(D_FULLDEBUG, "condor_history: sending final ad:\n");
	dPrintAd(D_FULLDEBUG, ad);
	if ( ! putClassAd(socks[0], ad) || ! socks[0]->end_of_message()) {
		dprintf(D_ALWAYS, "condor_history: Failed to write final ad to client\n");
		exit(1);
	}
	// TJ: if I don't do this. the other end of the connection never gets the final ad....
	ReliSock * sock = (ReliSock*)(socks[0]);
	sock->close();
  } else if (timedOut) {
	fprintf(stderr, "Warning: History query reached its time limit; results are incomplete.\n");
	return EXIT_QUERY_TIMED_OUT;
  }
  return 0;
}

static int getDisplayWidth() {
	if (wide_format_width <= 0) {
		wide_format_width = getConsoleWindowSize();
		if (wide_format_width <= 0)
			wide_format_width = 80;
	}
	return wide_format_width;
}

// setup display mask for default output
static void init_default_custom_format() {
	const char* fmt = nullptr;

	switch (recordSrc) {
		case HRS_DAEMON_HIST:
			fmt = defaultScheddAd_PrintFormat;
			break;
		case HRS_SCHEDD_JOB_HIST:
		case HRS_STARTD_HIST:
		case HRS_JOB_EPOCH:
			fmt = defaultJob_PrintFormat;
			break;
		case HRS_AUTO:
			EXCEPT("Developer Error: Initializing default print format with source auto!!");
			break;
	}

	if ( ! fmt) {
		fprintf(stderr, "Error: Failed to initialize default print format.\n");
		exit(1);
	}

	std::string constraint; // Needed to call function
	set_print_mask_from_stream(mask, constraint, projection, fmt, false);
}

static void printHeader()
{
	// Print header
	if ( ! longformat) {
		if ( ! customFormat) {
			// hack to get backward-compatible formatting
			if ( ! wide_format && 80 == wide_format_width) {
				short_header();
				// for the legacy format output format, set the projection by hand.
				const char * const attrs[] = {
					ATTR_CLUSTER_ID, ATTR_PROC_ID,
					ATTR_JOB_REMOTE_WALL_CLOCK, ATTR_JOB_REMOTE_USER_CPU,
					ATTR_Q_DATE, ATTR_COMPLETION_DATE,
					ATTR_JOB_STATUS, ATTR_JOB_PRIO,
					ATTR_IMAGE_SIZE, ATTR_MEMORY_USAGE,
					ATTR_OWNER,
					ATTR_JOB_CMD, ATTR_JOB_ARGUMENTS1,
				};
				for (int ii = 0; ii < (int)COUNTOF(attrs); ++ii) {
					projection.emplace(attrs[ii]);
				}
			} else {
				init_default_custom_format();
				if ( ! wide_format || 0 != wide_format_width) {
					int console_width = wide_format_width;
					if (console_width <= 0) console_width = getConsoleWindowSize()-1; // -1 because we get double spacing if we use the full width.
					if (console_width < 0) console_width = 1024;
					mask.SetOverallWidth(console_width);
				}
			}
		}
		if (customFormat && mask.has_headings()) {
			mask.display_Headings(stdout);
		}
	}
	if(longformat && use_xml) {
		std::string out;
		AddClassAdXMLFileHeader(out);
		printf("%s\n", out.c_str());
	} else if( use_json ) {
		printf( "[\n" );
	}
}

static void printFooter()
{
	if(longformat && use_xml) {
		std::string out;
		AddClassAdXMLFileFooter(out);
		printf("%s\n", out.c_str());
	} else if( use_json ) {
		printf( "]\n" );
	}
}

// Bundle the user, job id, DAGMan job id, batch id, and batch name filters into
// the remote query ad, each as a ClassAd list of strings, so the remote side can
// pass them to its history helper (allowing use of the librarian). These terms
// are already part of the query constraint, so results are correct even when the
// remote side ignores them.
static void
addRemoteJobFilters(ClassAd &ad)
{
	// Users and job ids share one list of non-flag job specs (N, N.M, or user)
	std::string jobspecs, dagids, batchids, batchnames;

	auto append = [](std::string &list, const std::string &item) {
		std::string quoted;
		if ( ! list.empty()) { list += ", "; }
		list += QuoteAdStringValue(item.c_str(), quoted);
	};

	for (const auto &owner : ownersList) { append(jobspecs, owner); }
	for (const auto &info : jobIdFilterInfo) {
		std::string spec = std::to_string(info.jid.cluster);
		if (info.jid.proc >= 0) { spec += "." + std::to_string(info.jid.proc); }
		append(jobspecs, spec);
	}
	for (const int id : dagIdList) { append(dagids, std::to_string(id)); }
	for (const auto &id : batchIdList) { append(batchids, id); }
	for (const auto &name : batchNameList) { append(batchnames, name); }

	const std::pair<const char *, const std::string &> filters[] = {
		{ ATTR_HISTORY_JOB_SPEC_FILTER, jobspecs },
		{ ATTR_HISTORY_DAG_ID_FILTER, dagids },
		{ ATTR_HISTORY_BATCH_ID_FILTER, batchids },
		{ ATTR_HISTORY_BATCH_NAME_FILTER, batchnames },
	};
	for (const auto &[attr, list] : filters) {
		if (list.empty()) { continue; }
		std::string expr = "{ " + list + " }";
		if ( ! ad.AssignExpr(attr, expr.c_str())) {
			dprintf(D_ERROR, "condor_history: failed to add %s = %s to remote query\n", attr, expr.c_str());
		}
	}
}

// Read history from a remote schedd or startd
static void readHistoryRemote(classad::ExprTree *constraintExpr, std::string subsys, bool want_startd, bool read_dir, bool no_librarian, Daemon& daemon)
{
	ASSERT(recordSrc != HRS_AUTO);
	printHeader(); // this has the side effect of setting the projection for the default output

	ClassAd ad;
	if (constraintExpr) { ad.Insert(ATTR_REQUIREMENTS, constraintExpr->Copy()); }
	ad.InsertAttr(ATTR_NUM_MATCHES, specifiedMatch <= 0 ? -1 : specifiedMatch);
	// in 8.5.6, we can request that the remote side stream the results back. othewise
	// the 8.4 protocol will only send EOM after the last result, and thus we print nothing
	// until all of the results have been received.
	if (streamresults || streamresults_specified) {
		bool want_streamresults = streamresults_specified ? streamresults : true;
		ad.InsertAttr("StreamResults", want_streamresults);
	}
	if ( ! backwards) { ad.InsertAttr("HistoryReadForwards", true); }
	// Older versions ignore this, but their history helper never uses the librarian
	if (no_librarian) { ad.InsertAttr(ATTR_HISTORY_NO_LIBRARIAN, true); }
	if (maxAds >= 0) { ad.InsertAttr("ScanLimit", maxAds); }
	// only 8.5.6 and later will honor this, older schedd's will just ignore it
	if (sinceExpr) ad.Insert("Since", sinceExpr);
	// Older daemons ignore this; the client side deadline below still applies to them
	if (queryTimeout > 0) { ad.InsertAttr(ATTR_HISTORY_QUERY_TIMEOUT, queryTimeout); }
	// we may or may not be able to do the projection, we will decide after knowing the daemon version
	bool do_projection = ! projection.empty();

	daemon_t dt = DT_SCHEDD;
	const char * daemon_type = "schedd";
	int history_cmd = QUERY_SCHEDD_HISTORY;
	if (want_startd) {
		dt = DT_STARTD;
		daemon_type = "startd";
		history_cmd = GET_HISTORY;
	}

	// With -timeout, the daemon is expected to end the query itself (returning partial
	// results) by the deadline. Stop waiting on it once the deadline plus a grace period
	// passes, in case it is unresponsive or doesn't support the time limit.
	// Call this before reporting any network failure, since the time limit may be its cause.
	// Failures reported by the daemon itself are never attributed to the time limit.
	auto remoteTimedOut = [&](const std::string &reason = "") {
		if (queryTimeout > 0 && remoteSecondsLeft() <= 0) {
			printFooter(); // keep XML & JSON output well formed
			fprintf(stderr, "Error: Timed out waiting for remote %s after %d seconds; results are incomplete.\n", daemon_type, queryTimeout);
			if ( ! reason.empty()) { fprintf(stderr, "Last error: %s\n", reason.c_str()); }
			exit(EXIT_QUERY_TIMED_OUT);
		}
	};

	// daemon is supplied by the caller (already located when the local-vs-remote
	// decision was made; locate() here is a no-op in that case, or performs the
	// lookup for an explicit -name/-pool query).
	if (!daemon.locate(Daemon::LOCATE_FOR_LOOKUP)) {
		remoteTimedOut(daemon.error() ? daemon.error() : "");
		fprintf(stderr, "Unable to locate remote %s (name=%s, pool=%s).\n", daemon_type, g_name.c_str(), g_pool.c_str());
		exit(1);
	}

	// do some version checks
	if (daemon.version()) {
		CondorVersionInfo v(daemon.version());
		// some versions of the schedd can't handle the projection, we need to check theversion
		if (dt == DT_SCHEDD) {
			if (v.built_since_version(8, 5, 5) || (v.built_since_version(8, 4, 7) && ! v.built_since_version(8, 5, 0))) {
			} else {
				do_projection = false;
			}
		} else if (dt == DT_STARTD) {
			// remote history to the startd was added in 8.9.7
			if (!v.built_since_version(8, 9, 7)) {
				fprintf(stderr, "The version of the startd does not support remote history.\n");
				exit(1);
			}
		}
		//Do Record source version checks here and assign needed Ad information
		std::string err_msg;
		switch (recordSrc) {
			//Nothing special needed for HISTORY or STARTD_HISTORY at the moment
			case HRS_SCHEDD_JOB_HIST:
				break;
			case HRS_STARTD_HIST:
				ad.InsertAttr(ATTR_HISTORY_RECORD_SOURCE,"STARTD");
				break;
			case HRS_JOB_EPOCH:
				if (v.built_since_version(10, 3, 0)) {
					ad.InsertAttr(ATTR_HISTORY_RECORD_SOURCE,"JOB_EPOCH");
					if (read_dir) { ad.InsertAttr("HistoryFromDir",true); }
				} else {
					formatstr(err_msg, "The remote schedd (%s) version does not support remote job epoch history.",g_name.c_str());
				}
				break;
			case HRS_DAEMON_HIST:
				if (v.built_since_version(24, 9, 0)) {
					ad.InsertAttr(ATTR_HISTORY_RECORD_SOURCE, "DAEMON");
					ad.InsertAttr(ATTR_DAEMON_HISTORY_SUBSYS, subsys);
				} else {
					formatstr(err_msg, "The remote daemon version does not support daemon history.");
				}
				break;
			default:
				err_msg = "No history record source declared. Unsure what ad history to remotely query.";
				break;
		}
		if (!err_msg.empty()) {
			fprintf(stderr,"Error: %s\n",err_msg.c_str());
			exit(1);
		}
		// Add Ad type filter if remote version supports it
		if ( ! filterAdTypes.empty()) {
			if ( ! v.built_since_version(23, 8, 0)) {
				const char* daemonType = (dt == DT_SCHEDD) ? "Schedd" : "StartD";
				fprintf(stderr, "Remote %s does not support -type filering for history queries.\n", daemonType);
				exit(1);
			}
			auto join = [](std::string list, std::string type) -> std::string { return std::move(list) + ',' + type; };
			std::string adFilter = std::accumulate(std::next(filterAdTypes.begin()), filterAdTypes.end(), *(filterAdTypes.begin()), join);
			ad.InsertAttr(ATTR_HISTORY_AD_TYPE_FILTER, adFilter);
		}
	}

	// Send the job/user and DAG/batch filters regardless of version: they are
	// already part of the constraint, and versions that don't understand them
	// (or an unknown version) just ignore them
	addRemoteJobFilters(ad);

	if (do_projection) {
		ad.Assign(ATTR_PROJECTION, JoinAttrNames(projection, ","));
	}

	Sock* sock;
	CondorError errstack;
	remoteTimedOut();
	// Socket timeouts may fire up to a second early; the extra second
	// ensures that the deadline has passed when they do.
	time_t connect_timeout = queryTimeout > 0 ? remoteSecondsLeft() + 1 : 0;
	if (!(sock = daemon.startCommand(history_cmd, Stream::reli_sock, connect_timeout, &errstack))) {
		remoteTimedOut(errstack.getFullText());
		// startCommand() only logs the cause itself when not given an error stack
		dprintf(D_ALWAYS, "ERROR: %s\n", errstack.getFullText().c_str());
		fprintf(stderr, "Unable to send history command to remote %s;\n"
			"Typically, either the %s is not responding, does not authorize you, or does not support remote history.\n", daemon_type, daemon_type);
		exit(1);
	}
	classad_shared_ptr<Sock> sock_sentry(sock);

	if (!putClassAd(sock, ad) || !sock->end_of_message()) {
		remoteTimedOut();
		fprintf(stderr, "Unable to send request to remote %s; likely a server or network error.\n", daemon_type);
		exit(1);
	}

	bool eom_after_each_ad = false;
	while (true) {
		ClassAd ad;
		if (queryTimeout > 0) {
			remoteTimedOut();
			sock->timeout_no_timeout_multiplier(remoteSecondsLeft() + 1);
		}
		if (!getClassAd(sock, ad)) {
			remoteTimedOut();
			fprintf(stderr, "Failed to receive remote ad.\n");
			exit(1);
		}
		long long intVal;
		if (ad.EvaluateAttrInt(ATTR_OWNER, intVal)) {
			//fprintf(stderr, "Got Owner=%d ad\n", (int)intVal);
			if (!sock->end_of_message()) {
				fprintf(stderr, "Unable to close remote socket.\n");
			}
			if (intVal == 1) { // first ad.
				if ( ! ad.EvaluateAttrBool("StreamResults", eom_after_each_ad)) eom_after_each_ad = true;
				continue;
			} else if (intVal == 0) { // last ad
				sock->close();
				std::string errorMsg;
				if (ad.EvaluateAttrInt(ATTR_ERROR_CODE, intVal) && intVal && ad.EvaluateAttrString(ATTR_ERROR_STRING, errorMsg)) {
					fprintf(stderr, "Error %lld: %s\n", intVal, errorMsg.c_str());
					exit(intVal);
				}
				if (ad.EvaluateAttrInt("MalformedAds", intVal) && intVal) {
					fprintf(stderr, "Remote side had parse errors on history file");
					exit(1);
				}
				// The daemon ended the query at its -timeout limit: reported after the results print
				bool remote_timed_out = false;
				if (ad.EvaluateAttrBool(ATTR_HISTORY_TIMED_OUT, remote_timed_out) && remote_timed_out) {
					timedOut = true;
				}
				if (!ad.EvaluateAttrInt(ATTR_NUM_MATCHES, intVal) || (intVal != matchCount)) {
					fprintf(stderr, "Client and server do not agree on number of ads sent;\n"
						"Indicates lost network packets or an internal error\n");
					exit(1);
				}
				bool used_librarian = false;
				if (ad.EvaluateAttrBool("UsedLibrarian", used_librarian)) {
					dprintf(D_FULLDEBUG, "condor_history: remote query %s answered from the librarian index\n",
					        used_librarian ? "was" : "was not");
				}
			} else {
				fprintf(stderr, "Error: Unexpected Owner=%d\n", (int)intVal);
				exit(1);
			}
			break;
		}
		if (eom_after_each_ad && ! sock->end_of_message()) {
			remoteTimedOut();
			fprintf(stderr, "failed receive EOM after ad\n");
			exit(1);
		}
		matchCount++;
		printJob(ad);
	}

	printFooter();
}

static bool AddToClassAdList(void* pv, ClassAd* ad) {
	std::vector<ClassAd*> * plist = (std::vector<ClassAd*>*)pv;
	plist->push_back(ad);
	return false; // return false to indicate we took ownership of the ad.
}

// Read the history from the specified history file, or from all the history files.
// There are multiple history files because we do rotation.
static void readHistoryFromFiles(const char* matchFileName, const char* constraint, ExprTree *constraintExpr)
{
	ASSERT(recordSrc != HRS_AUTO);
	printHeader();
	// Default to search for standard job ad history if no files specified
	const char* knob = source_knobs[recordSrc];
	auto_free_ptr origHistory;
	if (!matchFileName && (recordSrc == HRS_SCHEDD_JOB_HIST || recordSrc == HRS_STARTD_HIST)) {
		origHistory.set(param(knob));
		matchFileName = origHistory;
	}

	// This is the last check for history records. If files is empty then nothing to read exit
	if (!matchFileName) {
		fprintf(stderr, "Error: No passed search file and configuration key %s is unset.\n", knob);
		fprintf(stderr, "\nExtra Info: The variable %s is not defined in your config file. If you want Condor to "
						"keep a history of information, you must define %s in your config file\n", knob, knob);
		exit(1);
	}

	// Find all time rotated files matching the filename in its given directory
	std::vector<std::string> historyFiles = findHistoryFiles(matchFileName);

	if (backwards) { std::reverse(historyFiles.begin(), historyFiles.end()); }// Reverse reading of history files vector
	//Debugging code: Display found files in vector order
	//for(auto file : historyFiles) { fprintf(stdout, "%s\n",file.c_str()); }

	// Read files for Ads in order
	for(const auto &file : historyFiles) {
		readHistoryFromFileEx(file.c_str(), constraint, constraintExpr, backwards);
	}

	printFooter();
	return;
}

static bool processAd(const ArchiveRecord& arec);

//History source files that we expect to only contain 1 instance of a Job Ad
static bool hasOneJobInstInFile() {
	return recordSrc == HRS_SCHEDD_JOB_HIST || recordSrc == HRS_STARTD_HIST;
}

// A record's write time: CurrentTime if present, else CompletionDate (which can lag
// write order, e.g. via LeaveJobInQueue).
static time_t getBannerCompletion(const ClassAd& bannerAd) {
	long long completion = -1;
	if ( ! bannerAd.LookupInteger("CurrentTime", completion)) {
		bannerAd.LookupInteger("CompletionDate", completion);
	}
	return completion;
}

// Check to see if all possible job ads for cluster or cluster.proc have been found
static bool checkMatchJobIdsFound(const ArchiveRecord &arec, ClassAd *ad = NULL, bool onlyCheckTime = false) {

	const ClassAd& bannerAd = arec.Banner();
	int cluster = 0, proc = -1, runId = -1;
	bannerAd.LookupInteger("ClusterId", cluster);
	bannerAd.LookupInteger("ProcId", proc);
	bannerAd.LookupInteger("RunInstanceId", runId);
	time_t completion = getBannerCompletion(bannerAd);

	//If we have a job ad and are missing data attempt to populate banner info
	if (ad) {
		if (cluster <= 0)
			ad->LookupInteger(ATTR_CLUSTER_ID,cluster);
		if (proc < 0)
			ad->LookupInteger(ATTR_PROC_ID,proc);
		if (completion < 0)
			ad->LookupInteger(ATTR_COMPLETION_DATE,completion);
		if (recordSrc == HRS_JOB_EPOCH && runId < 0)
			ad->LookupInteger(ATTR_NUM_SHADOW_STARTS,runId);
	}

	JOB_ID_KEY jid(cluster, proc);

	//For each match item info check record found
	for (auto& match : jobIdFilterInfo) {
		//fprintf(stdout,"Clust=%d | Proc=%d | Sub=%lld | Num=%d | OCT=%s\n",match.jid.cluster,match.jid.proc,match.QDate,match.numProcs,onlyCheckTime ? "true" : "false"); //Debug Match items
		if (match.jid.cluster == jid.cluster) { //If cluster matches do checks
			//Get QDate from job ad if not set in info
			if (match.QDate < 0 && ad) { ad->LookupInteger(ATTR_Q_DATE,match.QDate); }
			if (!onlyCheckTime) {
				if (match.jid.proc >= 0) {
					//If has a specified proc and matched proc and cluster then remove from data structure
					//If not an epoch file then found else if epoch file reading backwards and run_instance is 0 then all epoch ads found
					if (match.jid == jid && (hasOneJobInstInFile() || (backwards && runId == 0))) {
						match.isDoneMatching = true;
						onlyCheckTime = true;
						continue;
					}
				} else { //Else this is a cluster only find
					//If numProcs is negative then set info to current ads info (TotalSubmitProcs)
					if (match.numProcs < 0) {
						int matchFoundOffset = match.numProcs; //Starts off at -1 and decrements at each match
						if (recordSrc == HRS_JOB_EPOCH && runId != 0) { ++matchFoundOffset; } //increment because initial assumed match not guaranteed with epochs
						if (!ad || !ad->LookupInteger(ATTR_TOTAL_SUBMIT_PROCS,match.numProcs)) {
							if (hasOneJobInstInFile() || (backwards && runId == 0)) {
								match.numProcs = --matchFoundOffset;
							}
						} else {
							match.numProcs += matchFoundOffset;
							if (match.numProcs <= 0) {
								match.isDoneMatching = true;
							}
						}
					} else { //If decremented numProcs is 0 then we found all procs in cluster so remove from data structure
						if (hasOneJobInstInFile() || (backwards && runId == 0)) {
							if (--match.numProcs == 0) {
								match.isDoneMatching = true;
							}
						}
					}
					onlyCheckTime = true;
					continue;
				}
			}
		}
		//Cluster-only searches: records are written in order, so once we've scanned back to
		//a record written before our target cluster was submitted, nothing further back can
		//match. A few seconds of slop absorb clock skew between writes.
		if (match.jid.proc < 0 && completion > 0 && match.QDate > completion + HISTORY_WRITE_DATE_SLOP_SECS) {
			match.isDoneMatching = true;
		}
	}

	//Remove all match jid's done searching
	condenseJobFilterList();

	//If all filter matches have been found return true else return false
	if (jobIdFilterInfo.empty())
		return true;
	else
		return false;
}

static bool printJobIfConstraint(ClassAd &ad, const char* constraint, ExprTree *constraintExpr, const ArchiveRecord &arec);

// Print librarian-supplied records by seeking directly to each one's offset.
// Records are put in chronological archive order, reversed unless reading
// -forwards, so output order and -limit/-scanlimit/-since behave the same as a
// normal file scan. Files are ordered like findHistoryFiles(): rotated files by
// rotation time, then the active file (rotation_time 0) last. FileId only breaks
// ties; it is not chronological after a restart that missed multiple rotations.
static void printLibrarianRecords(const char* constraint, ExprTree *constraintExpr,
                                  std::vector<LibrarianRecord>& records)
{
	auto key = [](const LibrarianRecord& rec) {
		return std::make_tuple(rec.rotation_time == 0, rec.rotation_time, rec.file_id, rec.offset);
	};
	std::ranges::sort(records, {}, key);
	// Dedup: the same record can come back from more than one librarian query.
	auto dups = std::ranges::unique(records, {}, [](const LibrarianRecord& rec) {
		return std::make_pair(rec.file_id, rec.offset);
	});
	records.erase(dups.begin(), dups.end());
	if (backwards) { std::ranges::reverse(records); }

	// Reuse one ArchiveReader for each consecutive run of records in the same file
	std::unique_ptr<ArchiveReader> reader;
	int64_t reader_file_id = -1;

	for (const auto& rec : records) {
		if ((specifiedMatch > 0 && matchCount >= specifiedMatch) || (maxAds > 0 && adCount >= maxAds) || abort_transfer || deadlinePassed()) {
			break;
		}

		if ( ! reader || reader_file_id != rec.file_id) {
			reader = std::make_unique<ArchiveReader>(rec.file_path, ArchiveReader::Direction::Forward);
			reader_file_id = rec.file_id;
		}
		if ( ! reader->IsOpen() || ! reader->SeekForward(rec.offset)) { continue; }

		ArchiveRecord arec;
		if ( ! reader->Next(arec)) { continue; }

		ClassAd* ad = arec.GetAd();
		if ( ! ad) { continue; }

		bool done = printJobIfConstraint(*ad, constraint, constraintExpr, arec);

		delete ad;
		if (done) { break; }
	}
}

// Resolve every restriction-list term (cluster.proc, bare cluster ID, owner name,
// DAGMan job ID, batch ID, batch name) via the librarian DB instead of scanning the
// history files, unioning results the same way the restriction list itself is OR'd.
// Returns false if the librarian is unavailable (or its schema predates the DAG/batch
// columns when those are requested), so the caller can fall back to the file scan.
// If search_path is given (-search), the librarian is only used when it is
// tracking that file.
static bool readHistoryFromLibrarian(const char* search_path, const char* constraint, ExprTree *constraintExpr)
{
	LibrarianClient librarian;
	if ( ! librarian.IsValid()) { return false; }
	// Records found before an interrupted lookup are not printed: deadlinePassed() stays true
	if (queryTimeout > 0) { librarian.SetInterruptCheck(deadlinePassed); }

	if (search_path && ! librarian.IsTrackingFile(search_path)) {
		dprintf(D_FULLDEBUG, "condor_history: librarian does not index '%s'; scanning files\n", search_path);
		return false;
	}

	// DAG/batch columns were added in librarian schema v3
	if (hasDagBatchSearch() && librarian.SchemaVersion() < 3) { return false; }

	std::vector<LibrarianRecord> records;
	std::vector<std::pair<int,int>> job_ids;
	for (const auto& item : jobIdFilterInfo) {
		if (item.jid.proc >= 0) {
			job_ids.emplace_back(item.jid.cluster, item.jid.proc);
		} else {
			auto recs = librarian.GetRecordsByCluster(item.jid.cluster);
			records.insert(records.end(), std::make_move_iterator(recs.begin()), std::make_move_iterator(recs.end()));
		}
	}
	if ( ! job_ids.empty()) {
		auto recs = librarian.GetRecords(job_ids);
		records.insert(records.end(), std::make_move_iterator(recs.begin()), std::make_move_iterator(recs.end()));
	}
	for (const auto& name : ownersList) {
		auto recs = librarian.GetRecordsByUser(name);
		records.insert(records.end(), std::make_move_iterator(recs.begin()), std::make_move_iterator(recs.end()));
	}
	for (const auto dag_id : dagIdList) {
		auto recs = librarian.GetRecordsByDagId(dag_id);
		records.insert(records.end(), std::make_move_iterator(recs.begin()), std::make_move_iterator(recs.end()));
	}
	for (const auto& batch_id : batchIdList) {
		auto recs = librarian.GetRecordsByBatchId(batch_id);
		records.insert(records.end(), std::make_move_iterator(recs.begin()), std::make_move_iterator(recs.end()));
	}
	for (const auto& batch_name : batchNameList) {
		auto recs = librarian.GetRecordsByBatchName(batch_name);
		records.insert(records.end(), std::make_move_iterator(recs.begin()), std::make_move_iterator(recs.end()));
	}

	dprintf(D_FULLDEBUG, "condor_history: answering query from librarian index (%zu records)\n", records.size());

	printHeader();
	printLibrarianRecords(constraint, constraintExpr, records);
	printFooter();
	return true;
}

// print a single job ad
//
static void printJob(ClassAd & ad)
{
	if (writetosocket) {
		if ( ! putClassAd(socks[0], ad, 0, projection.empty() ? NULL : &projection)) {
			++writetosocket_failcount;
			abort_transfer = true;
		} else if (streamresults && ! socks[0]->end_of_message()) {
			++writetosocket_failcount;
			abort_transfer = true;
		}
		return;
	}

	// NOTE: fPrintAd does not expand the projection, while putClassAd does
	// so the socket and stdout printing are not quite equivalent. We should
	// maybe fix that someday, but as far as I know, the non-socket printing
	// functionality of this code isn't actually used except for debugging.
	if (longformat) {
		classad::References order;
		classad::References * proj = &projection;
		if (projection.empty()) {
			// fetch all attributes as a projection because this forces the print order
			sGetAdAttrs(order, ad, false);
			proj = &order;
		}
		if (use_xml) {
			fPrintAdAsXML(stdout, ad, proj);
		} else if ( use_json ) {
			if ( printCount != 0 ) {
				printf(",\n");
			}
			fPrintAdAsJson(stdout, ad, proj, false);
		} else if ( use_json_lines ) {
			fPrintAdAsJson(stdout, ad, proj, true);
		} else {
			// dont use fPrintAd here because it does not print in projection order
			std::string buffer;
			sPrintAdAttrs(buffer, ad, *proj);
			fputs(buffer.c_str(), stdout);
		}
		printf("\n");
	} else {
		if (customFormat) {
			mask.display(stdout, &ad);
		} else {
			displayJobShort(&ad);
		}
	}
	printCount++;
}

static bool printJobIfConstraint(ClassAd &ad, const char* constraint, ExprTree *constraintExpr, const ArchiveRecord &arec)
{
	++adCount;

	if (sinceExpr && EvalExprBool(&ad, sinceExpr)) {
		maxAds = adCount; // this will force us to stop scanning
		return true;
	}

	if (!constraint || constraint[0]=='\0' || EvalExprBool(&ad, constraintExpr)) {
		printJob(ad);
		matchCount++; // if control reached here, match has occured
		if (extractionFile) {
			const std::string& bannerLine = arec.GetRawBanner();
			if (backwards) {
				std::string& copy = historyCopyAds.emplace_front();
				sPrintAd(copy, ad);
				copy += bannerLine + "\n";
			} else {
				ASSERT(extractionFP);
				std::string copy;
				sPrintAd(copy, ad);
				copy += bannerLine + "\n";
				size_t bytes = fwrite(copy.c_str(), sizeof(char), copy.size(), extractionFP);
				if (bytes != copy.size()) {
					fprintf(stderr, "Warning: Failed to write ad to extraction file %s\n", extractionFile);
				}
			}
		}
	}
	if (cluster > 0) { //User specified cluster or cluster.proc.
		//Check if all possible ads have been displayed (owner terms can still match more ads)
		if (checkMatchJobIdsFound(arec, &ad) && ! hasNonJobIdSearch()) {
			maxAds = adCount;
			return true;
		}
	}
	return false;
}

static void printJobAds(std::vector<ClassAd*> & jobs)
{
	for (ClassAd *job : jobs) {
		printJob(*job);
		if (abort_transfer) break;
	}
}

// Decide from the banner alone (arec.Banner()) whether the upcoming ad could
// possibly match -type/cluster/proc/owner filters, so the caller can skip parsing
// it if not. Returns false only when the banner rules it out; true otherwise,
// including when the banner didn't have enough info to decide.
static bool processAd(const ArchiveRecord& arec) {
	// A bare "***" (or unparseable) banner has nothing to filter on.
	if ( ! arec.HasBannerInfo()) { return true; }

	const ClassAd& bannerAd = arec.Banner();
	// Older banners have no leading type word; assume JOB.
	std::string ad_type;
	if ( ! bannerAd.LookupString("RecordType", ad_type)) {
		ad_type = "JOB";
	}
	upper_case(ad_type);
	if ( ! filterAdTypes.contains("ALL") && !filterAdTypes.contains(ad_type)) {
		return false;
	}

	if (jobIdFilterInfo.empty() && ! hasNonJobIdSearch()) { return true; } //If no searches were specified then return true to print job ad

	int cluster = 0;
	std::string owner;

	if ( ! (bannerAd.LookupInteger(ATTR_CLUSTER_ID, cluster) && cluster > 0) && !jobIdFilterInfo.empty()) { return true; } //If failed to get cluster info and we are searching for job id info return true
	else if ( ! (bannerAd.LookupString(ATTR_OWNER, owner) && ! owner.empty()) && !ownersList.empty()) { return true; } //If failed to parse owner and we are searching for an owner return true

	//Check to see if cluster exists in matching job info
	for(auto& item : jobIdFilterInfo) { if(cluster == item.jid.cluster){ return true; } }
	//Check to see if owner is being searched for
	for(auto& name : ownersList) { if(strcasecmp(owner.c_str(),name.c_str()) == MATCH){ return true; } }

	// DAGManJobId, JobBatchId, and JobBatchName are optional banner attributes (older
	// banners never have them), so a banner missing one can't rule out the ad.

	// Check to see if batch name is being searched for
	if ( ! batchNameList.empty()) {
		std::string batchname;
		if ( ! bannerAd.LookupString(ATTR_JOB_BATCH_NAME, batchname) || batchname.empty()) { return true; }
		for (auto& batch : batchNameList) { if (batch == batchname) { return true; } }
	}

	// Check to see if batch id is being searched for
	if ( ! batchIdList.empty()) {
		std::string batchid;
		if ( ! bannerAd.LookupString(ATTR_JOB_BATCH_ID, batchid) || batchid.empty()) { return true; }
		for (auto& id : batchIdList) { if (id == batchid) { return true; } }
	}

	// Check to see if dag man job id is being searched for
	if ( ! dagIdList.empty()) {
		int dag = -1;
		if ( ! bannerAd.LookupInteger(ATTR_DAGMAN_JOB_ID, dag) || dag <= 0) { return true; }
		for (auto id : dagIdList) { if (dag == id) { return true; } }
	}

	//If here then no match
	return false;
}

static void readHistoryFromFileEx(const char *JobHistoryFileName, const char* constraint, ExprTree *constraintExpr, bool read_backwards)
{
	// In case of rotated history files, check if we have already reached the number of
	// matches specified by the user (or the -timeout deadline) before reading the next file
	if ((specifiedMatch > 0 && matchCount >= specifiedMatch) || (maxAds > 0 && adCount >= maxAds) || deadlinePassed()) {
		return;
	}

	ArchiveReader::Direction dir = read_backwards ? ArchiveReader::Direction::Backward : ArchiveReader::Direction::Forward;
	ArchiveReader reader(JobHistoryFileName, dir);
	if ( ! reader.IsOpen()) {
		fprintf(stderr,"Error opening history file %s: %s\n", JobHistoryFileName,strerror(reader.LastError()));
		exit(1);
	}

	ArchiveRecord arec;
	while (reader.Next(arec)) {
		// Checked only once there is another record, so that a scan which
		// finishes right at the deadline is not reported as incomplete
		if (deadlinePassed()) { break; }

		// Skip building the ad if the banner alone already rules it out.
		bool printed = false;
		if (processAd(arec)) {
			ClassAd* ad = arec.GetAd();
			if (ad && ad->size() > 0) {
				printed = true;
				bool done = printJobIfConstraint(*ad, constraint, constraintExpr, arec);
				delete ad;
				if (done) break;
			} else {
				delete ad;
				if ( ! arec.GetRawRecord().empty()) {
					printf( "\t*** Warning: Bad history file; skipping malformed ad(s)\n" );
				}
			}
		}

		// No ad was built; still check completion date vs QDate for an early exit.
		if ( ! printed && read_backwards && cluster > 0 && checkMatchJobIdsFound(arec, NULL, true) && ! hasNonJobIdSearch()) {
			break;
		}

		if ((specifiedMatch > 0 && matchCount >= specifiedMatch) || (maxAds > 0 && adCount >= maxAds))
			break;
		if (abort_transfer)
			break;
	}
}

//PRAGMA_REMIND("tj: TODO fix to handle summary print format")
static int set_print_mask_from_stream(
	AttrListPrintMask & print_mask,
	std::string & constraint,
	classad::References & attrs,
	const char * streamid,
	bool is_filename)
{
	std::string messages;
	PrintMaskMakeSettings propt;
	std::vector<GroupByKeyInfo> group_by_keys;
	SimpleInputStream * pstream = NULL;

	FILE *file = NULL;
	if (MATCH == strcmp("-", streamid)) {
		pstream = new SimpleFileInputStream(stdin, false);
	} else if (is_filename) {
		file = safe_fopen_wrapper_follow(streamid, "r");
		if (file == NULL) {
			fprintf(stderr, "Can't open select file: %s\n", streamid);
			return -1;
		}
		pstream = new SimpleFileInputStream(file, true);
	} else {
		pstream = new StringLiteralInputStream(streamid);
	}
	ASSERT(pstream);

	int err = SetAttrListPrintMaskFromStream(
					*pstream,
					NULL,
					print_mask,
					propt,
					group_by_keys,
					NULL,
					messages);
	delete pstream; pstream = NULL;
	if ( ! err) {
		customFormat = true;
		constraint = propt.where_expression;
		if ( ! constraint.empty()) {
			ExprTree *constraintExpr=NULL;
			if ( ! ParseClassAdRvalExpr(constraint.c_str(), constraintExpr)) {
				formatstr_cat(messages, "WHERE expression is not valid: %s\n", constraint.c_str());
				err = -1;
			} else {
				delete constraintExpr;
			}
		}
		if (propt.aggregate) {
			formatstr_cat(messages, "UNIQUE aggregation is not supported.\n");
			err = -1;
		}
		attrs = propt.attrs;
	}
	if ( ! messages.empty()) { fprintf(stderr, "%s", messages.c_str()); }
	return err;
}

//Find and add all epoch files in the given epochDirectory then sort
//based on cluster.proc & backwards/forwards
static void findEpochDirFiles(std::deque<std::string> *epochFiles, const char* epochDirectory){
	std::deque<std::string> searchIds;
	bool oneJob = true;
	int count = 0;
	for(auto& match : jobIdFilterInfo) {
		std::string jobID; //Make jobId to search for .XXX.YY.
		if (match.jid.proc >= 0) { formatstr(jobID,"runs.%d.%d.",match.jid.cluster,match.jid.proc);}
		else { formatstr(jobID,"runs.%d.",match.jid.cluster); oneJob = false; }
		if (++count > 1) { oneJob = false; }
		searchIds.push_back(jobID);
	}

	//Get all the epoch ads we want
	Directory dir(epochDirectory);
	std::string file;
	do {
		//Get file name in directory
		const char *curr = dir.Next();
		file = curr ? curr : "";
		//Check if filename matched job.runs.X.Y.ads
		if (starts_with(file,"job.runs.") && ends_with(file,".ads")) {
			//If no jobID then add all matching epoch ads
			if (cluster > 0) {
				for (const auto& jobID : searchIds) {
					if (file.find(jobID) != std::string::npos) {
						epochFiles->push_back(file);
						if (oneJob) return;
					}
				}
			} else {
				epochFiles->push_back(file);
			}
		}
	} while(file != "");

	//If backwards then reverse the data structure
	if (backwards) { std::reverse(epochFiles->begin(),epochFiles->end()); }
}

static void readHistoryFromDirectory(const char* searchDirectory, const char* constraint, ExprTree *constraintExpr){
	ASSERT(recordSrc != HRS_AUTO);
	printHeader();
	//Make sure match,limit,and/or scanlimit aren't being used with delete function
	if (maxAds != -1 && delete_epoch_ads) {
		fprintf(stderr,"Error: -epoch:d (delete) cannot be used with -scanlimit.\n");
		exit(1);
	}
	else if (specifiedMatch != -1 && delete_epoch_ads) {
		fprintf(stderr,"Error: -epoch:d (delete) cannot be used with -limit or -match.\n");
		exit(1);
	}
	else if (queryTimeout > 0 && delete_epoch_ads) {
		// A timed out scan would delete a partially read epoch file
		fprintf(stderr,"Error: -epoch:d (delete) cannot be used with -timeout.\n");
		exit(1);
	}

	if (!searchDirectory) {
		fprintf(stderr,"Error: No search directory found for locating history files.\n");
		exit(1);
	} else {
		struct stat si = {};
		if ( stat(searchDirectory, &si) != 0 || !(si.st_mode & S_IFDIR) ) {
			fprintf(stderr, "Error: %s is not a valid directory.\n", searchDirectory);
			exit(1);
		}
	}

	std::deque<std::string> recordFiles;
	if (recordSrc == HRS_JOB_EPOCH) { findEpochDirFiles(&recordFiles,searchDirectory); }

	//For each file found read job ads
	for(const auto& file : recordFiles) {
		std::string file_path;
		//Make full path (path+file_name) to read
		if (delete_epoch_ads) {
			/*	If deleting the files then rename the file as before reading
			*	This is to try and prevent a race condition between writing
			*	to the epoch file and reading/deleting it - Cole Bollig 2022-09-13
			*/
			std::string old_name,new_name,base = "READING.txt";
			dircat(searchDirectory,file.c_str(),old_name);
			dircat(searchDirectory,base.c_str(),new_name);
			rename(old_name.c_str(),new_name.c_str());
			dircat(searchDirectory,base.c_str(),file_path);
		} else {
			dircat(searchDirectory,file.c_str(),file_path);
		}
		//Read file
		readHistoryFromFileEx(file_path.c_str(), constraint, constraintExpr, backwards);
		//If deleting then delete the file that was just read.
		if (delete_epoch_ads) {
			int r = remove(file_path.c_str());
			if (r < 0) {
				fprintf(stderr, "Error: Can't delete epoch ad file %s\n", file_path.c_str());
				exit(1);
			}
		}
	}

	printFooter();
	return;
}

static void readHistoryFromSingleFile(bool fileisuserlog, const char *JobHistoryFileName, const char* constraint, ExprTree *constraintExpr) {
	printHeader();

	//If we were passed a specific file name then read that.
	if (fileisuserlog) {
		std::vector<ClassAd*> jobs;
		if ( ! userlog_to_classads(JobHistoryFileName, AddToClassAdList, &jobs, NULL, 0, constraintExpr)) {
			fprintf(stderr, "Error: Can't open userlog %s\n", JobHistoryFileName);
			exit(1);
		}
		printJobAds(jobs);
		
		for (ClassAd* ad : jobs) {
			delete ad;
		}
		jobs.clear();
	} else {
		// If the user specified the name of the file to read, we read that file only.
		readHistoryFromFileEx(JobHistoryFileName, constraint, constraintExpr, backwards);
	}

	printFooter();
	return;
}
