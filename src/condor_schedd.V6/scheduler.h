/***************************************************************
 *
 * Copyright (C) 1990-2010, Condor Team, Computer Sciences Department,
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

// //////////////////////////////////////////////////////////////////////
//
// condor_sched.h
//
// Define class Scheduler. This class does local scheduling and then negotiates
// with the central manager to obtain resources for jobs.
//
// //////////////////////////////////////////////////////////////////////

#ifndef _CONDOR_SCHED_H_
#define _CONDOR_SCHED_H_

#include <map>
#include <set>
#include <unordered_set>
#include <unordered_map>
#include <queue>

#include "dc_collector.h"
#include "daemon.h"
#include "daemon_list.h"
#include "condor_classad.h"
#include "condor_io.h"
#include "proc.h"
#include "prio_rec.h"
#include "HashTable.h"
#include "write_user_log.h"
#include "autocluster.h"
#include "enum_utils.h"
#include "self_draining_queue.h"
#include "schedd_cron_job_mgr.h"
#include "env.h"
#include "condor_crontab.h"
#include "condor_timeslice.h"
#include "condor_claimid_parser.h"
#include "transfer_queue.h"
#include "timed_queue.h"
#include "schedd_stats.h"
#include "condor_holdcodes.h"
#include "job_transforms.h"
#include "history_queue.h"
#include "live_job_counters.h"

#include <utility>
#include <string>
#include <optional>
#include "catalog_utils.h"
#include "common_files_check_registry.h"

#ifdef WIN32
 // use the condor_spool_input tool as the schedd side for spooling input (instead of Create_Thread - i.e. fork)
 #define USE_EXEC_FOR_SPOOLING_INPUT 1
#endif

extern  int         STARTD_CONTACT_TIMEOUT;
const	int			NEGOTIATOR_CONTACT_TIMEOUT = 30;

#define DEFAULT_MAX_JOB_QUEUE_LOG_ROTATIONS 1

extern	DLL_IMPORT_MAGIC char**		environ;

extern char const * const HOME_POOL_SUBMITTER_TAG;

void AuditLogNewConnection( int cmd, Sock &sock, bool failure );
bool removeOtherJobs(int cluster_id, int proc_id);

// StartJobs() doesn't always try to start a shadow, and when it
// doesn't, we need to know, so we don't report that it didn't.
enum class SJ : int {
	SUCCEEDED,
	FAILED,
	DID_NOT_TRY,
};

//
// Given a ClassAd from the job queue, we check to see if it
// has the ATTR_SCHEDD_INTERVAL attribute defined. If it does, then
// then we will simply update it with the latest value
// This needs to be here because it causes problems in schedd_main.C 
// with new compilers (gcc 4.1+)
//
class JobQueueJob;
extern int updateSchedDInterval( JobQueueJob*, const JOB_ID_KEY&, void* );

class JobQueueCluster;
class JobQueueJobSet;
class JobQueueBase;
class JobQueueUserRec;
class TransactionWatcher;

//typedef std::set<JOB_ID_KEY> JOB_ID_SET;
class LocalJobRec {
  public:
	int			prio;
	JOB_ID_KEY 	job_id;

	LocalJobRec(int _prio, JOB_ID_KEY _job_id) :
		prio(_prio),
		job_id(_job_id)
	{}
	bool operator<(const LocalJobRec& rhs) const {
		// We want LocalJobRec objects to run in priority order, but when two
		// records have equal priority, they run in order of submission which we
		// infer from the cluster.proc pair (lower numbers go first)
		if(this->prio == rhs.prio) {
			if(this->job_id.cluster == rhs.job_id.cluster) {
				return this->job_id.proc < rhs.job_id.proc;
			}
			return this->job_id.cluster < rhs.job_id.cluster;
		}
		// When sorting in priority order, higher numbers go first
		return this->prio > rhs.prio;
	}
};

bool jobLeaseIsValid( ClassAd* job, int cluster, int proc );

class match_rec;

#include "cxfer_state.h"

struct shadow_rec
{
    int             pid;
    PROC_ID         job_id;
	int				universe;
    match_rec*	    match;
    bool            preempted;
	bool            preempt_pending;
	bool			ocu_time_limit_vacated{false};	// checkOCUTimeLimits() has vacated this run
	int				removed;
	bool			isZombie;	// added for Maui by stolley
	bool			is_reconnect;
	bool			reconnect_done; // could be success or failure
		//
		// This flag will cause the schedd to keep certain claim
		// attributes for jobs with leases during a graceful shutdown
		// This ensures that the job can reconnect when we come back up
		//
	bool			keepClaimAttributes;

	PROC_ID			prev_job_id;
	Stream*			recycle_shadow_stream;
	bool			exit_already_handled;
	char*			secret; // Secret provided to spawned daemon for authorization of commands with tools

	// Common transfer management.
	ListOfCatalogs cxfer_catalogs;
	CXFER_STATE cxfer_state {CXFER_STATE::INVALID};
	ClassAd * matchInfo {nullptr};

	// For transfer shadows; see common_files_check_registry.h.
	CommonFilesStagingRecord cxfer_check;

	shadow_rec();
	~shadow_rec();
};


struct SubmitterFlockCounters {
  int JobsRunning{0};
  int WeightedJobsRunning{0};
  int JobsIdle{0};
  int WeightedJobsIdle{0};
};

// counters within the SubmitterData struct that are cleared and re-computed by count_jobs.
struct SubmitterCounters {
  int JobsRunning;
  int JobsIdle;
  double WeightedJobsRunning;
  double WeightedJobsIdle;
  int JobsHeld;
  int JobsFlocked;
  int SchedulerJobsRunning; // Scheduler Universe (i.e dags)
  int SchedulerJobsIdle;    // Scheduler Universe (i.e dags)
  int LocalJobsRunning; // Local universe
  int LocalJobsIdle;    // Local universe
  int OCUClaims; // OCU Claims held indefinitely by this submitter
  int OCUClaimsBorrowed; // OCU Claims in use by someone other than the owner
  int OCUWantedJobs; // Total number of idle+running jobs that want an OCU claim
  int OCURunningJobs; // Running number of jobs that want an OCU Claim
  int Hits;  // used in the mark/sweep algorithm of count_jobs to detect Owners that no longer have any jobs in the queue.
  int JobsCounted; // smaller than Hits by the number of match recs for this Owner.
//  int JobsRecentlyAdded; // zeroed on each sweep, incremented on submission.
  void clear_job_counters() { memset(this, 0, sizeof(*this)); }
  SubmitterCounters()
	: JobsRunning(0)
	, JobsIdle(0)
	, WeightedJobsRunning(0)
	, WeightedJobsIdle(0)
	, JobsHeld(0)
	, JobsFlocked(0)
	, SchedulerJobsRunning(0), SchedulerJobsIdle(0)
	, LocalJobsRunning(0), LocalJobsIdle(0)
	, OCUClaims(0)
	, OCUClaimsBorrowed(0)
	, OCUWantedJobs(0)
	, OCURunningJobs(0)
	, Hits(0)
	, JobsCounted(0)
//	, JobsRecentlyAdded(0)
  {}
};

// The schedd will have one of these records for each SUBMITTER, the submitter name is the
// same as the owner name for jobs that have no NiceUser or AccountingGroup attribute.
// This record is used to construct submitter ads. 
struct SubmitterData {
  std::string name;
  const char * Name() const { return name.empty() ? "" : name.c_str(); }
  bool empty() const { return name.empty(); }
  SubmitterCounters num;
  std::unordered_map<std::string, SubmitterFlockCounters> flock; // Per-pool flock information
  std::unordered_set<std::string> owners; // Number of unique owners observed using this submitter.
  time_t LastHitTime; // records the last time we incremented num.Hit, use to expire Owners
  // Time of most recent change in flocking level or
  // successful negotiation at highest current flocking
  // level.
  int FlockLevel{0};
  int OldFlockLevel{0};
  time_t NegotiationTimestamp{0}; // used to grow the flock level because the near negotiators are not finding matches
  time_t lastUpdateTime{0};  // the last time we sent updates to the collector
  int  lastUpdateNumIdle{0}; // number of idle jobs sent with the last update
  bool isOwnerName{false}; // the name of this submitter record is the same as the name of an owner record.
  bool absentUpdateSent{false};
  bool skipNegotiation{false};
  std::set<int> PrioSet; // Set of job priorities, used for JobPrioArray attr
  SubmitterData() = default;
};

typedef std::map<std::string, SubmitterData> SubmitterDataMap;

class JobQueueUserRec;
class JobQueueProjectRec;
typedef JobQueueUserRec OwnerInfo;
typedef std::map<std::string, JobQueueUserRec*> OwnerInfoMap;
typedef std::map<std::string, JobQueueProjectRec*, classad::CaseIgnLTStr> ProjectInfoMap;
// attribute of the JobQueueUserRec to use as the Name() and key value of the OwnerInfo struct
constexpr int  CONDOR_USERREC_ID = 1;
constexpr int  LAST_RESERVED_USERREC_ID = CONDOR_USERREC_ID;

class match_rec
{
 public:
	match_rec(char const* claimid, char const* peer, const JOB_ID_KEY & jid,
		const ClassAd*, char const* user, char const* pool, bool is_dedicated);
	~match_rec();

	// match_rec cannot be safely copied or assigned or moved
	match_rec(const match_rec &) = delete;
	match_rec& operator=(const match_rec& other) = delete;
	match_rec& operator=(match_rec&& other) = delete;

	char * peer{nullptr}; //sinful address of startd
	char * user{nullptr};
	char * pool{nullptr}; // negotiator hostname if flocking; else empty
	shadow_rec * shadowRec{nullptr};

		// if match is currently active, this is the job id of the
		// running job associated with this match; otherwise,
		// it is {origcluster,-1}
		// NOTE: use SetMrecJobID() to change cluster and proc,
		// because this updates the index of matches by job id.
	PROC_ID jid{0,0};
	int origcluster{0}; // cluster of the job we used to obtain the match (set in constructor)
	int status{0};
	int num_exceptions{0};
	int keep_while_idle{0}; // number of seconds to hold onto an idle claim
	time_t idle_timer_deadline{0}; // if the above is nonzero, abstime to hold claim
	time_t entered_current_status{0};
	time_t last_alive{time(0)};
	PROC_ID m_now_job{0,0};
	PROC_ID ocu_originator{0,0}; // procid of the ocu claimer job when is_ocu is true

	ClassAd * my_match_ad{nullptr};
	ClassAd m_added_attrs;

	bool is_dedicated{false}; // true if this match belongs to ded. sched.
	bool allocated{false}; // For use by the DedicatedScheduler
	bool scheduled{false}; // For use by the DedicatedScheduler
	bool needs_release_claim{false};
	bool use_sec_session{false};
	bool made_sec_session{false};
	bool is_ocu{false}; // when true, hold forever, hand out to others
	bool is_bundle{false}; // when true, this claim is held for a slot bundle
	int  bundle_cluster{-1}; // job cluster of the bundle this claim belongs to
	bool bundle_counted{false}; // true once this claim was counted as satisfied
	bool m_claim_pslot{false};
	int  m_multi_slot{0}; // when > 1, this is a multi-slot claim request

	std::shared_ptr<DCMsgCallback> claim_requester;

		// Set the mrec status to the given value (also updates
		// entered_current_status)
	void	setStatus( int stat );

	void makeDescription();
	const char *description() const { return m_description.c_str(); }

	const char *claimId() const { return claim_id ? claim_id : ""; } // empty rather than null to match old ClaimIdParser
	const char *publicClaimId(std::string &buf) const { return claim_id_parser.publicClaimId(buf); }
	const char *secSessionId(std::string &buf) const { return claim_id_parser.secSessionId(buf); }

protected:
	char * claim_id{nullptr}; // the claimid of a match rec is immutable
	ClaimIdParserLite claim_id_parser; // a parser for the above claim_id
	std::string m_description;

};

struct GridUserIdentity {
	GridUserIdentity() = default;
	GridUserIdentity(JobQueueJob& job_ad);

	auto operator<=>(const GridUserIdentity&) const = default;
	
	const JobQueueUserRec* m_ownerinfo{nullptr};
	std::string m_auxid;
};


struct GridJobCounts {
	GridJobCounts() : GridJobs(0), UnmanagedGridJobs(0) { }
	unsigned int GridJobs;
	unsigned int UnmanagedGridJobs;
};

enum MrecStatus {
    M_UNCLAIMED,
	M_STARTD_CONTACT_LIMBO,  // after contacting startd; before recv'ing reply
	M_CLAIMED,
    M_ACTIVE
};


namespace std
{
	template<> struct hash<std::pair<std::string, std::string>>
	{
		typedef std::pair<std::string, std::string> argument_type;
		typedef std::size_t result_type;
		result_type operator()(argument_type const& input) const noexcept
		{
			result_type const h1 ( std::hash<std::string>{}(input.first) );
			result_type const h2 ( std::hash<std::string>{}(input.second) );
			return h1 ^ (h2 << 1);
		}
	};
}

class PoolSubmitterMap
{
public:
	void AddSubmitter(const std::string &pool, const std::string &submitter, time_t now) {
		m_map[std::make_pair(pool, submitter)] = now + 1200;
	}

	bool IsSubmitterValid(const std::string &pool, const std::string &submitter, time_t now) const {
		auto iter = m_map.find({pool, submitter});
		if (iter == m_map.end()) {
			return false;
		}
		return iter->second > now;
	}

	void Cleanup(time_t now) {
		for (auto it = m_map.begin(); it != m_map.end();) {
			if (it->second <= now) {
				it = m_map.erase(it);
			} else {
				++it;
			}
		}
	}

private:
	std::unordered_map<std::pair<std::string, std::string>, time_t> m_map;
};

class PreparingTaskInstance : public ServiceData
{
public:
	/// Constructor
	PreparingTaskInstance() = default;
	PreparingTaskInstance (const JOB_ID_KEY & jid, std::string_view taskname)
		: _jobid(jid), _task(taskname) {}

	auto operator<=>(const PreparingTaskInstance& ti) const {
		if (auto cmp = _jobid <=> ti._jobid; cmp != 0) {
			return cmp;
		}
		return _task <=> ti._task;
	}
	bool operator==(const PreparingTaskInstance& ti) const {
		return _jobid == ti._jobid && _task == ti._task;
	}

	// Comparison function for use with SelfDrainingQueue.
	// Used to determine if another task is already in the queue.
	// so we don't want to look at the whole class, only the job and task name.
	virtual int ServiceDataCompare( ServiceData const* other ) const {
		if ( ! other) return -1;
		const PreparingTaskInstance & lhs = *(const PreparingTaskInstance *)(this);
		const PreparingTaskInstance & rhs = *(const PreparingTaskInstance *)(other);
		if (lhs._jobid < rhs._jobid) return -1;
		if (lhs._jobid == rhs._jobid) {
			if (lhs._task.size() < rhs._task.size()) return -1;
			if (lhs._task < rhs._task) return -1;
			if (lhs._task == rhs._task) return 0;
		}
		return 1;
	}

	JOB_ID_KEY _jobid{0,0};
	std::string _task;
};

// Virtual class that each distinct Preparing task pattern derives from
class PreparingTaskDescription
{
public:
	// return the record scope for this task type. i.e. ClusterAd, UserAd/ProjectAd or JobAd scope
	virtual bool in_scope(const JOB_ID_KEY & jid) = 0;
	virtual bool matches(const ClassAd & ad) = 0;
	// returns true if not needed or it was completed trivialy by this function
	virtual bool do_trivialy(const JOB_ID_KEY & jid) = 0;
	enum TaskResult { NotDone=0, Done=1, Pending=2, Abort=3 };
	virtual TaskResult do_task(JobQueueBase * ad, PreparingTaskInstance & ti, TransactionWatcher & txn, CondorError* errstack=nullptr) = 0;
	// returns a new preparing task to be queued
	virtual PreparingTaskInstance * new_task(const JOB_ID_KEY & jid) = 0;
	// config/reconfig the preparing task description
	virtual void config() = 0;
	PreparingTaskDescription(std::string_view tag) : _tag(tag) {};
	virtual ~PreparingTaskDescription() {};
	const std::string & tag() { return _tag; }
protected:
	std::string _tag{}; // param tag.  the task config tag
};

// the null preparing task is used for configured tasks that do not have a valid configuration
// so we can be sure that all configured tasks have a task description object in the map.
class NullPreparingTask : public PreparingTaskDescription
{
public:
	virtual bool in_scope(const JOB_ID_KEY & ) { return false; }
	virtual bool matches(const ClassAd & ) { return false; }
	virtual bool do_trivialy(const JOB_ID_KEY & ) { return true; }
	virtual TaskResult do_task(JobQueueBase * , PreparingTaskInstance & , TransactionWatcher & , CondorError* =nullptr) { return Done; }
	virtual PreparingTaskInstance * new_task(const JOB_ID_KEY & jid) { return new PreparingTaskInstance(jid, _tag); }
	virtual void config() {}
	NullPreparingTask(std::string_view tag) : PreparingTaskDescription(tag) {};
	virtual ~NullPreparingTask() {};
};

class UserTokenPreparingTask : public PreparingTaskDescription
{
public:
	virtual bool in_scope(const JOB_ID_KEY & jid);
	virtual bool matches(const ClassAd & ad);
	virtual bool do_trivialy(const JOB_ID_KEY & jid);
	virtual TaskResult do_task(JobQueueBase * ad, PreparingTaskInstance & ti, TransactionWatcher & txn, CondorError* errstack=nullptr);
	virtual PreparingTaskInstance * new_task(const JOB_ID_KEY & jid);
	virtual void config();
	UserTokenPreparingTask(std::string_view tag) : PreparingTaskDescription(tag) {};
	virtual ~UserTokenPreparingTask() {};
};

// A preparing task that just delays, this is mostly for testing.
class TimeDelayPreparingTask : public PreparingTaskDescription
{
public:
	virtual bool in_scope(const JOB_ID_KEY & jid);
	virtual bool matches(const ClassAd & ) { return true; }
	virtual bool do_trivialy(const JOB_ID_KEY & ) { return false; };
	virtual TaskResult do_task(JobQueueBase * ad, PreparingTaskInstance & ti, TransactionWatcher & txn, CondorError* errstack=nullptr);
	virtual PreparingTaskInstance * new_task(const JOB_ID_KEY & jid);
	virtual void config();
	enum DelayScope { Cluster=-1, Job=0, User=2 };
	TimeDelayPreparingTask(std::string_view tag, DelayScope _scope=Cluster) : PreparingTaskDescription(tag), delay_scope(_scope) {};
	virtual ~TimeDelayPreparingTask() {};
protected:
	DelayScope delay_scope{DelayScope::Cluster};
};

class ExecProcessPreparingTask : public PreparingTaskDescription
{
public:
	virtual bool in_scope(const JOB_ID_KEY & jid);
	virtual bool matches(const ClassAd & ad);
	virtual bool do_trivialy(const JOB_ID_KEY & jid);
	virtual TaskResult do_task(JobQueueBase * ad, PreparingTaskInstance & ti, TransactionWatcher & txn, CondorError* errstack=nullptr);
	virtual PreparingTaskInstance * new_task(const JOB_ID_KEY & jid);
	virtual void config();
	ExecProcessPreparingTask(std::string_view tag) : PreparingTaskDescription(tag) {};
	virtual ~ExecProcessPreparingTask() {};
};

// These are the args to contactStartd that get stored in the queue.
class ContactStartdArgs
{
public:
	ContactStartdArgs( char const* the_claim_id, char const *extra_claims, const char* sinful, bool is_dedicated );
	~ContactStartdArgs();

	char*		claimId( void )		{ return csa_claim_id; };
	char*		extraClaims( void )	{ return csa_extra_claims; };
	char*		sinful( void )		{ return csa_sinful; }
	bool		isDedicated() const		{ return csa_is_dedicated; }

private:
	char *csa_claim_id;
	char *csa_extra_claims;
	char *csa_sinful;
	bool csa_is_dedicated;
};


#define USE_VANILLA_START 1

class VanillaMatchAd : public ClassAd
{
	public:
		/// Default constructor
	VanillaMatchAd() {};
	virtual ~VanillaMatchAd();

	bool Insert(const std::string &attr, ClassAd*ad);
	bool EvalAsBool(ExprTree *expr, bool def_value);
	bool EvalExpr(ExprTree *expr, classad::Value &val);
	void Init(ClassAd* slot_ad, const OwnerInfo* powni, JobQueueJob * job);
	void Reset();
private:
	ClassAd owner_ad;
};

// True if this job asked to join a slot bundle ("+IsBundle = true") and its
// owner is permitted to create one.  Defined in schedd.cpp.
bool jobIsBundleJob(JobQueueJob * job);

class JobSets; // forward reference - declared in jobsets.h
class OCU; // forward reference - declared in qmgmt.h

// A slot bundle: N slots that all match one resource request, held by the
// schedd as idle claims until all N are in hand, at which point the bundle's
// jobs are allowed to run on them.
//
// A bundle is not created explicitly; it *is* a job cluster whose jobs carry
// IsBundle = true (a normal submission with "+IsBundle = true").  N is the
// number of live (idle or running) jobs in the cluster, so the bundle lives
// exactly as long as its jobs do: as each job leaves the queue its slot is
// released, and when the last one goes the bundle disappears.
//
// The schedd is authoritative: it re-injects each incomplete bundle into the
// negotiation Resource Request List every cycle with a count of N minus the
// claims already held, and stops when the bundle is full.
struct BundleRequest {
	int cluster = 0;            // the job cluster that *is* this bundle
	std::string bundle_id;      // <schedd-name>#<cluster>, for display/slot ads
	std::string owner;          // owner of the bundle's jobs
	PROC_ID rep_jid{-1,-1};     // a live job of the cluster, used as the
	                            // resource-request template for negotiating
	                            // and claiming
	int num_requested = 0;      // N: live jobs in the cluster == slots wanted
	int num_satisfied = 0;      // claims currently held (claimed) for this bundle
	int num_inflight = 0;       // matches granted but not yet claimed (in flight)
	int census = 0;             // live jobs counted by the in-progress queue walk
	time_t qdate = 0;           // ATTR_Q_DATE of the bundle's cluster.

	// Slots we still need the negotiator to hand us this cycle.
	int remaining() const {
		int r = num_requested - num_satisfied - num_inflight;
		return r > 0 ? r : 0;
	}
	// True once every job of the bundle has a slot waiting for it.
	bool isComplete() const { return num_satisfied >= num_requested; }
};

class Scheduler : public Service
{
  public:

	Scheduler();
	~Scheduler();

	std::set<match_rec *>  all_match_recs;
	std::set<shadow_rec *> all_shadow_recs;

	void logCatalogToShadowMap( const char * leader = "logCatalogToShadowMap()" );

	// initialization
	void			Init();
	void			Register();
	void			RegisterTimers();

	// maintainence
	void			timeout( int timerID = -1 );
	void			reconfig();
	void			shutdown_fast();
	void			shutdown_graceful();
	void			schedd_exit();
	void			release_idle_claims_for_exit();
	void			invalidate_ads();
	void			update_local_ad_file(); // warning, may be removed

	// negotiation
	int				negotiatorSocketHandler(Stream *);
	int				negotiate(int, Stream *);
	void			negotiationFinished( char const *owner, char const *remote_pool, bool satisfied );

	int				external_reschedule_request(int, Stream *);
	int				reschedule_negotiator();
	void			reschedule_negotiator_timer( int /* timerID */ ) { reschedule_negotiator(); }

	void			release_claim(int, Stream *);
	// I think this is actually a serious bug...
	int				release_claim_command_handler(int i, Stream * s) { release_claim(i, s); return 0; }

	AutoCluster		autocluster;
		// send a reschedule command to the negotiatior unless we
		// have recently sent one and not yet heard from the negotiator
	void			sendReschedule( int timerID = -1 );
		// call this when state of job queue has changed in a way that
		// requires a new round of negotiation
	void            needReschedule();

	// [IPV6] These two functions are never called by others.
	// It is non-IPv6 compatible, though.
	void			send_all_jobs(ReliSock*, struct sockaddr_in*);
	void			send_all_jobs_prioritized(ReliSock*, struct sockaddr_in*);

	JobTransforms	jobTransforms;
	friend	int		NewProc(int cluster_id);
	friend	int		count_a_job(JobQueueBase*, const JOB_ID_KEY&, void* );
