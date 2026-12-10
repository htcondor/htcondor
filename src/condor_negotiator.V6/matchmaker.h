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

#ifndef __MATCHMAKER_H__
#define __MATCHMAKER_H__

#include "compat_classad_list.h"
#include "condor_daemon_core.h"
#include "condor_accountant.h"
#include "condor_io.h"
#include "HashTable.h"
#include "dc_collector.h"
#include "condor_ver_info.h"
#include "matchmaker_negotiate.h"
#include "GroupEntry.h"

#include <vector>
#include <string>
#include <map>
#include <set>
#include <algorithm>
#include <memory>

typedef struct MapEntry {
	char *remoteHost;
	int sequenceNum;
	ClassAd *oldAd;
} MapEntry;

// Cross-cycle progress tracking for a slot-bundle request the schedd is filling.
//
// The negotiator is otherwise stateless about bundles: the schedd re-injects
// every incomplete bundle into the resource-request list each negotiation
// cycle, carrying the count of slots it still needs.  This record lets the
// negotiator recognize the *same* bundle across cycles (keyed by BundleId +
// schedd) and watch it fill -- how many slots it still wants, how many we
// matched this cycle, and how many we have matched for it in total -- so it can
// tell an in-progress bundle from a satisfied one that has stopped injecting.
struct BundleProgress {
	std::string bundle_id;       // ATTR_BUNDLE_ID, "<schedd-name>#<cluster>"
	std::string schedd_name;     // owning schedd (ATTR_SCHEDD_NAME)
	std::string submitter;       // reserved bundle submitter name
	int last_remaining = 0;      // slots the schedd last said it still needs
	int matched_this_cycle = 0;  // slots matched for it in the current cycle
	int matched_total = 0;       // slots matched for it across all cycles seen
	long first_cycle = 0;        // negotiation cycle when first observed
	long last_cycle = 0;         // negotiation cycle when last observed
	time_t first_seen = 0;
	time_t last_seen = 0;
};

// A bundle is identified by (schedd name, bundle id).
typedef std::pair<std::string, std::string> BundleKey;

/* Disable floating-point equality warnings */
GCC_DIAG_OFF(float-equal)

class Matchmaker : public Service
{
	public:
		// ctor/dtor
		Matchmaker();
		~Matchmaker();

		// initialization method (registers command handlers, etc)
		void initialize (const char *neg_name = NULL);

		// reinitialization method (reconfig)
		int reinitialize ();	

        typedef std::map<std::string, std::set<std::string> > ClaimIdHash;

		// command handlers
		int RESCHEDULE_commandHandler (int, Stream*);
		int RESET_ALL_USAGE_commandHandler(int, Stream*);
		int RESET_USAGE_commandHandler(int, Stream*);
		int DELETE_USER_commandHandler(int, Stream*);
		int SET_PRIORITYFACTOR_commandHandler(int, Stream*);
		int SET_PRIORITY_commandHandler(int, Stream*);
		int SET_CEILING_or_FLOOR_commandHandler(int, Stream*);
		int SET_FLOOR_commandHandler(int, Stream*);
		int MANAGE_CEILING_commandHandler(int, Stream*);
		int MANAGE_FLOOR_commandHandler(int, Stream*);
		int MANAGE_PRIORITY_FACTOR_commandHandler(int, Stream*);
		int SET_ACCUMUSAGE_commandHandler(int, Stream*);
		int SET_BEGINTIME_commandHandler(int, Stream*);
		int SET_LASTTIME_commandHandler(int, Stream*);
		int GET_PRIORITY_commandHandler(int, Stream*);
		int GET_PRIORITY_ROLLUP_commandHandler(int, Stream*);
		int GET_RESLIST_commandHandler(int, Stream*);
		int QUERY_ADS_commandHandler(int, Stream*);

		// timeout handler (for periodic negotiations)
		void negotiationTime( int timerID = -1 );

			// the order of values in this enumeration is important!
		enum PreemptState {PREEMPTION_UNSET = -1,PRIO_PREEMPTION,RANK_PREEMPTION,NO_PREEMPTION};

		/// Invalidate our negotiator ad at the collector(s).
		void invalidateNegotiatorAd( void );

		Accountant & getAccountant() { return accountant; }
		static double EvalNegotiatorMatchRank(char const *expr_name,ExprTree *expr,
		                              ClassAd &request,ClassAd *resource);