//	friend	void	job_prio(ClassAd *);
	void			AddRunnableLocalJobs();
	bool			IsLocalJobEligibleToRun(JobQueueJob* job);
	friend	int		updateSchedDInterval(JobQueueJob*, const JOB_ID_KEY&, void* );
    friend  void    add_shadow_birthdate(int cluster, int proc, bool is_reconnect);
	void			display_shadow_recs();
	int				actOnJobs(int, Stream *);
	int				getChildConctactInfo(int /*cmd*/, Stream * s);
	void            enqueueActOnJobMyself( PROC_ID job_id, JobAction action, bool log );
	int             actOnJobMyselfHandler( ServiceData* data );
	int				updateGSICred(int, Stream* s);
	void            setNextJobDelay( ClassAd *job_ad, ClassAd *machine_ad );
	int				spoolJobFiles(int, Stream *);
	static int		spoolJobFilesWorkerThread(void *, Stream *);
	static int		transferJobFilesWorkerThread(void *, Stream *);
	static int		generalJobFilesWorkerThread(void *, Stream *);
	pid_t			spawnJobFilesWorker(void*, Stream*, int reaper_id);
	int				spoolJobFilesReaper(int,int);
	int				transferJobFilesReaper(int,int);
	void			PeriodicExprHandler( int timerID = -1 );
	void			addCronTabClassAd( JobQueueJob* );
	void			addCronTabClusterId( int );
	void			indexAJob(JobQueueJob* job, bool loading_job_queue=false);
	void			removeJobFromIndexes(const JOB_ID_KEY& job_id, int job_prio=0);
	int				RecycleShadow(int cmd, Stream *stream);
	void			finishRecycleShadow(shadow_rec *srec);
	int				CmdDirectAttach(int cmd, Stream* stream);
	// Mint an AP-signed IDTOKEN granting the CONTROLLER capability, returned
	// to an authorized caller so it can make this AP an EP's controller.
	int				CmdRequestControllerToken(int cmd, Stream* stream);
	// Record (or, when Remove is set, forget) that this AP is the controller
	// of an EP.  Called by the "htcondor ep controller" CLI after the EP has
	// accepted the relationship.  The controller relationship is distinct from
	// a claim: it grants eviction authority over the whole EP and holds no job.
	int				CmdRegisterControlledEP(int cmd, Stream* stream);
	// Return the list of EPs this AP currently controls (one ad each).
	int				CmdQueryControlledEPs(int cmd, Stream* stream);

	int			FindGManagerPid(PROC_ID job_id);

	// match managing
	int 			publish( ClassAd *ad );
	void			OptimizeMachineAdForMatchmaking(ClassAd *ad);
	match_rec*		AddMrec(
		const char * claim_id,
		const char * addr,
		const JOB_ID_KEY& jid,
		const ClassAd* matchAd,
		const char * user,
		const char * pool,
		const ClassAd* extraAttrs = nullptr, // extra attrs sent by negotiator
		match_rec **pre_existing = nullptr);
	// support for START_VANILLA_UNIVERSE
	ExprTree *      flattenVanillaStartExpr(JobQueueJob * job, const OwnerInfo* powni);
	bool            jobCanUseMatch(JobQueueJob * job, ClassAd * slot_ad, const char * pool, const char *&because); // returns true when START_VANILLA allows this job to run on this match
	bool            jobCanNegotiate(JobQueueJob * job, const char *&because); // returns true when START_VANILLA allows this job to negotiate
	bool            vanillaStartExprIsConst(VanillaMatchAd &vad, bool &bval);
	bool            evalVanillaStartExpr(VanillaMatchAd &vad);

	// All deletions of match records _MUST_ go through DelMrec() to ensure
	// proper cleanup.
    int         	DelMrec(char const*);
    int         	DelMrec(match_rec*);
    int         	unlinkMrec(match_rec*);
	match_rec*      FindMrecByJobID(PROC_ID);
	match_rec*      FindMrecByClaimID(char const *claim_id);
	void            CleanupMatchForJobExit(const shadow_rec *srec);
	void            SetMrecJobID(match_rec *rec, int cluster, int proc);
	void            SetMrecJobID(match_rec *match, PROC_ID job_id);
	shadow_rec*		FindSrecByPid(int);
	shadow_rec*		FindSrecByProcID(PROC_ID);
	void			RemoveShadowRecFromMrec(shadow_rec*);
	void            sendSignalToShadow(pid_t pid,int sig,PROC_ID proc);
	void			ExpediteStartJobs() const;
	void			StartJobs( int timerID = -1 );
	void			StartJob(match_rec *rec);
	void			StartJobFailed(match_rec * rec, PROC_ID id);
	void			checkClaimLeases( int timerID = -1 );
	void			RecomputeAliveInterval(int cluster, int proc);
	void			StartJobHandler( int timerID = -1 );
	void			addRunnableJob( shadow_rec* );
	void			spawnShadow( shadow_rec* );
	void			spawnLocalStarter( shadow_rec* );
	bool			claimLocalStartd();
	bool			isStillRunnable( int cluster, int proc, int &status );

	WriteUserLog*	InitializeUserLog(const JobQueueJob* ad);
	bool			WriteSubmitToUserLog(const JobQueueJob* job, bool do_fsync, const char * warning );
	bool			WriteAbortToUserLog(const JobQueueJob* job);
	bool			WriteHoldToUserLog(const JobQueueJob* job);
	bool			WriteReleaseToUserLog(const JobQueueJob* job);
	bool			WriteExecuteToUserLog(const JobQueueJob* job, const char* sinful = NULL);
	bool			WriteEvictToUserLog(const JobQueueJob* job, bool checkpointed = false);
	bool			WriteTerminateToUserLog(const JobQueueJob* job, int status);
	bool			WriteRequeueToUserLog(const JobQueueJob* job, int status, const char * reason);
	bool			WriteAttrChangeToUserLog(const JobQueueJob* job, const char* attr, const char* attr_value, const char* old_value);
	bool			WriteClusterSubmitToUserLog(const JobQueueCluster* cluster, bool do_fsync );
	bool			WriteClusterRemoveToUserLog(const JobQueueCluster* cluster, bool do_fsync );
	bool			WriteFactoryPauseToUserLog(const JobQueueCluster* cluster, int hold_code, const char * reason, bool do_fsync=false ); // write pause or resume event.

	int				receive_startd_alive(int cmd, Stream *s) const;
	void			InsertMachineAttrs( int cluster, int proc, ClassAd *machine, bool do_rotation );
		// Public startd socket management functions
	void            checkContactQueue( int timerID = -1 );

		/** Used to enqueue another set of information we need to use
			to contact a startd.  This is called by both
			Scheduler::negotiate() and DedicatedScheduler::negotiate()
			once a match is made.  This function will also start a
			timer to check the contact queue, if needed.
			@param args A structure that holds all the information
			@return true on success, false on failure (to enqueue).
		*/
	bool			enqueueStartdContact( ContactStartdArgs* args );

		/** Set a timer to call checkContactQueue() in the near future.
			This is called when we get new matches and when existing
			attempts to contact startds finish.
		*/
	void			rescheduleContactQueue();

		/** Registered in contactStartdConnected, this function is called when
			the startd replies to our request.  If it replies in the 
			positive, the mrec->status is set to M_ACTIVE, else the 
			mrec gets deleted.  The 'sock' is de-registered and deleted
			before this function returns.
			@param sock The sock with the startd's reply.
			@return FALSE on denial/problems, TRUE on success
		*/
	int             startdContactSockHandler( Stream *sock );

		/** Registered in contactStartd, this function is called when
			the non-blocking connection is opened.
			@param sock The sock with the connection to the startd.
			@return FALSE on denial/problems, KEEP_STREAM on success
		*/
	int startdContactConnectHandler( Stream *sock );

		/** Used to enqueue another disconnected job that we need to
			spawn a shadow to attempt to reconnect to.
		*/
	bool			enqueueReconnectJob( PROC_ID job );
	void			checkReconnectQueue( int timerID = -1 );
	void			makeReconnectRecords( const PROC_ID & job, const ClassAd* match_ad );

	bool	spawnJobHandler( int cluster, int proc, shadow_rec* srec );
	bool 	enqueueFinishedJob( int cluster, int proc );


		// Useful public info
	char*			shadowSockSinful( void ) { return MyShadowSockName; };
	int				aliveInterval( void ) const { return alive_interval; };
	char*			uidDomain( void ) { return UidDomain; };
	const std::string & genericCEDomain() { return GenericCEDomain; }
	std::string 		accountingDomain() const { return AccountingDomain; };
	int				getMaxMaterializedJobsPerCluster() const { return MaxMaterializedJobsPerCluster; }
	bool			getAllowLateMaterialize() const { return AllowLateMaterialize; }
	bool			getNonDurableLateMaterialize() const { return NonDurableLateMaterialize; }
	const ClassAd & getUserRecDefaultsAd() const { return m_userRecDefaultsAd; }
	const ClassAd & getProjectRecDefaultsAd() const { return m_projectRecDefaultsAd; }
	const ClassAd * getExtendedSubmitCommands() const { return &m_extendedSubmitCommands; }
	const std::string & getExtendedSubmitHelpFile() const { return m_extendedSubmitHelpFile; }
	bool			getEnableJobQueueTimestamps() const { return EnableJobQueueTimestamps; }
	int				getMaxJobsRunning() const { return MaxJobsRunning; }
	int				getJobsTotalAds() const { return JobsTotalAds; };
	int				getMaxJobsSubmitted() const { return MaxJobsSubmitted; };
	int				getMaxJobsPerOwner() const { return MaxJobsPerOwner; }
	int				getMaxJobsPerSubmission() const { return MaxJobsPerSubmission; }

		// Used by the GridUserIdentity class and some others
	const ExprTree*	getGridParsedSelectionExpr() const
					{ return m_parsed_gridman_selection_expr; };
	const char*		getGridUnparsedSelectionExpr() const
					{ return m_unparsed_gridman_selection_expr; };


		// Used by the DedicatedScheduler class
	void 			swap_space_exhausted();
	void			delete_shadow_rec(int);
	void			delete_shadow_rec(shadow_rec *rec);
	shadow_rec*     add_shadow_rec( int pid, const PROC_ID &, int univ, match_rec*,
									const char* secret );
	shadow_rec*		add_shadow_rec(shadow_rec*);
	void			add_shadow_rec_pid(shadow_rec*);
	void			HadException( match_rec*, shadow_rec * = NULL );

		// Used to manipulate the "extra ads" (read:Hawkeye)
		// adlist_replace() assumes ownership of newAd object
	void adlist_register( const char *name );
	void adlist_replace( const char *name, ClassAd *newAd );
	void adlist_delete( const char *name );
	void adlist_publish( ClassAd *resAd );

		// Used by both the Scheduler and DedicatedScheduler during
		// negotiation
	bool canSpawnShadow();
	int shadowsSpawnLimit();

	void WriteRestartReport( int timerID = -1 );

	int				shadow_prio_recs_consistent();
	void			mail_problem_message();
	bool            FindRunnableJobForClaim(match_rec* mrec, PROC_ID & new_job_id);

	bool usesLocalStartd() const { return m_use_startd_for_local;}

	//
	// Verifies that the new clusters created in the current transaction
	// each pass each submit requirement.
	//
	bool	shouldCheckSubmitRequirements();
	int		checkSubmitRequirements( ClassAd * procAd, CondorError * errorStack );

	// generic statistics pool for scheduler, in schedd_stats.h
	ScheddStatistics stats;
	ScheddOtherStatsMgr OtherPoolStats;

	// live counters for running/held/idle jobs
	LiveJobCounters liveJobCounts; // job counts that are always up-to-date with the committed job state

	// fsync tracking by user
	std::map<std::string, stats_entry_probe<double>> FsyncRuntimes;


	// the significant attributes that the schedd belives are absolutely required.
	// This is NOT the effective set of sig attrs we get after we talk to negotiators
	// it is the basic set needed for correct operation of the Schedd: Requirements,Rank,
	classad::References MinimalSigAttrs;

	int		nextUnusedUserRecId();
	JobQueueUserRec * jobqueue_newUserRec(int userrec_id, const char * mytype);
	void jobqueue_deleteUserRec(JobQueueUserRec * uad);
	void jobqueue_deleteProject(JobQueueProjectRec * pjad);
	void mapPendingOwners(); // pending owners can be either userrec or projectrec
	// these are used during startup to handle the case where jobs have Owner/User attributes but
	// there is no persistnt JobQueueUserRec in the job_queue
	const std::map<int, OwnerInfo*> & queryPendingOwners() { return pendingOwners; }
	void clearPendingOwners();
	bool HasPersistentOwnerInfo() const { return EnablePersistentOwnerInfo; }
	bool HasPersistentProjectInfo() const { return EnablePersistentProjectInfo; }
	void deleteZombieOwners(); // delete all zombies (called on shutdown)
	void purgeZombieOwners();  // delete unreferenced zombies (called in count_jobs)
	const OwnerInfo * insert_owner_const(const char*, CondorError* errstack=nullptr);
	const OwnerInfo * lookup_owner_const(const char*);
	// make sure that the ownerInfo has a valid OsUser, assiging a generic one if needed.
	const char *    solidify_os_user(const OwnerInfo *, CondorError* errstack=nullptr);
	// make sure that a job object has a submitter record pointer
	const SubmitterData * get_submitter(JobQueueJob * job) {
		SubmitterData * subdat = nullptr;
		if (job) { get_submitter_and_owner(job, subdat); }
		return subdat;
	}
	void incrementRecentlyAdded(OwnerInfo * ownerinfo);
	JobQueueProjectRec * find_projectinfo(const char * project_name);
	JobQueueProjectRec * get_projectinfo(JobQueueJob * job);
	// find a project record or insert a pending project record
	JobQueueProjectRec * insert_projectinfo(const char * project_name);

	// called in CheckTransaction for each new job, to give a chance to add Preparing state tasks
	// to the transaction. This function ads to the current transaction, and also modifies the ad to agree.
	// The ad will be subsequently passed to transforms if post_transform is false.
	// The ad can be a cluster ad.  New cluster ads in the transaction are guaranteed to be passed to
	// this function before any job ads in the transaction. New proc ads passed to this function have
	// been temporarily chained to a cluster ad (possibly a new, uncommitted one)
	bool hasPreparingTasks() { return ! preptask_list.empty(); }
	bool addPreparingTasksToNewJobInTransaction(const JOB_ID_KEY & jid, ClassAd & ad);
	bool finalizePreparingTasksForNewJobInTransaction(const JOB_ID_KEY & jid, ClassAd & ad, bool has_spooling_hold);
	void enqueueNextPreparingTask(JobQueueJob * job);
	void completedPreparingTask(JobQueueJob * job);
	void leavePreparingState(JobQueueJob * job);
	bool addTimeDelayPreparingCompletionTime(const JOB_ID_KEY & jid, time_t time);

	void endSubmitTransaction(int num_new_jobs, int num_new_idle_jobs, int num_new_idle_dag_or_local_jobs);

	void configGenericOsUsers();

	bool m_useGenericOsUsers{false};
	std::set<std::string> m_openGenericOsUsers;
	std::set<std::string> m_claimedGenericOsUsers;

	std::set<LocalJobRec> LocalJobsPrioQueue;

	// Class to manage sets of Job
	JobSets *jobSets;

	std::map<GridUserIdentity, GridJobCounts> GridJobOwners;

	bool ExportJobs(ClassAd & result, std::set<int> & clusters, const char *output_dir, const OwnerInfo *user, const char * new_spool_dir="##");
	bool ImportExportedJobResults(ClassAd & result, const char * import_dir, const OwnerInfo *user);
	bool UnexportJobs(ClassAd & result, std::set<int> & clusters, const OwnerInfo *user);

	bool forwardMatchToSidecarCM(const char *claim_id, const char *claim_ids, ClassAd &match_ad, const char *slot_name);

	void doCheckpointCleanUp( int cluster, int proc, ClassAd * jobAd );

	// Return a pointer to the protected URL map for late materilization factories
	MapFile* getProtectedUrlMap() { return &m_protected_url_map; }

	ClassAd *getLocalStarterAd() {
		static bool firstTime = true;
		if (firstTime) {
			firstTime = false;
			m_local_starter_ad.Assign(ATTR_CONDOR_SCRATCH_DIR, "#CoNdOrScRaTcHdIr#");
		}
		return &m_local_starter_ad;
	}

    // This is a clumsy hack, but since FindRunnableJob() can be called
    // from places other than the scheduler object, necessary.
    ClassAd * getScheddAd() { return m_adSchedd; }

	bool JobCanFlock(classad::ClassAd &job_ad, const char *pool);

	// If owner is non-null, it is set to the user record that holds the OCU
	// (or nullptr if there is no such OCU)
	OCU *getOCU(int ocu_id, OwnerInfo ** owner = nullptr);
	std::string ocu_submitter_name(const OwnerInfo & owner, const OCU & ocu) const;
	OCU *getOCU(const JOB_ID_KEY & job_id) { return getOCU(job_id.cluster); }

	// Evict jobs that have run longer than their OCU's OCUTimeLimit, then
	// re-arm a one-shot timer for the next deadline.  Timer handler.
	void checkOCUTimeLimits(int timerID = -1);
	// Run checkOCUTimeLimits() in delay seconds (sooner if already armed sooner).
	void armOCUTimeLimitTimer(time_t delay);

	// Look up a slot bundle by the job cluster that defines it.
	// Returns nullptr if that cluster is not a bundle.
	BundleRequest *getBundle(int cluster);

	// Bundle discovery.  Bundles are found by walking the job queue in
	// count_jobs(): beginBundleCensus() clears the per-cycle counts,
	// countBundleJob() is called for each live job carrying IsBundle, and
	// endBundleCensus() applies the new sizes -- releasing claims for jobs
	// that have left the queue and forgetting bundles whose jobs are all gone.
	void beginBundleCensus();
	void countBundleJob(JobQueueJob * job);
	void endBundleCensus();

	// Release (and destroy) up to num_to_release of this bundle's *idle* held
	// claims; a claim running a job is left for the next census, after its
	// shadow exits.  Returns the number released.
	int releaseBundleClaims(BundleRequest & bundle, int num_to_release);

	// Pick an idle job of the bundle's cluster to run on a held bundle claim.
	// Returns false (leaving the claim idle) while the bundle is incomplete.
	bool findBundleJobForClaim(match_rec * mrec, PROC_ID & new_job_id);

	// Turn a copy of one of a bundle's job ads into the bundle's resource
	// request: mark it as a bundle request and attribute the resulting claim
	// to the reserved bundle submitter.  Used both when negotiating for the
	// bundle and when claiming a slot it was granted.
	void stampBundleRequestAd(ClassAd & ad, const BundleRequest & bundle);

	// Maintains the invariant that all entries in the map are valid pointers.
	std::optional<shadow_rec *> getShadowForCatalog( const std::string & cifName );

	// If a shadow has gone away (or we know it's about to go way), remove
	// the (soon to be) dangling pointers from the catalog-to-shadow map.
	void unregister_shadow_catalogs( shadow_rec * srec, int shadow_pid );

	// Don't inadvertently create empty vectors.
	// Note that the returned vector is a copy, and does not own the pointers.
	std::optional<std::vector<match_rec *>> getMatchesBySinful( const std::string & sinful );

	// A blocked job must either (a) be a prompting job with a matching transfer
	// shadow or (b) had a match record in matchesHeldByBlockedJobs _and_ have
	// a transfer shadow for each catalog.
	void checkBlockedJob( JobQueueJob * job, const JOB_ID_KEY & jid );

	// Remove empty vectors from the map.
	bool removeMatchFromSinful( const std::string & sinful, match_rec * match );

	// Prevents duplicate entries.
	bool addMatchToSinful( const std::string & sinful, match_rec * match );


	// Start a timer to release the corresponding claim.
	bool mark_catalog_dead( const std::string & catalogName );

	// Stop the timer, if any, waiting to release the claim.
	bool mark_catalog_live( const std::string & catalogName );

	// When we delete a match record, we also check to see if the corresponding
	// shadow is the last shadow to require any particular catalog, so that we
	// can mark those catalogs dead.  In some cases, the schedd will delete a
	// shadow record before it deletes the match record, so we need to check
	// in both places.
	void mark_catalogs_dead_if_last_consumer( shadow_rec * shadowRec, char * peer );


	// After obtaining the final form of a job ad (after transforms), there's
	// some C++ code we'd like to run to fix a few things up.
	int post_transform_adjustments(
		ClassAd *ad,
		const PROC_ID & jid,
		CondorError * errorStack,
		bool is_late_mat = false,
		bool project_is_cluster_attr = false
	);


private:

	// Managing common transfers.
	std::unordered_map<std::string, shadow_rec *> catalogToShadowMap;

	// Setup a new security session for a remote negotiator.
	// Returns a capability that can be included in an ad sent to the collector.
	bool SetupNegotiatorSession(unsigned duration, const std::string &remote_pool,
		std::string &capability);

	// Setup a new security session for a trusted collector.
	// As with SetupNegotiator session, it returns a capability for embedding in the schedd ad.
	bool SetupCollectorSession(unsigned duration, std::string &capability);

	// Negotiator & collector sessions have claim IDs, which includes a sequence number
	uint64_t m_negotiator_seq{0};
	time_t m_scheduler_startup{0};

	// We have to evaluate requirements in the listed order to maintain
	// user sanity, so the submit requirements data structure must ordered.
	struct SubmitRequirementsEntry {
		std::string name;
		std::unique_ptr<classad::ExprTree> requirement;
		std::unique_ptr<classad::ExprTree> reason;
		bool isWarning;

		SubmitRequirementsEntry( const std::string& n, classad::ExprTree * r, classad::ExprTree * rr, bool iw ) : name(n), requirement(r), reason(rr), isWarning(iw) {}
	};

	typedef std::vector< SubmitRequirementsEntry > SubmitRequirements;

	// information about this scheduler
	SubmitRequirements	m_submitRequirements;
	ClassAd*			m_adSchedd;
	ClassAd*        	m_adBase;
	ClassAd             m_userRecDefaultsAd;
	ClassAd             m_projectRecDefaultsAd;
	ClassAd             m_extendedSubmitCommands;
	std::string         m_extendedSubmitHelpFile;
	ClassAd             m_local_starter_ad;

	// information about the command port which Shadows use
	char*			MyShadowSockName;
	ReliSock*		shadowCommandrsock;
	SafeSock*		shadowCommandssock;

	// The "Cron" manager (Hawkeye) & its classads, which will be merged
	// into the schedd's ads sent to the collector
	ScheddCronJobMgr	*CronJobMgr;
	std::map<std::string, ClassAd> extra_ads;

	// The Preparing task prototypes, set on startup and extended by config
	std::map<std::string, std::unique_ptr<PreparingTaskDescription>, CaseIgnLTYourString> preptask_proto;
	// Ordered list of preparing tasks that are enabled by config
	std::vector<std::string> preptask_list;

	// EPs this AP is the controller of, keyed by EP name.  Populated when the
	// "htcondor ep controller" CLI informs us after an EP accepts control, and
	// listed by "htcondor ap controlled".  In-memory only (not persisted);
	// distinct from claims (matchesByJobID) -- a controlled EP need not be
	// claimed by us, and holds no job on our behalf.  See CONTROLLER_DESIGN.md.
	std::map<std::string, ClassAd> m_controlledEPs;

	// parameters controling the scheduling and starting shadow
	Timeslice       SchedDInterval;
	Timeslice       PeriodicExprInterval;
	int             periodicid;
	int				QueueCleanInterval;
	int				WriteHistRecordInterval{0};
	int             RequestClaimTimeout;
	int				JobStartDelay;
	int				JobStartCount;
	int				JobStopDelay;
	int				JobStopCount;
	int             MaxNextJobDelay;
	int				JobsThisBurst;
	int				MaxJobsRunning;
	bool			AllowLateMaterialize;
	bool			EnablePersistentOwnerInfo;
	bool			EnablePersistentProjectInfo;
	bool			NonDurableLateMaterialize;	// for testing, use non-durable transactions when materializing new jobs
	bool			EnableJobQueueTimestamps;	// for testing
	bool			EnablePerUserCurbMatchmaking{true};
	int				MaxConcurrentUploadsPerUser{100}; // curb matchmaking for this user when they exceed this number
	int				MaxMaterializedJobsPerCluster;
	char*			StartLocalUniverse; // expression for local jobs
	char*			StartSchedulerUniverse; // expression for scheduler jobs
	int				MaxRunningSchedulerJobsPerOwner;
	int				MaxJobsSubmitted;
	int				MaxJobsPerOwner;
	int				MaxJobsPerSubmission;
	bool			NegotiateAllJobsInCluster;
	int				JobsStarted; // # of jobs started last negotiating session
	int				SwapSpace;	 // available at beginning of last session
	int				ShadowSizeEstimate;	// Estimate of swap needed to run a job
	int				SwapSpaceExhausted;	// True if job died due to lack of swap space
	int				ReservedSwap;		// for non-condor users
	int				MaxShadowsForSwap;
	bool			RecentlyWarnedMaxJobsRunning;
	int				JobsIdle; 
	int				JobsRunning;
	int				JobsHeld;
	int				JobsTotalAds;
	int				JobsFlocked;
	int				JobsRemoved;
	int				SchedUniverseCoolDownDuration; // Time in seconds a failed sched universe job will be on cool down
	int				SchedUniverseJobsIdle;
	int				SchedUniverseJobsRunning;
	int				LocalUniverseJobsIdle;
	int				LocalUniverseJobsRunning;
	int				TotalSubmitterPressure{0};
	int				LastSubmitterPressure{0};
	time_t			SubmitterUpdateTime{0}; // the last time we sent a submitter ad with no pressure to the primary collector
	time_t			EnteredCurrentSubmitterPressure{0}; // the last time submitter pressure changed from true to false and v.v

	char*			LocalUnivExecuteDir;
	int				BadCluster;
	int				BadProc;
	int				NumSubmitters; // number of non-zero entries in Submitters map, set by count_jobs()
	SubmitterDataMap Submitters;   // map of job counters by submitter, used to make SUBMITTER ads
	int				NumUniqueOwners;
	int				NextOwnerId;
	OwnerInfoMap    OwnersInfo;    // map of job counters by owner, used to enforce MAX_*_PER_OWNER limits
	std::map<int, OwnerInfo*> pendingOwners; // OwnerInfo records that have been created but not yet committed
	std::vector<OwnerInfo*> zombieOwners; // OwnerInfo records that have been removed from the job_queue, but not yet deleted
	ProjectInfoMap  ProjectInfo;   // map of JobQueueProjectRec ads by project name

	time_t			NegotiationRequestTime;
	int				ExitWhenDone;  // Flag set for graceful shutdown
	std::queue<shadow_rec*> RunnableJobQueue;
	int				StartJobTimer;
	int				timeoutid;		// daemoncore timer id for timeout()
	int				startjobsid;	// daemoncore timer id for StartJobs()
	int				jobThrottleNextJobDelay;	// used by jobThrottle()

	int				shadowReaperId; // daemoncore reaper id for shadows