		bool getGroupInfoFromUserId(const char* user, std::string& groupName, double& groupQuota, double& groupUsage);

		void forwardAccountingData(std::set<std::string> &names);
		void forwardGroupAccounting(GroupEntry *ge);

		void calculateRanks(ClassAd &request, ClassAd *offer, PreemptState candidatePreemptState, double &candidateRankValue, double &candidatePreJobRankValue, double &candidatePostJobRankValue, double &candidatePreemptRankValue);

		void setDryRun(bool d) {m_dryrun = d;}
		bool getDryRun() const {return m_dryrun;}

    protected:
		char * NegotiatorName;
		bool NegotiatorNameInConfig;
		int update_interval;
		

	private:
		ClassAd * publicAd;
		void init_public_ad();

		int update_collector_tid;
		void updateCollector( int timerID = -1 );
		
		// auxillary functions
		bool obtainAdsFromCollector(ClassAdList &allAds, std::vector<ClassAd *> &startdAds, std::vector<ClassAd *> &submitterAds, std::set<std::string> &submitterNames, ClaimIdHash &claimIds );	
		void compute_significant_attrs(std::vector<ClassAd *> & startdAds, std::string & attr_refs);
		bool consolidate_globaljobprio_submitter_ads(std::vector<ClassAd *>& submitterAds) const;

		void SetupMatchSecurity(std::vector<ClassAd *> &submitterAds);

		/**
		 * Start the network communication necessary for a negotiation cycle.
		 */
		typedef classad_shared_ptr<ResourceRequestList> RRLPtr;
		bool startNegotiateProtocol(const std::string &submitter, const ClassAd &submitterAd, ReliSock *&sock, RRLPtr &request_list);

		/**
		 * Get a resource request list for purposes of negotiation
		 */
		RRLPtr startNegotiate(const std::string &submitter, const ClassAd &submitterAd, ReliSock *&sock);
		void endNegotiate(const std::string &scheddAddr);

		/**
		 * Try starting negotiations with all schedds in parallel.
		 */
		void prefetchResourceRequestLists(std::vector<ClassAd *> &submitterAds);
		typedef std::map<std::string, classad_shared_ptr<ResourceRequestList> > RRLHash;
		RRLHash m_cachedRRLs;

		struct JobRanks {
               double PreJobRankValue;
               double PostJobRankValue;
               double PreemptRankValue;
		};

		typedef std::map<ClassAd *, JobRanks> RanksMapType;
		RanksMapType ranksMap;

		// A negotiation cycle runs a fixed sequence of rounds, each over its
		// own set of submitters, and each seeing only the slots the rounds
		// before it left unmatched:
		//
		//   Bundle     slot-bundle submitters (negotiateBundleRound).  Whole
		//              remaining pie, no ceiling, ordered by bundle age, and
		//              never charged to the accountant.
		//   Priority   submitters matching NEGOTIATOR_PRIORITY_SUBMITTER_CONSTRAINT
		//              (negotiatePriorityRound).  Fair share among just those
		//              submitters, over unclaimed slots only (and only those
		//              matching NEGOTIATOR_PRIORITY_SLOT_CONSTRAINT).  They
		//              take part in the rounds after this one as well.
		//   Floor      submitters below their floor.  Capped at the floor,
		//              one pass of the pie.
		//   FairShare  every submitter: the fair-share pie, spun until no
		//              one can get any more.
		//
		// Floor and FairShare run once without group quotas, and once per
		// group with them (negotiateFloor, then negotiateFairShare).
		enum class RoundKind { Bundle, Priority, Floor, FairShare };

		// Weighted usage by submitter name, compared the way the accountant
		// compares names.
		using SubmitterUsage = std::map<std::string, double, Accountant::ci_less>;

		// What every round in one cycle shares.  Built once in
		// negotiationTime(), after the slot ads are trimmed.  The slot list is
		// a pointer so a round can be handed a filtered view of it.
		struct NegotiationCycle {
			std::vector<ClassAd *> *startdAds = nullptr;
			ClaimIdHash *claimIds = nullptr;
			int poolSize = 0;               // slots in the pool; only logged
			double weightedPoolSize = 0.0;  // size of the pie
			double minSlotWeight = 0.0;     // smallest slot worth matching
			// The priority round's pool and pie: the slots matching
			// NEGOTIATOR_PRIORITY_SLOT_CONSTRAINT, claimed or not, or the
			// whole pool when it is unset.
			int priorityPoolSize = 0;
			double priorityWeightedPoolSize = 0.0;
			// What each submitter holds on those slots, by weight.  Null
			// when the constraint is unset: the accountant's figures are then
			// the round's own.
			const SubmitterUsage *priorityUsage = nullptr;
		};