//	int 				dirtyNoticeId;
//	int 				dirtyNoticeInterval;

		// Here we enqueue calls to 'contactStartd' when we can't just 
		// call it any more.  See contactStartd and the call to it...
	std::queue<ContactStartdArgs*> startdContactQueue;
	int				checkContactQueue_tid;	// DC Timer ID to check queue
	int num_pending_startd_contacts;
	int max_pending_startd_contacts;

		// If we we need to reconnect to disconnected starters, we
		// stash the proc IDs in here while we read through the job
		// queue.  Then, we can spawn all the shadows after the fact. 
	std::vector<PROC_ID> jobsToReconnect;
	int				checkReconnectQueue_tid;

		// queue for handling the JOB_STATUS_PREPARING tasks
	SelfDrainingQueue prepare_job_queue;
	int jobPreparingTaskHandler( ServiceData* job_id );
	// returns true if a task was enqueued, false if not.
	bool enqueuePreparingTask(const JOB_ID_KEY & jid, std::string_view taskname);

		// timer and collection for the TimeDelayPreparingTask
	std::map<time_t, std::deque<JOB_ID_KEY>> jobsToDelayPreparing;
	int checkJobPrepareDelay_tid{-1};
	void HandleTimeDelayPreparingCompletions(int timer_id);

		// queue for sending hold/remove signals to shadows
	SelfDrainingQueue stop_job_queue;
		// queue for doing other "act_on_job_myself" calls
		// such as releasing jobs
	SelfDrainingQueue act_on_job_myself_queue;

	SelfDrainingQueue job_is_finished_queue;
	int jobIsFinishedHandler( ServiceData* job_id );

	int checkpointCleanUpReaper(int, int);

		// variables to implement SCHEDD_VANILLA_START expression
	ConstraintHolder vanilla_start_expr;

		// (un)parsed expressions from condor_config GRIDMANAGER_SELECTION_EXPR
	ExprTree* m_parsed_gridman_selection_expr;
	char* m_unparsed_gridman_selection_expr;

	ExprTree* m_jobCoolDownExpr {nullptr};

	// The object which manages the transfer queue
	TransferQueueManager m_xfer_queue_mgr;

	// Information to pass to shadows for contacting file transfer queue
	// manager.
	bool m_have_xfer_queue_contact;
	std::string m_xfer_queue_contact;

	// useful names
	char*			CondorAdministrator;
	char*			AccountantName;
    char*			UidDomain;
	// when QmgmtSetEffectiveOwner domain matches this domain, use UidDomain as the effective domain
	std::string		GenericCEDomain{"users.htcondor.org"};
	std::string		AccountingDomain;

	// connection variables
	struct sockaddr_in	From;

	ExprTree* slotWeightOfJob;
	ClassAd * slotWeightGuessAd;
	bool			m_use_slot_weights;

	// utility functions
	void		sumAllSubmitterData(SubmitterData &all);
	void		updateSubmitterAd(SubmitterData &subData, ClassAd &pAd, DCCollector *collector,  int flock_level, time_t time_now);
	int			count_jobs();
	bool		fill_submitter_ad(ClassAd & pAd, const SubmitterData & Owner, const std::string &pool_name, int flock_level);
	int			make_ad_list(std::vector<ClassAd>& ads, ClassAd * pQueryAd=NULL);
	int			handleMachineAdsQuery( Stream * stream, ClassAd & queryAd );
	int			command_query_ads(int, Stream* stream);
	int			command_query_job_ads(int, Stream* stream);
	int			command_query_job_aggregates(ClassAd & query, Stream* stream);
	int			command_query_user_ads(int, Stream* stream);
	int			command_act_on_user_ads(int, Stream* stream);
	// Get (creating if need be) the bundle for a job cluster.
	BundleRequest & makeBundle(int cluster, const OwnerInfo * owner);

	int			command_act_on_ocus(int, Stream* stream);
    ClassAd     act_on_ocu_create(const ClassAd &request);
    ClassAd     act_on_ocu_remove(const ClassAd &request);
	std::vector<ClassAd>     act_on_ocu_query(const ClassAd &request);
	void   			check_claim_request_timeouts( void );
	OwnerInfo     * find_ownerinfo(const char*);
	OwnerInfo     * insert_ownerinfo(const char*, CondorError* errstack=nullptr);
	SubmitterData * insert_submitter(const char*);
	SubmitterData * find_submitter(const char*);
	OwnerInfo * get_submitter_and_owner(JobQueueJob * job, SubmitterData * & submitterinfo);
	OwnerInfo * get_ownerinfo(JobQueueJob * job);
	int			act_on_user(int cmd, const std::string & username, const ClassAd& cmdAd,
					TransactionWatcher & txn, CondorError & errstack, struct UpdateUserRecAttributesInfo & info);
	int			act_on_project(int cmd, const std::string & username, const ClassAd& cmdAd,
					TransactionWatcher & txn, CondorError & errstack, struct UpdateUserRecAttributesInfo & info);
	void		remove_unused_owners();
	bool		any_userrec_refs(JobQueueUserRec * urec); // returns true if any schedd data structures are holding this given ptr
	void			child_exit(int, int);
	// AFAICT, reapers should be be registered void to begin with.
	int				child_exit_from_reaper(int a, int b) { child_exit(a, b); return 0; }
	void			scheduler_univ_job_exit(int pid, int status, shadow_rec * srec);
	void			scheduler_univ_job_leave_queue(JobQueueJob *job, int status);
	void			clean_shadow_recs();
	void			preempt( int n, bool force_sched_jobs = false );
	void			attempt_shutdown( int timerID = -1 );
	static void		refuse( Stream* s );
	void			tryNextJob();
	int				jobThrottle( void );
	void			initLocalStarterDir( void );
	bool			shadowExitCode( PROC_ID job_id, int exit_code );
	bool            transferShadowExitCode( PROC_ID job_id, int exit_code );
	void			setJobCoolDown(const PROC_ID job_id, const long long duration);
	double			calcSlotWeight(match_rec *mrec) const;
	double			guessJobSlotWeight(JobQueueJob * job);
	
	// -----------------------------------------------
	// CronTab Jobs
	// -----------------------------------------------
		//
		// Check our list of cluster_ids for new CronTab jobs
		//
	void processCronTabClusterIds();
		//
		// Calculate new runtimes for all our CronTab jobs
		//
	void calculateCronTabSchedules();
		//
		// Calculate the next runtime for a CronTab job
		//
	bool calculateCronTabSchedule( ClassAd*, bool force = false );
		//
		// This table is used for scheduling cron jobs
		// If a ClassAd has an entry in this table then we need
		// to query the CronTab object to ask it what the next
		// runtime is for job is
		//
	std::map<PROC_ID, CronTab*> cronTabs;
		//
		// A list of cluster_ids that may have jobs that require
		// CronTab execution scheduling
		// This is used by processCronTabClusterIds()
		//
	std::set<int> cronTabClusterIds;
	// -----------------------------------------------

		/** We begin the process of opening a non-blocking ReliSock
			connection to the startd.

			We push the ClaimId and the jobAd, then register
			the Socket with startdContactSockHandler and put the new mrec
			into the daemonCore data pointer.  
			@param args An object that holds all the info we care about 
			@return false on failure and true on success
		 */
	void	contactStartd( ContactStartdArgs* args );
	void claimedStartd( DCMsgCallback *cb );
	void claimStartdForUs(DCMsgCallback *cb);

	SJ				StartJob(match_rec*, const PROC_ID &);

	shadow_rec*		start_std(match_rec*, const PROC_ID &, int univ);
	shadow_rec*		start_sched_universe_job(const PROC_ID &);
	bool			spawnJobHandlerRaw( shadow_rec* srec, const char* path,
										ArgList const &args,
										Env const *env,
										const char* name, bool want_udp );
	void			check_zombie(int, const PROC_ID &);
	void			kill_zombie(int, const PROC_ID &);
	int				is_alive(shadow_rec* srec);

	void			expand_mpi_procs(const std::vector<std::string> &, std::vector<std::string> &);

	static void		token_request_callback(bool success, void *miscdata);

	// This vector does NOT own its match records; it is an optimization.
	// I'd indicate that with a shared_ptr<>, but that won't work if the
	// owner doesn't hold onto one, and it doesn't.
	std::vector<match_rec *> matchesHeldByBlockedJobs;

	// This map does NOT own its match records; it is an optimization.
	// I'd indicate that with a shared_ptr<>, but that won't work if the
	// owner doesn't hold onto one, and it doesn't.
	std::unordered_map<std::string, std::vector<match_rec *>> matchesBySinfulMap;

	std::unordered_map<std::string, int> catalogToTimerMap;

	std::map<std::string, match_rec *> matches;
	std::map<PROC_ID, match_rec *> matchesByJobID;

	// Slot bundles, keyed by the job cluster that defines them.  The schedd is the
	// authoritative owner of these.  Note that the map key gives the schedd a
	// stable order to inject bundle requests in: ascending cluster is oldest
	// first, every cycle.
	std::map<int, BundleRequest> m_bundles;

	time_t m_bundle_oldest_qdate = 0;
	std::map<int, shadow_rec *> shadowsByPid;
	std::map<PROC_ID, shadow_rec *> shadowsByProcID;
#define MORE_SPOOL_WORKER_INFO 1
#ifdef MORE_SPOOL_WORKER_INFO
	struct spool_job_files_worker_info {
		DPF_IDENT sock_ident{0};
		int success_exit{0};
		int spare{0}; // spare to align struct
		std::unique_ptr< std::vector<PROC_ID> > jobs{nullptr};
		spool_job_files_worker_info() = default;
		spool_job_files_worker_info(DPF_IDENT ident, int success, std::vector<PROC_ID> * _jobs)
			: sock_ident(ident), success_exit(success), jobs(_jobs) {}
	};
	std::map<int, spool_job_files_worker_info> spoolJobFileWorkers;
#else
	std::map<int, std::vector<PROC_ID> *> spoolJobFileWorkers;
#endif
	int				numMatches;
	int				numShadows;
	std::vector<DCCollector> FlockCollectors;
	std::vector<Daemon> FlockNegotiators;
	std::unordered_set<std::string> FlockPools; // Names of all "default" flocked collectors.
	std::unordered_map<std::string, std::unique_ptr<DCCollector>> FlockExtra; // User-provided flock targets.

	PoolSubmitterMap		SubmitterMap;  // Map between remote pools and advertised submitters

	int				MinFlockLevel;
	int				MaxFlockLevel;
	int				FlockLevel;
    int         	alive_interval;  // how often to broadcast alive
		// leaseAliveInterval is the minimum interval we need to send
		// keepalives based upon ATTR_JOB_LEASE_DURATION...
	int				leaseAliveInterval;  
	int				aliveid;	// timer id for checking claim leases
	int				m_ocu_time_limit_tid{-1};	// one-shot timer for checkOCUTimeLimits()
	time_t			m_ocu_time_limit_when{0};	// when m_ocu_time_limit_tid fires
	int				MaxExceptions;	 // Max shadow excep. before we relinquish

		// get connection info for creating sec session to a running job
		// (e.g. condor_ssh_to_job)
	int get_job_connect_info_handler(int, Stream* s);
	int get_job_connect_info_handler_implementation(int, Stream* s);

		// Given two job IDs, start the first job on the second job's resource.
	int reassign_slot_handler( int cmd, Stream * s );

		// Mark a job as clean
	int clear_dirty_job_attrs_handler(int, Stream *stream);

		// command handlers for Lumberjack export and import
	int export_jobs_handler(int, Stream *stream);
	int import_exported_job_results_handler(int, Stream *stream);
	int unexport_jobs_handler(int, Stream *stream);

		// Command handlers for direct startd
   int receive_startd_update(int, Stream *s);
   int receive_startd_invalidate(int, Stream *s);

   int local_startd_reaper(int pid, int status);
   int launch_local_startd();

		// Command handler for collector token requests.
	int handle_collector_token_request(int, Stream *s);

	void maybeWriteDaemonHistory(ClassAd* ad);

		// A bit that says wether or not we've sent email to the admin
		// about a shadow not starting.
	int sent_shadow_failure_email;

	bool m_need_reschedule;
	int m_send_reschedule_timer;
	Timeslice m_negotiate_timeslice;

	std::vector<std::string> m_job_machine_attrs;
	int m_job_machine_attrs_history_length;

	bool m_use_startd_for_local;
	int m_local_startd_pid;
	std::map<std::string, ClassAd *> m_unclaimedLocalStartds;
	std::map<std::string, ClassAd *> m_claimedLocalStartds;

	// State for the history helper queue.
	// object to manage history queries in flight
	HistoryHelperQueue HistoryQue;

	bool m_matchPasswordEnabled;

	bool m_include_default_flock_param{true};
	DCTokenRequester m_token_requester;

	MapFile m_protected_url_map;

	friend class DedicatedScheduler;
	friend class JobQueueUserRec;
};