		// What differs between rounds.
		struct NegotiationRound {
			RoundKind kind = RoundKind::FairShare;
			double quota = INT_MAX;            // group quota; caps the pie
			const char *groupName = nullptr;   // accounting group, if any
			// Priority round only: added to each submitter's usage, so that
			// its usage counts only what it holds on the round's slots.
			const SubmitterUsage *usageOffset = nullptr;

			bool isFloor() const { return kind == RoundKind::Floor; }
			bool isBundle() const { return kind == RoundKind::Bundle; }
			bool isPriority() const { return kind == RoundKind::Priority; }
			// The priority round never preempts: not claimed slots, not by
			// ignoring submitter limits for startd rank, and not dynamic
			// slots to make room in their partitionable slot.
			bool mayPreempt() const { return kind != RoundKind::Priority; }
		};

		/** Negotiate w/ one schedd for one user, for one 'pie spin'.
            @param groupName name of group negotiating under (or NULL)
			@param round The round being negotiated
			@param submitterName Name attribute from the submitter ad.
			@param scheddAddr Sinful string of schedd for this submitter.
			@param priority Priority of this user from the accountant.
			@param share Priority w/o up-down (just relative prio factor).
			@param submitterLimit Give away this many matches max
			@param startdAds
			@param claimIds
			@param scheddVersion
			@param ignore_schedd_limit After hit submitterLimit, keep 
					negotiating but only consider startd rank.
			@param numMatched on return this is set to number of machines
			        matched to this submitter.
			@return MM_RESUME if schedd hits its resource limit before
					negotiation finished,
					MM_DONE if schedd got all the resources it wanted,
					MM_ERROR if problem negotiating w/ this schedd.
		**/
		int negotiate(char const* groupName, const NegotiationRound &round,
		   char const *submitterName, const ClassAd *submitterAd,
		   double priority,
           double submitterLimit, double submitterLimitUnclaimed, int submitterCeiling,
		   std::vector<ClassAd *> &startdAds, ClaimIdHash &claimIds, 
		   bool ignore_schedd_limit, time_t deadline,
           int& numMatched, double &pieLeft);

		int negotiateWithGroup(const NegotiationCycle &cycle,
		                       const NegotiationRound &round,
		                       std::vector<ClassAd *> &submitterAds);

		// Negotiate for the slot-bundle submitters, which are removed from
		// submitterAds.  Does nothing if there are none.
		void negotiateBundleRound(const NegotiationCycle &cycle,
		                          std::vector<ClassAd *> &submitterAds);

		// A priority round for the submitters in submitterAds that match
		// NEGOTIATOR_PRIORITY_SUBMITTER_CONSTRAINT.  submitterAds is left
		// unchanged.  Does nothing if the knob is unset or nothing matches.
		void negotiatePriorityRound(const NegotiationCycle &cycle,
		                            const std::vector<ClassAd *> &submitterAds);

		// A floor round for the submitters in submitterAds that are below
		// their floor.  Does nothing if there are none.
		void negotiateFloor(const NegotiationCycle &cycle,
		                    std::vector<ClassAd *> &submitterAds,
		                    double quota = INT_MAX,
		                    const char *groupName = nullptr);

		// A fair-share round for every submitter in submitterAds.
		void negotiateFairShare(const NegotiationCycle &cycle,
		                        std::vector<ClassAd *> &submitterAds,
		                        double quota = INT_MAX,
		                        const char *groupName = nullptr);

		
		ClassAd *matchmakingAlgorithm(const NegotiationRound &round,
		                              const char* submitterName, const char* scheddAddr, const char* scheddName, ClassAd& request, std::vector<ClassAd *>& startdAds,
									  double preemptPrio, 
                                      double limitUsed, double limitUsedUnclaimed,
                                      double submitterLimit, double submitterLimitUnclaimed, 
                                      double pieLeft, bool only_for_startdrank);
		int matchmakingProtocol(ClassAd &request, ClassAd *offer,
						ClaimIdHash &claimIds, Sock *sock,
						const char* submitterName, const char* scheddAddr);