// Other prototypes
class JobQueueJob;
struct JOB_ID_KEY;
extern void set_job_status(const JOB_ID_KEY & jid, int status);
extern void set_job_status(JobQueueJob * job, int status);
inline void set_job_status(int cluster, int proc, int status) { return set_job_status({cluster,proc}, status); }
extern bool claimStartd( match_rec* mrec );
extern bool claimStartdConnected( Sock *sock, match_rec* mrec, ClassAd *job_ad);
extern void fixReasonAttrs( PROC_ID job_id, JobAction action );
extern bool moveStrAttr( PROC_ID job_id, const char* old_attr,  
						 const char* new_attr, bool verbose );
extern bool moveIntAttr( PROC_ID job_id, const char* old_attr,  
						 const char* new_attr, bool verbose );
extern bool abortJob( int cluster, int proc, const char *reason, bool use_transaction );
extern bool abortJobsByConstraint( const char *constraint, const char *reason, bool use_transaction );
extern void incrementJobAdAttr(int cluster, int proc, const char* attrName, const char *nestedAdAttrName = nullptr);
extern bool holdJob( int cluster, int proc, const char* reason = NULL, 
					 int reason_code=0, int reason_subcode=0,
					 bool use_transaction = false, 
					 bool email_user = false,
					 bool system_hold = true,
					 bool write_to_user_log = true);
extern bool releaseJob( int cluster, int proc, const char* reason = NULL, 
					 bool use_transaction = false, 
					 bool email_user = false,
					 bool write_to_user_log = true);
extern bool setJobFactoryPauseAndLog(JobQueueCluster * cluster, int pause_mode, int hold_code, const std::string& reason);
extern bool locate_and_advertise_local_credd(bool force);

/** Hook to call whenever a job enters a "finished" state, something
	it can never get out of (namely, COMPLETED or REMOVED).  Like the
	aboutToSpawnJobHandler() hook above, this might be expensive, so
	if jobPrepNeedsThread() returns TRUE for this job, we should call
	this hook within a seperate thread.  Therefore, it takes the
	optional void* so it can be used for Create_Thread_With_Data().
*/
int jobIsFinished( int cluster, int proc, void* vptr = NULL );


/** For use as a reaper with Create_Thread_With_Data(), or to call
	directly after jobIsFinished() if there's no thread. 
*/
int jobIsFinishedDone( int cluster, int proc, void* vptr = NULL,
					   int exit_status = 0 );

/* Returns true if an external manager (e.g. gridmanager, job router) has
 * indicated it is handling this job.
 */
bool jobExternallyManaged(const JobQueueJob * job);

/* Returns true if an external manager (e.g. gridmanager, job router) has
 * finished handling this job, the job is now in a terminal state
 * (COMPELTED, REMOVED), and the manager doesn't need to see the job again.
 */
bool jobManagedDone(const JobQueueJob * ad);


#endif /* _CONDOR_SCHED_H_ */