		// Slot-bundle progress tracking (see BundleProgress / m_bundle_progress).
		// Note that a request that is not a bundle request is silently ignored
		// by both track* methods, so callers need not pre-check.
		//   trackBundleRequest -- a bundle resource request was seen this cycle.
		//   trackBundleMatch   -- a bundle resource request was matched to a slot.
		//   ageBundleProgress  -- at cycle start: reset per-cycle counters and
		//                         forget bundles that have stopped injecting.
		//   updateBundleCycleStats -- at cycle end: roll m_bundle_progress up
		//                         into this cycle's NegotiationCycleStats.
		//   publishBundleStats -- put the current bundle state on an ad.
		void trackBundleRequest(const ClassAd &request, const std::string &schedd_name, const std::string &submitter);
		void trackBundleMatch(const ClassAd &request, const std::string &schedd_name);
		void ageBundleProgress();
		void updateBundleCycleStats();
		void publishBundleStats(ClassAd *ad);
		void calculateNormalizationFactor (std::vector<ClassAd *> &submitterAds, double &max, double &normalFactor,
										   double &maxAbs, double &normalAbsFactor);

			// Take a submitter ad from the collector and apply any changes necessary.
			// For example, we can change the submitter name based on the authenticated
			// identity in the collector.
		bool TransformSubmitterAd(classad::ClassAd &ad);

		// Check to see if any concurrency limit is violated with the given set of limits.
		// *Note* limits will be changed to lower-case.
		bool rejectForConcurrencyLimits(std::string &limits);


		/** Calculate a submitter's share of the pie.
			@param quiet Do not emitt debug information about the calculation
			@param submitterName Name attribute from the submitter ad.
			@param round The round being negotiated: its group name and quota,
				and whether it is a floor round.
			@param groupusage Current usage of the round's group.
			@param maxPrioValue Largest prio value of any submitter.
			@param maxAbsPrioValue Largest prio factor of any submitter
			@param normalFactor Normalization for prio values
			@param normalAbsFactor Normalization for prio factors
			@param slotWeightTotal Size of the pie in this spin.

			@param submitterLimit Resulting submitter share of this pie
			@param submitterUsage Set to number of slots claimed by this submitter
			@param submitterShare Resulting fractional share by prio and factor
			@param submitterAbsShare Resulting fractional share by prio factor
			@param submitterPrio User priority
			@param submitterPrioFactor Result is this submitter's prio factor
		**/
		void calculateSubmitterLimit(const std::string &submitterName,
		                          const NegotiationRound &round,
		                          float groupusage,
		                          double maxPrioValue,
		                          double maxAbsPrioValue,
		                          double normalFactor,
		                          double normalAbsFactor,
		                          double slotWeightTotal,
		                            /* result parameters: */
								  double &submitterLimit,
                                  double& submitterLimitUnclaimed,
								  double &submitterUsage,
		                          double &submitterShare,
		                          double &submitterAbsShare,
		                          double &submitterPrio,
		                          double &submitterPrioFactor);

		/** Calculate how much pie might be dished out in this round.
			@param quiet Do not emitt debug information about the calculation
			@param submitterAds List of submitters
			@param round The round being negotiated
			@param groupusage Current usage of the round's group.
			@param maxPrioValue Largest prio value of any submitter.
			@param maxAbsPrioValue Largest prio factor of any submitter
			@param normalFactor Normalization for prio values
			@param normalAbsFactor Normalization for prio factors
			@param pieLeft Sum of submitterLimits
		**/
		void calculatePieLeft( std::vector<ClassAd *> &submitterAds,
		                       const NegotiationRound &round,
		                       float groupusage,
		                       double maxPrioValue,
		                       double maxAbsPrioValue,
		                       double normalFactor,
		                       double normalAbsFactor,
		                       double slotWeightTotal,
		                            /* result parameters: */
		                       double &pieLeft);

		void findBelowFloorSubmitters(std::vector<ClassAd *> &submitterAds, std::vector<ClassAd*> &belowFloorSubmitters);
			// rewrite the requirements expression to make matchmaking faster
		void OptimizeMachineAdForMatchmaking(ClassAd *ad);

			// rewrite the requirements expression to make matchmaking faster
		void OptimizeJobAdForMatchmaking(ClassAd *ad);

		void MakeClaimIdHash(ClassAdList &startdPvtAdList, ClaimIdHash &claimIds);
		void addRemoteUserPrios( ClassAd* ad );
		void addRemoteUserPrios( std::vector<ClassAd *> &cal );
		void insertNegotiatorMatchExprs(ClassAd *ad);
		void insertNegotiatorMatchExprs(std::vector<ClassAd *> &cal );
		void reeval( ClassAd *ad );
		void updateNegCycleEndTime(time_t startTime, ClassAd *submitter);
		friend int comparisonFunction (ClassAd *, ClassAd *,
										void *);

		friend struct submitterLessThan;

		std::vector<std::pair<ClassAd*,ClassAd*> > unmutatedSlotAds;
		std::map<std::string, ClassAd *> m_slotNameToAdMap;

		bool pslotMultiMatch(ClassAd *job, ClassAd *machine, const char* submitterName,
			bool only_startd_rank, std::string &dslot_claims, PreemptState &candidatePreemptState);

		/** trimStartdAds will throw out startd ads have no business being 
			visible to the matchmaking engine, but were fetched from the 
			collector because perhaps the accountant needs to see them.  
			This method is called after accounting completes, but before
			matchmaking begins.  trimStartdAds() calls out to subroutines
			like trimStartdAds_PreemptionLogic as needed.
			@param startdAds List of startd ads to trim
			@return the number of ads removed from the startdAds list 
		**/
		int trimStartdAds(std::vector<ClassAd *> &startdAds);
		// Note: these are called by trimStartdAds as required
		int trimStartdAds_PreemptionLogic(std::vector<ClassAd *> &startdAds) const;
		int trimStartdAds_ShutdownLogic(std::vector<ClassAd *> &startdAds);
		int trimStartdAds_UnmatchableClaimedLogic(std::vector<ClassAd *> &startdAds);

		bool SubmitterLimitPermits(ClassAd* request, ClassAd* candidate, double used, double allowed, double pieLeft);
		double sumSlotWeights(std::vector<ClassAd *> &startdAds,double *minSlotWeight, ExprTree* constraint);

			// Returns a pslot to the match list (after consumption policies have been applied).
			// Recalculates ranks and re-sorts match list.
			// ASSUMES NO_PREEMPTION for pslots.
		bool returnPslotToMatchList(ClassAd &request, ClassAd *offer);


		void RegisterAttemptedOfflineMatch( ClassAd *job_ad, ClassAd *startd_ad, const char *schedd_addr );

		// configuration information
		char *AccountantHost;		// who (if at all) is the accountant?
		time_t  NegotiatorInterval;	// max interval between negotiation cycles
		time_t  NegotiatorMinInterval;	// min interval between negotiation cycles
		int  NegotiatorTimeout;		// timeouts for communication
		int  MaxTimePerCycle;		// how long for total negotiation cycle
		int  MaxTimePerSubmitter;   // how long to talk to any one submitter
		int  MaxTimePerSpin;        // How long per pie spin
		time_t  MaxTimePerSchedd;		// How long to talk to any one schedd
		ExprTree *PreemptionReq;	// only preempt if true
		ExprTree *PreemptionRank; 	// rank preemption candidates
		bool preemption_req_unstable;
		bool preemption_rank_unstable;
		ExprTree *NegotiatorPreJobRank;  // rank applied before job rank
		ExprTree *NegotiatorPostJobRank; // rank applied after job rank
		bool want_globaljobprio;	// cached value of config knob USE_GLOBAL_JOB_PRIOS
		bool want_matchlist_caching;	// should we cache matches per autocluster?
		bool PublishCrossSlotPrios; // value of knob NEGOTIATOR_CROSS_SLOT_PRIOS, default of false
		bool ConsiderPreemption; // if false, negotiation is faster (default=true)
		bool ConsiderEarlyPreemption; // if false, do not preempt slots that still have retirement time
		bool MatchWorkingCmSlots;
		/// Should the negotiator inform startds of matches?
		bool want_inform_startd;
		/// Should the negotiator inform startds of slot-bundle matches even
		/// when want_inform_startd is false?
		bool want_inform_startd_of_bundle;
		/// Should the negotiator use non-blocking connect to contact startds?
		bool want_nonblocking_startd_contact;
		bool MatchPasswordEnabled{false};
        char * strSlotConstraint; // query collector for machineAds with this constraint
        ExprTree *SlotPoolsizeConstraint;   // Filter machineAds by this
                                         // constraint before calculating quotas
                                         // formerly DynQuotaMachConstraint Added for CDF.

		std::string m_SubmitterConstraintStr;

		// The priority round (see negotiatePriorityRound).  No constraint
		// means no round.
		std::unique_ptr<classad::ExprTree> m_priority_submitter_constraint;
		// Narrows the priority round to the slots it matches; none means
		// every slot.
		std::unique_ptr<classad::ExprTree> m_priority_slot_constraint;
		std::string m_JobConstraintStr;

		bool m_staticRanks;

		std::map<std::string, std::string> NegotiatorMatchExprs;

		std::map<std::string, time_t> ScheddsTimeInCycle;

		CollectorList* Collectors;

		std::map<std::string, MapEntry*> stashedAds;

		groupQuotasHashType groupQuotasHash;

		// rank condition on matches
		ExprTree *rankCondStd;// no preemption or machine rank-preemption 
							  // i.e., (Rank > CurrentRank)
		ExprTree *rankCondPrioPreempt;// prio preemption (Rank >= CurrentRank)

		// the accounting subsystem
		Accountant accountant;

		// Cache of socket connections to schedds
		SocketCache	*sockCache;

		// DaemonCore Timer ID for periodic negotiations
		int negotiation_timerID;
		bool GotRescheduleCmd;

		// external references in startd ads ... used for autoclustering
		std::string job_attr_references;

		// Epoch time when we started/finished most rescent negotiation cycle
		time_t startedLastCycleTime;
		time_t completedLastCycleTime;

		// diagnostics
		// did we reject the last match b/c of...
		int rejForNetwork; 		//   - limited network capacity?
		int rejForNetworkShare;	//   - limited network fair-share?
		int rejForConcurrencyLimit;	//   - limited concurrency?
		int rejPreemptForPrio;	//   - insufficient prio to preempt?
		int rejPreemptForPolicy; //   - PREEMPTION_REQUIREMENTS == False?
		int rejPreemptForRank;	//   - startd RANKs new job lower?
		int rejForSubmitterLimit;   //   - not enough group quota?
		int rejForSubmitterCeiling;   //   - not enough submitter ceiling ?
	std::set<std::string> rejectedConcurrencyLimits;
	std::string lastRejectedConcurrencyString;
		bool m_dryrun;


		// Class used to store each individual entry in the
		// 'Match List' --- see class MatchListType below.
		class AdListEntry
		{
		public:
			AdListEntry() {
				RankValue = -(FLT_MAX);
				PreJobRankValue = -(FLT_MAX);
				PostJobRankValue = -(FLT_MAX);
				PreemptRankValue = -(FLT_MAX);
				PreemptStateValue = Matchmaker::PREEMPTION_UNSET;
				ad = NULL;
			}			  
			double			RankValue;
			double			PreJobRankValue;
			double			PostJobRankValue;
			double			PreemptRankValue;
			PreemptState	PreemptStateValue;
			std::string			DslotClaims;
			ClassAd *ad;
		};

		/** This class is just like ClassAdList, expept that it will
		    also invoke Matchmaker::DeleteMatchList in the destructor.
			We want this because DeleteMatchList will dereference pointers
			to ads in this ClassAdList, so this must hapen before the
			ads are deleted.
		*/
		class ClassAdList_DeleteAdsAndMatchList: public ClassAdList
		{
		public:
			ClassAdList_DeleteAdsAndMatchList(Matchmaker * const p) : 
				pMatchmaker(p) {};
			virtual ~ClassAdList_DeleteAdsAndMatchList() {
				pMatchmaker->DeleteMatchList();
			};
		private:
			Matchmaker * const pMatchmaker;
		};

		void DeleteMatchList();

		// List of matches.
		// This list is essentially a list of sorted matching
		// machine ads for a job ad of a given autocluster from
		// a given user and schedd.
		// When a job ad arrives, we store all machine ads that
		// match into this object --- a 'match list'.   We then
		// sort this list, and 'pop' off the top candidate.
		// Then if the next job the negotiator considers is the
		// same autocluster, we can just pop the next candidate
		// off of this list instead of traversing through all the
		// machine ads and resorting.
		class MatchListType
		{
		public:

			ClassAd* pop_candidate(std::string &dslot_claims);
				// Return the previously-pop'd candidate back into the list.
				// Note that this assumes there is empty space in the front of the list
				// Also assume list was already sorted.
				// Returns false if there was no space (i.e., this wasn't previously pop'd).
			bool insert_candidate(ClassAd * candidate,
					double candidateRankValue,
					double candidatePreJobRankValue,
					double candidatePostJobRankValue,
					double candidatePreemptRankValue,
					PreemptState candidatePreemptState);
			bool cache_still_valid(ClassAd &request,ExprTree *preemption_req,
				ExprTree *preemption_rank,bool preemption_req_unstable, bool preemption_rank_unstable);
			void get_diagnostics(int & rejForNetwork,
					int & rejForNetworkShare,
					int & rejForConcurrencyLimit,
					int & rejPreemptForPrio,
					int & rejPreemptForPolicy,
					int & rejPreemptForRank,
					int & rejForSubmitterLimit,
					int & rejForSubmitterCeiling) const;
			void set_diagnostics(int rejForNetwork,
					int rejForNetworkShare,
					int rejForConcurrencyLimit,
					int rejPreemptForPrio,
					int rejPreemptForPolicy,
					int rejPreemptForRank,
					int rejForSubmitterLimit,
					int rejForSubmitterCeiling);
			void add_candidate(ClassAd* candidate,
					double candidateRankValue,
					double candidatePreJobRankValue,
					double candidatePostJobRankValue,
					double candidatePreemptRankValue,
					PreemptState candidatePreemptState,
					const std::string &candidateDslotClaims);
			void sort();
			int length() const { return adListLen - adListHead; }

			MatchListType(int maxlen);
			~MatchListType();

			void increment_rejForSubmitterLimit() { m_rejForSubmitterLimit++; }


		private:
			
			// AdListEntry* peek_candidate();
			static bool sort_compare(const AdListEntry &Elem1, const AdListEntry &Elem2);
			AdListEntry* AdListArray;			
			int adListMaxLen;	// max length of AdListArray
			int adListLen;		// current length of AdListArray
			int adListHead;
			bool already_sorted;
			// rejection reasons
			int m_rejForNetwork; 		//   - limited network capacity?
			int m_rejForNetworkShare;	//   - limited network fair-share?
			int m_rejForConcurrencyLimit;	//   - limited concurrency?
			int m_rejPreemptForPrio;	//   - insufficient prio to preempt?
			int m_rejPreemptForPolicy; //   - PREEMPTION_REQUIREMENTS == False?
			int m_rejPreemptForRank;    //   - startd RANKs new job lower?
			int m_rejForSubmitterLimit;     //  - not enough group quota?
			int m_rejForSubmitterCeiling;     //  - not enough submitter ceiling?
			float m_submitterLimit;
			
			
		};
		MatchListType* MatchList;
		int cachedAutoCluster;
		char* cachedName;
		char* cachedAddr;
		double cachedPrio;
		bool cachedOnlyForStartdRank;

        // set at startup/restart/reinit
        GroupEntry* hgq_root_group;
		std::vector<GroupEntry*> hgq_groups;
        bool accept_surplus;
        bool autoregroup;

		bool force_my_slot_weight{false};

        // true if resource ads with consumption policies are present
        // for the current negotiation cycle
        bool cp_resources;

		int prevLHF;

		char *slotWeightStr;
		
		#define MAX_NEGOTIATION_CYCLE_STATS 100
		class NegotiationCycleStats *negotiation_cycle_stats[MAX_NEGOTIATION_CYCLE_STATS];
		int num_negotiation_cycle_stats;

		// Monotonic negotiation-cycle counter, bumped once at the start of each
		// cycle.  Used to age out slot-bundle progress records.
		long m_negotiation_cycle_num{0};

		// Cross-cycle slot-bundle progress, keyed by (schedd name, bundle id).
		// Populated as the negotiator observes bundle resource requests; an
		// entry not re-injected for BUNDLE_PROGRESS_STALE_CYCLES cycles is
		// presumed satisfied (the schedd stopped injecting it) and pruned.
		std::map<BundleKey, BundleProgress> m_bundle_progress;

		// Slots matched for slot bundles since this negotiator started.  Unlike
		// m_bundle_progress this is not aged out when a bundle completes, so it
		// answers "are bundles being used in this pool at all".
		int m_bundle_slots_matched_total{0};

		void StartNewNegotiationCycleStat();
		void publishNegotiationCycleStats( ClassAd *ad );
};
GCC_DIAG_ON(float-equal)


#endif//__MATCHMAKER_H__
