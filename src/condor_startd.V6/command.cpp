/***************************************************************
 *
 * Copyright (C) 1990-2012, Condor Team, Computer Sciences Department,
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
#include "condor_mkstemp.h"
#include "startd.h"
#include "ipv6_hostname.h"
#include "consumption_policy.h"
#include "credmon_interface.h"
#include "condor_holdcodes.h"
#include "condor_config.h"
#include "safe_fopen.h"

#include <map>

/* XXX fix me */
#include "../condor_sysapi/sysapi.h"

static int deactivate_claim(Stream *stream, Resource *rip, int cmd);

int
command_handler(int cmd, Stream* stream )
{
	int rval = FALSE;
	Resource* rip;
	if( ! (rip = stream_to_rip(stream)) ) {
		dprintf(D_ALWAYS, "Error: problem finding resource for %d (%s)\n", cmd, getCommandString(cmd));

		// Let's not just hang up if we failed to find the claim ID.
		switch( cmd ) {
			case ALIVE:
				// This isn't KEEP_STREAM and therefore meaningless?
				return FALSE;
				break;
			case DEACTIVATE_CLAIM:
			case DEACTIVATE_CLAIM_FORCIBLY:
			case DEACTIVATE_CLAIM_JOB_DONE:
			case DEACTIVATE_CLAIM_FINAL_XFER:
			case REACTIVATE_CLAIM_CHECK:
				stream->encode();

				ClassAd response_ad;
				response_ad.Assign(ATTR_START, false /* the claim has closed */ );
				if( !putClassAd(stream, response_ad) || !stream->end_of_message() ) {
					dprintf(D_FULLDEBUG, "Failed to send response ClassAd after receiving invalid claim ID..\n");
				}
				return FALSE;
				break;
		}

		return FALSE;
	}
	State s = rip->state();

		// The rest of these only make sense in claimed state 
	if( s != claimed_state ) {
		rip->log_ignore( cmd, s );
		return FALSE;
	}
	switch( cmd ) {
	case ALIVE:
		rval = rip->got_alive();
		break;
	case DEACTIVATE_CLAIM:
	case DEACTIVATE_CLAIM_FORCIBLY:
	case DEACTIVATE_CLAIM_JOB_DONE:
	case DEACTIVATE_CLAIM_FINAL_XFER:
	case REACTIVATE_CLAIM_CHECK:
		rval = deactivate_claim(stream, rip, cmd);
		break;
	}
	return rval;
}

int
deactivate_claim(Stream *stream, Resource *rip, int cmd)
{
	bool graceful = cmd == DEACTIVATE_CLAIM || cmd == DEACTIVATE_CLAIM_FINAL_XFER;
	bool job_done = cmd == DEACTIVATE_CLAIM_JOB_DONE;
	bool final_xfer = cmd == DEACTIVATE_CLAIM_FINAL_XFER;

	auto & ep_event = ep_eventlog.composeEvent(ULOG_EP_DEACTIVATE_CLAIM, rip);
	ep_event.Ad().Assign("Force", !graceful);
	ep_event.Ad().Assign("Success", false); // assume failure
	if (job_done) ep_event.Ad().Assign("JobDone", true);

	static int failureMode = -1;
	if( failureMode == -1 ) {
		failureMode = param_integer( "COALESCE_FAILURE_MODE", 0 );
	}
	if( failureMode == 5 ) {
		ep_eventlog.flush();
		return FALSE;
	}

	int rval = 0;

	// are factors external to the claim telling us to close the claim?
	bool claim_is_closing = rip->hasPreemptingClaim()
		|| rip->activity() == retiring_act
		|| rip->state() == preempting_state
		|| rip->isDraining();

	// check the claim itself to see if it will permit reactivation
	// we may want to re-revaluate CLAIM_WORKLIFE here, give it a last chance to object
	if ( ! claim_is_closing && rip->r_cur) {
		if ( ! rip->r_cur->mayReactivate() || rip->claimWorklifeExpired()) {
			claim_is_closing = true;
		}
	}
	if (claim_is_closing) ep_event.Ad().Assign("Closing", true);

	if (job_done) {
		if (rip->deactivate_claim_job_done(stream, claim_is_closing)) {
			// starter is still unreaped, so we want to wait for it to reap.
			// before we reply to the deactivate
			return KEEP_STREAM;
		}
	}

		// send response to shadow before killing starter to avoid a
		// 3-way deadlock (under windows) where startd blocks trying to
		// authenticate DC_RAISESIGNAL to starter while starter is
		// blocking trying to send update to shadow.
	stream->encode();

	ClassAd response_ad;
	response_ad.Assign(ATTR_START,!claim_is_closing);
	if( !putClassAd(stream, response_ad) || !stream->end_of_message() ) {
		dprintf(D_FULLDEBUG,"Failed to send response ClassAd in deactivate_claim.\n");
			// Prior to 7.0.5, no response ClassAd was expected.
			// Anyway, failure to send it is not (currently) critical
			// in any way.

		claim_is_closing = false;
	}
	// At this point, since we've put the ClassAd response on the wire,
	// if we correctly decided the response above, nothing we can do from
	// here on can change the correctness of that response.  The code
	// from here on down appears to support that assertion.  So, this is
	// the right place to exit if this is just the starter asking if it
	// should restart a self-checkpointing job.
	if( cmd == REACTIVATE_CLAIM_CHECK ) { return rval; }

	if( rip->r_cur && ! job_done) {
		if (final_xfer) {
			rval = rip->deactivate_claim_final_xfer();
		} else if(graceful) {
			rval = rip->deactivate_claim();
		} else {
			rval = rip->deactivate_claim_forcibly();
		}
	}
	ep_event.Ad().Assign("Success", rval != FALSE);
	ep_eventlog.flush();


	if( claim_is_closing && rip->r_cur ) {
			// We told the submit-side this claim is closing, so there is
			// no need to exchange RELEASE_CLAIM messages.  Behave as
			// though the schedd has already sent us RELEASE_CLAIM.
		rip->r_cur->scheddClosedClaim();
		// JEF reason already set by deactivate_claim(), make optional here?
		rip->release_claim("Claim deactivated", CONDOR_HOLD_CODE::ClaimDeactivated, 0);
	}

	return rval;
}

int
command_activate_claim(int cmd, Stream* stream )
{
	std::string secret;
	if( ! stream->get_secret(secret) ) {
		dprintf( D_ALWAYS, "Can't read ClaimId\n" );
		return FALSE;
	}
	const char * id = secret.c_str();
	Resource* rip = resmgr->get_by_cur_id(id); // if this is an old claim id, the rip will be nullptr

	bool send_failure_ad = false;
	const char * protocol_mismatch = nullptr;
	std::unique_ptr<ClassAd> requestAd(new ClassAd);

	// This future_int used to be the starter version (i.e. STANDARD vs VANILLA)
	// This is now ignored, someday we may use it for something new
	int future_int = 0;
	if ( ! stream->code(future_int)) {
		protocol_mismatch = "expected int";
	} else if ( ! getClassAd(stream, *requestAd.get())) {
		protocol_mismatch = "expected request ad";
	} else if ( ! stream->end_of_message()) {
		protocol_mismatch = "expected end_of_message";
	}

	// if request has attributes that control the reply, look them up and then
	// delete them from the request ad
	const char * ATTR_send_failure_ad = "_condor_send_activation_failure_ad";
	if (requestAd->Lookup(ATTR_send_failure_ad)) {
		requestAd->LookupBool(ATTR_send_failure_ad, send_failure_ad);
		requestAd->Delete(ATTR_send_failure_ad);
	}

	if (protocol_mismatch) {
		Sock* sock = (Sock*)stream;
		std::string shadow_addr = sock->peer_addr().to_ip_string();
		if (rip) {
			rip->dprintf(D_ERROR, "Incomplete ACTIVATE command. %s. From %s\n", protocol_mismatch, shadow_addr.c_str());
		} else {
			dprintf(D_ERROR, "Incomplete ACTIVATE command for old or invalid claim id. %s. From %s\n", protocol_mismatch, shadow_addr.c_str());
		}
		refuse(stream, send_failure_ad, CONDOR_HOLD_CODE::ActivationRefusedBadRequest, protocol_mismatch);
		return FALSE;
	}

	if (resmgr->isShuttingDown()) {
		if (rip) { rip->log_shutdown_ignore( cmd ); }
		else { dprintf(D_ALWAYS, "Got ACTIVATE_CLAIM while shutting down, refusing.\n"); }
		refuse(stream, send_failure_ad, CONDOR_HOLD_CODE::StartdShutdown, "STARTD is shutting down");
		return FALSE;
	}

	if( !rip ) {
		ClaimIdParser idp( id );
		dprintf( D_ALWAYS, 
				 "Error: can't find resource with ClaimId (%s) for %d (%s)\n", idp.publicClaimId(), cmd, getCommandString(cmd) );
		refuse(stream, send_failure_ad, CONDOR_HOLD_CODE::ActivationRefusedClaimNotFound, "ClaimId not found");
		return FALSE;
	}

	State s = rip->state();
	Activity a = rip->activity();

	if( s != claimed_state ) {
			// If we're not already claimed, any kind of
			// ACTIVATE_CLAIM is invalid.
		rip->log_ignore( ACTIVATE_CLAIM, s );
		refuse(stream, send_failure_ad, CONDOR_HOLD_CODE::ActivationRefusedUnclaimed, "Not claimed");
		return FALSE;
	}

	if( rip->isDeactivating() ) { 
			// We're in the middle of deactivating another claim, so
			// tell the shadow to try again.  Any shadow before 6.1.9
			// will just treat this like a "NOT_OK", which is what
			// we'd expect.  However, a 6.1.9 or later shadow will
			// honor the try again, sleep a little while, and try to
			// initiate a new ACTIVATE_CLAIM protocol.
		const char * deactivating_reason = rip->isDeactivatingReason();
		if ( ! deactivating_reason) { deactivating_reason = "starter is still alive"; }
		rip->dprintf( D_ALWAYS, 
					  "Got activate claim while %s. Telling shadow to try again later.\n", deactivating_reason );
		if (send_failure_ad) {
			refuseX(stream, CONDOR_HOLD_CODE::ActivationRefusedStillCleaning, deactivating_reason, CONDOR_TRY_AGAIN);
		} else {
			reply(stream, CONDOR_TRY_AGAIN);
		}
		return FALSE;
	}
	
		// If we got this far and we're not in claimed/idle, there
		// really is a problem activating the claim.
	if( a != idle_act ) {
		rip->log_ignore( ACTIVATE_CLAIM, s, a );
		refuse(stream, send_failure_ad, CONDOR_HOLD_CODE::ActivationRefusedNotIdle, "Slot is not idle");
		return FALSE;
	}

	// If we got to here, the command and the slot state is valid
	// so Do the work, and send a reply.
	return activate_claim(rip, stream, requestAd.release(), send_failure_ad);
}

int
command_vacate_all(int cmd, Stream* ) 
{
	dprintf( D_ALWAYS, "command_vacate_all() called.\n" );
	switch( cmd ) {
	case VACATE_ALL_CLAIMS:
		dprintf( D_ALWAYS, "State change: received VACATE_ALL_CLAIMS command\n" );
		resmgr->vacate_all(false, "Claim vacated by the administrator", CONDOR_HOLD_CODE::StartdVacateCommand, 0);
		break;
	case VACATE_ALL_FAST:
		dprintf( D_ALWAYS, "State change: received VACATE_ALL_FAST command\n" );
		resmgr->vacate_all(true, "Claim vacated by the administrator", CONDOR_HOLD_CODE::StartdVacateCommand, 0);
		break;
	default:
		EXCEPT( "Unknown command (%d) in command_vacate_all", cmd );
		break;
	}
	return TRUE;
}


int
command_x_event(int, Stream* s ) 
{
	// Simple attempt to avoid D_ALWAYS warnings from registering twice.
	static Stream * lastStashed = NULL;
	bool valid_xevent = false;

		// Only trust events over the network if the network message
		// originated from our local machine.
	if ( !s ||							// trust calls from within the startd
		 (s && s->peer_is_local())		// trust only sockets from local machine
	   )
	{
		int delta = 0 - (s ? 0 : startup_keyboard_boost);
		sysapi_last_xevent(delta);
		valid_xevent = true;
	} else {
		dprintf( D_ALWAYS,
			"ERROR command_x_event received from %s is not local - discarded\n",
			s->peer_ip_str() );
	}

	if( s ) {
		s->end_of_message();

		if( lastStashed != s ) {
			int rc = daemonCore->Register_Command_Socket( s, "kbdd socket" );
			if( rc < 0 ) {
				dprintf( D_ALWAYS, "Failed to register kbdd socket for updates: error %d.\n", rc );
				if (valid_xevent && resmgr) {
					resmgr->got_cmd_xevent();
				}
				return FALSE;
			}
			lastStashed = s;
		}

		if (valid_xevent && resmgr) {
			resmgr->got_cmd_xevent();
		}
		return KEEP_STREAM;
	}
	// we are called without a socket on startup, no need to notify resmgr
	return TRUE;
}


int
command_give_state(int, Stream* stream ) 
{
	int rval = TRUE;
	dprintf( D_FULLDEBUG, "command_give_state() called.\n" );
	stream->encode();
	if ( ! stream->put( state_to_string(resmgr->state()) ) ||
		 ! stream->end_of_message() ) {
		dprintf( D_FULLDEBUG, "command_give_state(): failed to send state\n" );
		rval = FALSE;
	}
	return rval;
}

int
command_give_totals_classad( int, Stream* stream ) 
{
	int rval = FALSE;
	dprintf( D_FULLDEBUG, "command_give_totals_classad() called.\n" );
	stream->encode();
	if( resmgr->totals_classad ) {
		putClassAd( stream, *resmgr->totals_classad );
		rval = TRUE;
	}
	stream->end_of_message();
	return rval;
}


int
command_request_claim(int cmd, Stream* stream )
{
	Resource* rip;
	int rval;

	std::string secret;
	if( ! stream->get_secret(secret) ) {
		dprintf( D_ALWAYS, "command_request_claim(): Can't read ClaimId\n" );
		reply(stream, NOT_OK);
		return FALSE;
	}
	const char * id = secret.c_str();

	rip = resmgr->get_by_any_id( id, true );
	if( !rip ) {
		ClaimIdParser idp( id );
		dprintf( D_ALWAYS, 
				 "Error: can't find resource with ClaimId (%s) for %d (%s)\n", idp.publicClaimId(), cmd, getCommandString(cmd) );
		reply(stream, NOT_OK);
		return FALSE;
	}

	if( resmgr->isShuttingDown() ) {
		rip->log_shutdown_ignore( cmd );
		reply(stream, NOT_OK);
		return FALSE;
	}

	State s = rip->state();
	if( s == preempting_state ) {
		rip->log_ignore( REQUEST_CLAIM, s );
		reply(stream, NOT_OK);
		return FALSE;
	}

	if (rip->isDraining() && resmgr->gracefulDrainingTimeRemaining(rip) < 20) {
		rip->dprintf( D_ALWAYS, "Got %s near end of draining, ignoring.\n",
			getCommandString(REQUEST_CLAIM) );
		reply(stream, NOT_OK);
		return FALSE;
	}

	Claim *claim = NULL;
	if( rip->state() == claimed_state && !rip->is_partitionable_slot() ) {
		if( rip->r_pre_pre ) {
			claim = rip->r_pre_pre;
		}
		else {
			claim = rip->r_pre;
		}
		// d-slots can have a split-claim id stored in the r_claims collection.
		// Scan the whole collection, matching how get_by_any_id() found this
		// resource; the matching claim is not necessarily at the front.
		if (Claim * split = rip->is_split_claim_id(id)) {
			claim = split;
		}
	} else {
		claim = rip->r_cur;
	}
	if( !claim ) {
			// get_by_any_id() found this resource by a claim id we can no
			// longer resolve to a live claim here (e.g. a claimed d-slot whose
			// preempting claim is gone, or a stale/racing request during
			// preemption).  Reject gracefully rather than aborting the startd.
		rip->log_ignore( REQUEST_CLAIM, s );
		reply(stream, NOT_OK);
		return FALSE;
	}
	if( !claim->idMatches(id) ) {
			// This request doesn't match the right claim ID.  It must
			// match one of the other claim IDs associated with this
			// resource (e.g. because the negotiator matched the job
			// against a stale machine ClassAd).
		rip->log_ignore( REQUEST_CLAIM, s );
		reply(stream, NOT_OK);
		return FALSE;
	}

	rval = request_claim( rip, claim, id, stream );
	return rval;
}

int
command_release_claim(int cmd, Stream* stream ) 
{
	std::string secret;
	if( ! stream->get_secret(secret) ) {
		dprintf( D_ALWAYS, "Can't read ClaimId\n" );
		reply(stream, NOT_OK);
		return FALSE;
	}
	const char * id = secret.c_str();

	Resource* rip = resmgr->get_by_any_id( id );
	if( !rip ) {
		ClaimIdParser idp( id );
		dprintf( D_ALWAYS, 
				 "Error: can't find resource with ClaimId (%s) for %d (%s); perhaps this claim was removed already.\n", idp.publicClaimId(), cmd, getCommandString(cmd) );
		reply(stream, NOT_OK);
		return FALSE;
	}

	if( !stream->end_of_message() ) {
		ClaimIdParser idp( id );
		dprintf( D_ALWAYS,
				 "Error: can't read end of message for RELEASE_CLAIM %s.\n",
				 idp.publicClaimId() );
		return FALSE;
	}

	auto & ep_event = ep_eventlog.composeEvent(ULOG_EP_RELEASE_CLAIM, rip);

	State s = rip->state();

	// stash current user
	std::string curuser;
	if (rip->r_cur && rip->r_cur->client() && !rip->r_cur->client()->c_user.empty()) {
		curuser = rip->r_cur->client()->c_user;
	}

	//There are two cases: claim id is the current or the preempting claim
	if( rip->r_pre && rip->r_pre->idMatches(id) ) {
		// preempting claim is being canceled by schedd
		rip->dprintf( D_ALWAYS, 
		              "State change: received RELEASE_CLAIM command from preempting claim\n" );
		rip->r_pre->scheddClosedClaim();
		rip->removeClaim(rip->r_pre);
		goto success_exit;
	}
	else if( rip->r_pre_pre && rip->r_pre_pre->idMatches(id) ) {
		// preempting preempting claim is being canceled by schedd
		rip->dprintf( D_ALWAYS, 
		              "State change: received RELEASE_CLAIM command from preempting preempting claim\n" );
		rip->r_pre_pre->scheddClosedClaim();
		rip->removeClaim(rip->r_pre_pre);
		goto success_exit;
	}
	else if( rip->r_cur && rip->r_cur->idMatches(id) ) {
		if( (s == claimed_state) || (s == matched_state) ) {
			rip->dprintf( D_ALWAYS, 
						  "State change: received RELEASE_CLAIM command\n" );
			rip->r_cur->scheddClosedClaim();
			// The shadow is either gone and not coming back, or it no
			// longer cares what the starter has to say; make sure we don't
			// tie up a slot waiting out the job lease period for a reconnect.
			rip->kill_claim("Schedd released the claim", CONDOR_HOLD_CODE::StartdReleaseCommand, 0);
			goto success_exit;
		}
	}

	// not a known claim id, or one that is not currently claimed, or
	// a consumption policy claim id, for which a release action isn't valid.
	rip->log_ignore( cmd, s );

	ep_event.Ad().Assign("Success", false);
	ep_eventlog.flush();
	return FALSE;

success_exit:

	ep_event.Ad().Assign("Success", true);
	ep_eventlog.flush();

	if ( ! curuser.empty()) {
		// Does this user currently own other resources on this machine?
		auto_free_ptr cred_dir_krb(param("SEC_CREDENTIAL_DIRECTORY_KRB"));
		if (cred_dir_krb) {

			int ResCount = resmgr->claims_for_this_user(curuser);
			if (ResCount == 0) {
				dprintf(D_FULLDEBUG, "user %s no longer has any claims, marking KRB cred for sweeping.\n", curuser.c_str());
				credmon_mark_creds_for_sweeping(cred_dir_krb, curuser.c_str(), credmon_type_KRB);
			} else {
				dprintf(D_FULLDEBUG, "user %s still has %d claims\n", curuser.c_str(), ResCount);
			}
		}
	}

	return TRUE;
}

int command_suspend_claim(int cmd, Stream* stream )
{
	int rval=FALSE;

	std::string secret;
	if( ! stream->get_secret(secret) ) {
		dprintf( D_ALWAYS, "Can't read ClaimId\n" );
		reply(stream, NOT_OK);
		return FALSE;
	}
	const char * id = secret.c_str();

	Resource* rip = resmgr->get_by_cur_id( id );
	if( !rip ) {
		ClaimIdParser idp( id );
		dprintf( D_ALWAYS, "Error: can't find resource with ClaimId (%s) for %d (%s)\n", idp.publicClaimId(), cmd, getCommandString(cmd) );
		reply(stream, NOT_OK);
		return FALSE;
	}
	
	State s = rip->state();
	switch( s ) {
	case claimed_state:
		rip->dprintf( D_ALWAYS, "State change: received SUSPEND_CLAIM command\n" );
		rval = rip->suspend_claim();
		break;
	default:
		rip->log_ignore( cmd, s );
		return FALSE;
	}

	return rval;
}

int command_continue_claim(int cmd, Stream* stream )
{
	int rval=FALSE;
	std::string secret;
	
	if( ! stream->get_secret(secret) ) {
		dprintf( D_ALWAYS, "Can't read ClaimId\n" );
		reply(stream, NOT_OK);
		return FALSE;
	}
	const char* id = secret.c_str();

	Resource* rip = resmgr->get_by_cur_id( id );
	if( !rip ) 
	{
		ClaimIdParser idp( id );
		dprintf( D_ALWAYS, "Error: can't find resource with ClaimId (%s) for %d (%s)\n", idp.publicClaimId(), cmd, getCommandString(cmd) );
		reply(stream, NOT_OK);
		return FALSE;
	}
	
	State s = rip->state();
	switch( rip->activity() ) {
		case suspended_act:
			rip->dprintf( D_ALWAYS, "State change: received CONTINUE_CLAIM command\n" );
			rval=rip->continue_claim();
			break;
		default:
			rip->log_ignore( cmd, s, rip->activity() );
			return FALSE;
	}		
	
	return rval;
}


int
command_name_handler(int cmd, Stream* stream ) 
{
	char* name = NULL;
	Resource* rip;

	if( ! stream->code(name) ) {
		dprintf( D_ALWAYS, "Can't read name\n" );
		free( name );
		return FALSE;
	}
	if( ! stream->end_of_message() ) {
		dprintf( D_ALWAYS, "Can't read end_of_message\n" );
		free( name );
		return FALSE;
	}
	rip = resmgr->get_by_name( name );
	if( !rip ) {
		dprintf( D_ALWAYS, 
				 "Error: can't find resource with name (%s)\n",
				 name );
		free( name );
		return FALSE;
	}
	free( name );

	State s = rip->state();
	switch( cmd ) {
	case VACATE_CLAIM:
		switch( s ) {
		case claimed_state:
		case matched_state:
#if HAVE_BACKFILL
		case backfill_state:
#endif /* HAVE_BACKFILL */
			rip->dprintf( D_ALWAYS, 
						  "State change: received VACATE_CLAIM command\n" );
			return rip->retire_claim(false, "Claim vacated by the administrator", CONDOR_HOLD_CODE::StartdVacateCommand, 0);
			break;

		default:
			rip->log_ignore( cmd, s );
			return FALSE;
			break;
		}
		break;
	case VACATE_CLAIM_FAST:
		switch( s ) {
		case claimed_state:
		case matched_state:
		case preempting_state:
#if HAVE_BACKFILL
		case backfill_state:
#endif /* HAVE_BACKFILL */
			rip->dprintf( D_ALWAYS,
						  "State change: received VACATE_CLAIM_FAST command\n" );
			return rip->kill_claim("Claim vacated by the administrator", CONDOR_HOLD_CODE::StartdVacateCommand, 0);
			break;
		default:
			rip->log_ignore( cmd, s );
			return FALSE;
			break;
		}
		break;
	default:
		EXCEPT( "Unknown command (%d) in command_name_handler", cmd );
	}
	return FALSE;
}


int
command_match_info(int cmd, Stream* stream ) 
{
	int rval = FALSE;

	std::string secret;
	if( ! stream->get_secret(secret) ) {
		dprintf( D_ALWAYS, "Can't read ClaimId\n" );
		return FALSE;
	}
	// Newer negotiators send a trailing ClassAd of match metadata (currently
	// slot-bundle info) after the claim id.  Read it only when the peer is new
	// enough to have sent it; an older negotiator's MATCH_INFO ends right after
	// the claim id.  The send side is gated on our version the same way.
	// The ad stays empty for an older negotiator, and match_info() then leaves
	// the claim's bundle info alone.
	//
	ClassAd match_ad;
	const CondorVersionInfo *vi = stream->get_peer_version();
	if( vi && vi->built_since_version(26, 1, 0) ) {
		if( !getClassAd(stream, match_ad) ) {
			// The peer said it would send this ad, so a failure here means the
			// stream is at an unknown offset; carrying on would read the rest
			// of the message out of a stream we can no longer place.
			dprintf( D_ALWAYS, "Error: can't read MATCH_INFO metadata ad.\n" );
			return FALSE;
		}
	}
	if( !stream->end_of_message() ) {
		dprintf( D_ALWAYS, "Error: can't read end of message for MATCH_INFO.\n" );
		return FALSE;
	}
	const char * id = secret.c_str();

		// Find Resource object for this ClaimId
	Resource* rip = resmgr->get_by_any_id( id );
	if( !rip ) {
		ClaimIdParser idp( id );
		dprintf( D_ALWAYS,
				 "Error: can't find resource with ClaimId (%s)\n", idp.publicClaimId() );
		return FALSE;
	}

	if( resmgr->isShuttingDown() ) {
		rip->log_shutdown_ignore( cmd );
		return FALSE;
	}

		// Check resource state.  Ignore if we're preempting or
		// matched, otherwise process the command. 
	State s = rip->state();
	if( s == matched_state || s == preempting_state || rip->r_has_cp ) {
		rip->log_ignore( MATCH_INFO, s );
		rval = FALSE;
	} else {
		rval = match_info( rip, id, match_ad );
	}
	return rval;
}

int
command_query_ads(int cmd, Stream* stream) 
{
	ClassAd queryAd;
	ClassAd *ad;
	ClassAdList ads;
	// for now, assume that command is either QUERY_STARTD_ADS
	// or we use the TargetType attribute of the query ad to determine which ads to return
	AdTypes whichAds = (cmd == QUERY_STARTD_ADS) ? AdTypes::SLOT_AD : AdTypes::BOGUS_AD;
	int more = 1, num_ads = 0;
   
	dprintf( D_FULLDEBUG, "In command_query_ads\n" );

	stream->decode();
    stream->timeout(15);
	if( !getClassAd(stream, queryAd) || !stream->end_of_message()) {
        dprintf( D_ALWAYS, "Failed to receive query on TCP: aborting\n" );
		return FALSE;
	}

		// Construct a list of all our ClassAds that match the query
	resmgr->makeAdList( ads, whichAds, queryAd );

	classad::References proj;
	std::string projection;
	if (queryAd.LookupString(ATTR_PROJECTION, projection) && ! projection.empty()) {
		StringTokenIterator list(projection);
		const std::string * attr;
		while ((attr = list.next_string())) { proj.insert(*attr); }
	}

		// Now, return the ClassAds that match.
	stream->encode();
	ads.Open();
	while( (ad = ads.Next()) ) {
		if( !stream->code(more) || !putClassAd(stream, *ad, PUT_CLASSAD_NO_PRIVATE, proj.empty() ? NULL : &proj) ) {
			dprintf (D_ALWAYS, 
						"Error sending query result to client -- aborting\n");
			return FALSE;
		}
		num_ads++;
	}

		// Finally, close up shop.  We have to send NO_MORE.
	more = 0;
	if( !stream->code(more) || !stream->end_of_message() ) {
		dprintf( D_ALWAYS, "Error sending EndOfResponse (0) to client\n" );
		return FALSE;
	}
    dprintf( D_FULLDEBUG, "Sent %d ads in response to query\n", num_ads ); 
	return TRUE;
}

int
command_vm_universe( int cmd, Stream* stream )
{
	char *value = NULL; // Pid of Starter
	int starter_pid = 0;
	int vm_pid = 0;

	stream->decode();
	stream->timeout(5);
	if( !stream->code(value) ) {
		dprintf( D_ALWAYS, "command_vm_universe: "
							"Can't read PID of local starter\n");
		if( value ) {
			free(value);
		}
		return FALSE;
	}
	starter_pid = (int)strtol(value, (char **)NULL, 10);
	if( starter_pid <= 0 ) {
		dprintf( D_ALWAYS, "command_vm_universe: "
							"Invalid PID of starter\n");
		free(value);
		return FALSE;
	}
	free(value);
	value = NULL;

	switch( cmd ) {
		case VM_UNIV_GAHP_ERROR:
			resmgr->m_vmuniverse_mgr.checkVMUniverse();
			break;
		case VM_UNIV_VMPID:
			// Read vm pid
			value = NULL;
			if( !stream->code(value) ) {
				dprintf( D_ALWAYS, "command_vm_universe: "
						"Can't read PID of process for a VM\n");
				if( value ) {
					free(value);
				}
				return FALSE;
			}
			vm_pid = (int)strtol(value, (char **)NULL, 10);
			if( vm_pid < 0 ) {
				dprintf( D_ALWAYS, "command_vm_universe: "
						"Invalid PID(%s) of process for a VM\n", value);
				free(value);
				return FALSE;
			}
			free(value);
			value = NULL;

			resmgr->m_vmuniverse_mgr.addProcessForVM(starter_pid, vm_pid);
			break;
		case VM_UNIV_GUEST_IP:
			value = NULL;
			if( !stream->code(value) ) {
				dprintf( D_ALWAYS, "command_vm_universe: "
						"Can't read IP of VM\n");
				if( value ) {
					free(value);
				}
				return FALSE;
			}
			resmgr->m_vmuniverse_mgr.addIPForVM(starter_pid, value);
			free(value);
			value = NULL;
			break;
		case VM_UNIV_GUEST_MAC:
			value = NULL;
			if( !stream->code(value) ) {
				dprintf( D_ALWAYS, "command_vm_universe: "
						"Can't read MAC of VM\n");
				if( value ) {
					free(value);
				}
				return FALSE;
			}
			resmgr->m_vmuniverse_mgr.addMACForVM(starter_pid, value);
			free(value);
			value = NULL;
			break;
		default:
			dprintf( D_ALWAYS, "command_vm_universe(command=%d) is "
							"not supported\n", cmd);
	}

	dprintf( D_FULLDEBUG, "command_vm_universe(%s) is called from "
			"local starter(pid=%d).\n", getCommandString(cmd), starter_pid);

	if( !stream->end_of_message() ){
		dprintf( D_ALWAYS, "command_vm_universe: Can't read end_of_message\n");
		return FALSE;
	}

	return TRUE;
}

#if !defined(WIN32)
int
command_delegate_gsi_cred(int, Stream* stream )
{
	// The shadow is trying to delegate its user proxy, in case
	// we plan to use glexec to spawn the starter (which we will
	// if GLEXEC_STARTER is set in config)

	if( stream->type() != Stream::reli_sock ) {
		dprintf( D_ALWAYS, "request to delegate proxy via UDP denied\n");
		return FALSE;
	}
	ReliSock* sock = (ReliSock*)stream;
 
	//
	// 1) send OK if we need delegation (GLEXEC_STARTER is set),
	//    NOT_OK otherwise
	//
	if( ! sock->end_of_message() ) {
		dprintf( D_ALWAYS, "end of message error (1)\n" );
		return FALSE;
	}

	dprintf( D_ALWAYS, "GLEXEC_STARTER is no longer supported, cancelling delegation\n" );
	if( ! reply( sock, NOT_OK ) ) {
		dprintf( D_ALWAYS, "error sending NOT_OK to cancel delegation\n" );
			return FALSE;
		}
	return TRUE;
}
#endif

//////////////////////////////////////////////////////////////////////
// Protocol helper functions
//////////////////////////////////////////////////////////////////////

int
abort_claim( Resource* rip )
{
	switch( rip->state() ) {
	case claimed_state:
		if (rip->r_pre_pre) {
			rip->removeClaim( rip->r_pre_pre );
		} else if (rip->r_pre) {
			rip->removeClaim( rip->r_pre );
		}
		break;

	case owner_state:
			// no state change or other logic required
		break;

#if HAVE_BACKFILL
	case backfill_state:
			// For clarity, print this before changing the destination state.
		rip->dprintf( D_ALWAYS, "Claiming protocol failed\n" );
		if (rip->destination_state() == matched_state ) { 
			/*
			  We got the match notification, so we've already started
			  evicting the backfill job.  In this case, if we have to
			  abort the claim, the best we can do is change the
			  destination so we go back to owner instead of matched.
			  We still have to wait for the starter to exit. -Derek 
			*/
			rip->set_destination_state( owner_state );
		} else {
			/*
			  Otherwise, we were running normally when the claim
			  request came in we can just let it happily continue.  In
			  this case, all we've got to do here is delete our
			  current claim object and generate a new one. -Derek
			*/
			rip->removeClaim( rip->r_cur );
		}
		return FALSE;
		break;
#endif /* HAVE_BACKFILL */

	default:
		rip->dprintf( D_ALWAYS, "State change: claiming protocol failed\n" );
		rip->change_state( owner_state );
		return FALSE;
		break;
	}
	rip->dprintf( D_ALWAYS, "Claiming protocol failed\n" );
	return FALSE;
}

int
request_claim( Resource* rip, Claim *claim, const char* id, Stream* stream )
{
	ClassAd	*req_classad = new ClassAd;
	int cmd;
	bool success = false; // overall success of the request_claim
	double rank = 0;
	double oldrank = 0;
	std::string client_addr;
	std::string schedd_name;
	int interval;
	bool secure_claim_id = false;
	bool send_claimed_ad = false;
	bool send_leftovers = false;
	bool claim_pslot = false;
	bool pslot_already_claimed = false;
	bool want_matching = true;
	bool request_is_preempting = false;
	bool restore_cp_override = false;
	int num_dslots = 0;
	int pslot_claim_lease = 0;
	std::string workingCM;

	ClaimIdParser idp(id);
	consumption_map_t consumption;
	Resource* pslot = nullptr;
	std::vector<Resource*> new_dslots;
	auto & ep_event = ep_eventlog.composeEvent(ULOG_EP_REQUEST_CLAIM, rip);

	if( !rip->r_cur ) {
		EXCEPT( "request_claim: slot has no claim object." );
	}

	// we can get to here with either claim requests or preempting requests
	request_is_preempting = false;
	if (rip->r_pre && rip->r_pre->idMatches(id)) { request_is_preempting = true; }
	if (rip->r_pre_pre && rip->r_pre_pre->idMatches(id) ) { request_is_preempting = true; }


	resmgr->startd_stats.total_claim_requests += 1;

		/* 
		   Now that we've been contacted by the schedd, we can
		   cancel the match timer on either the current or the
		   preempting claim, depending on what state we're in.  We
		   want to do this right away so we don't abort this function
		   for some reason and leave that timer in place, since we'll
		   EXCEPT later on if it goes off and we're not in the matched
		   state anymore (and it's the current claim at that point).
		   -Derek Wright 3/11/99 
		*/
	claim->cancel_match_timer();

		// Get the classad of the request.
	if( !getClassAd(stream, *req_classad) ) {
		rip->dprintf( D_ALWAYS, "Can't receive classad from schedd\n" );
		goto abort;
	}

		// Try now to read the schedd addr and aline interval.
	if (!stream->code(client_addr) || !stream->code(interval)) {
		rip->dprintf( D_ALWAYS, "Can't receive schedd addr or alive interval\n" );
		goto abort;
	} else {
		rip->dprintf( D_FULLDEBUG, "Schedd addr = %s\n", client_addr.c_str() );
		rip->dprintf( D_FULLDEBUG, "Alive interval = %d\n", interval );

			// Now, store them into r_cur or r_pre, as appropiate
		claim->setaliveint( interval );
		claim->client()->c_addr = client_addr;
			// The schedd is asking us to preempt these claims to make
			// the pslot it is really claiming bigger.  New in 8.1.6
		int num_preempting = 0;
		if (stream->code(num_preempting) && num_preempting > 0) {
			rip->dprintf(D_FULLDEBUG, "Schedd sending %d preempting claims.\n", num_preempting);
			std::vector<Resource *> dslots(num_preempting);
			for (int i = 0; i < num_preempting; i++) {
				std::string claim_id;
				if (! stream->get_secret(claim_id)) {
					rip->dprintf( D_ALWAYS, "Can't receive preempting claim\n" );
					goto abort;
				}
				dslots[i] = resmgr->get_by_any_id( claim_id.c_str() );
				if( !dslots[i] ) {
					ClaimIdParser idp( claim_id.c_str() );
					dprintf( D_ALWAYS, 
							 "Error: can't find resource with ClaimId (%s)\n", idp.publicClaimId() );
					goto abort;
				}
				if ( !dslots[i]->retirementExpired() ) {
					dprintf( D_ALWAYS, "Error: slot %s still has retirement time, can't preempt immediately\n", dslots[i]->r_name );
					goto abort;
				}
					// An OCU claim is a guarantee to its owner; it is
					// only given up by draining or by its holder.
				if ( dslots[i]->r_cur && dslots[i]->r_cur->isOCU() ) {
					dprintf( D_ALWAYS, "Error: slot %s holds an OCU claim, which can't be preempted\n", dslots[i]->r_name );
					goto abort;
				}
			}
			Resource *parent = dslots[0]->get_parent();

			for ( int i = 0; i < num_preempting; i++ ) {
				// This is sloppy, but mostly works. We kill all of the
				// dslot claims, but move the machine resources back to
				// the pslot immediately instead of waiting for the normal
				// cleanup process to complete.
				// The kill_claim() call may result in the immediate
				// deletion of the dslot's Resource object (and returning
				// the machine resources for us). If that happens, then we
				// shouldn't do anything more.
				// TODO We really should follow the normal preemption
				//   process, giving the preempted starter and schedd a
				//   chance to kill the job in an orderly fashion.
				// TODO Should we call retire_claim() to go through
				//   vacating_act instead of straight to killing_act?
				std::string dslot_name = dslots[i]->r_name;
				// TODO This doesn't distinguish between rank and prio preemptions
				// TODO This doesn't update the preemption stats
				dslots[i]->kill_claim("Preempted for a Priority user", CONDOR_HOLD_CODE::StartdPreemptingClaimUserPrio, 0);
				if (resmgr->get_by_name(dslot_name.c_str()) == dslots[i]) {
					Resource * pslot = dslots[i]->get_parent();
					// if they were idle, kill_claim delete'd them
					//PRAGMA_REMIND("we have to unbind here, because we decrement r_attr, remember the GPUS we unbind so we can be sure to re-bind *those* for the new claim.")
					dslots[i]->r_attr->unbind_DevIds(resmgr->m_attr, dslots[i]->r_id, dslots[i]->r_sub_id, 0);
					*(pslot->r_attr) += *(dslots[i]->r_attr);
					// empty out the resource bag, so that we if the destruction decrements the 
					// parent resource bag again, it does nothing.
					*(dslots[i]->r_attr) -= *(dslots[i]->r_attr);
					if (pslot != parent) {
						// we *intend* to have all of these d-slots share a parent, but in case they don't
						// we need to make sure that the parent refreshes it's classad
						// TODO: should we call resmgr->compute_resource_conflicts(); here?
						resmgr->refresh_classad_resources(pslot);
					}
				}
				// TODO Do we need to call refresh_classad() on either slot?
			}
			if (parent) {
				// TODO: should we call resmgr->compute_resource_conflicts(); here?
				resmgr->refresh_classad_resources(parent);
			}
		}
	}

	if( !stream->end_of_message() ) {
		rip->dprintf( D_ALWAYS, "Can't receive eom from schedd\n" );
		goto abort;
	}

		// If we include a claim id in our response, should it be
		// encrypted? In the old protocol, it was sent in the clear.
	req_classad->LookupBool("_condor_SECURE_CLAIM_ID", secure_claim_id);

		// Should we send the claimed slot ad.
	req_classad->LookupBool("_condor_SEND_CLAIMED_AD", send_claimed_ad);

		// Should we send a pslot leftovers claim/ad when creating a
		// new dslot?
	req_classad->LookupBool("_condor_SEND_LEFTOVERS", send_leftovers);
	if (send_leftovers && ! rip->r_has_cp) {
		send_leftovers = param_boolean("CLAIM_PARTITIONABLE_LEFTOVERS",true);
	}

		// At this point, the schedd has registered this socket (stream)
		// and likely has gone off to service other requests.  Thus, 
		// we need change the timeout on the socket to the schedd to be
		// very patient.  By default, daemon core put a timeout of ~20
		// seconds on this socket.  This is not at all long enough.
		// since we should only hold this claim for match_timeout,
		// set the timeout to be 10 seconds less than that. -Todd
	if ( match_timeout > 10 ) {
		stream->timeout( match_timeout - 10 );
	}
		
	rip->dprintf( D_FULLDEBUG,
				  "Received ClaimId from schedd (%s)\n", idp.publicClaimId() );

	if (rip->is_partitionable_slot()) {
		num_dslots = 1;
		req_classad->LookupInteger("_condor_NUM_DYNAMIC_SLOTS", num_dslots);
		if (rip->r_has_cp) num_dslots = 1; // consumption policy doesn't currently allow for > 1
		if (enable_claimable_partitionable_slots) {
			req_classad->LookupBool("_condor_CLAIM_PARTITIONABLE_SLOT", claim_pslot);
			req_classad->LookupInteger("_condor_PARTITIONABLE_SLOT_CLAIM_TIME", pslot_claim_lease);
			req_classad->LookupBool("_condor_WANT_MATCHING", want_matching);
		}
	} else if (request_is_preempting) {
		num_dslots = 0;
	} else if (rip->is_dynamic_slot() && rip->is_split_claim_id(id)) {
		// this is a request to split a d-slot
		num_dslots = 1;
		req_classad->LookupInteger("_condor_NUM_DYNAMIC_SLOTS", num_dslots);
	}

	if (claim_pslot && rip->state() == claimed_state) {
		rip->dprintf(D_ALWAYS, "Refusing claim of pslot that's already claimed\n");
		reply(stream, NOT_OK);
		goto abort;
	}

	if (claim_pslot) {
		int max_pslot_claim_lease = param_integer("MAX_PARTITIONABLE_SLOT_CLAIM_TIME", 3600);
		if (pslot_claim_lease <= 0 || pslot_claim_lease > max_pslot_claim_lease) {
			pslot_claim_lease = max_pslot_claim_lease;
		}
	}

	if (claim_pslot && rip->r_has_cp) {
		// TODO refuse claim entirely, or accept claim of single dslot or
		//   sending to WorkingCM?
		rip->dprintf(D_FULLDEBUG, "Refusing claim of pslot with consumption policy\n");
		reply(stream, NOT_OK);
		goto abort;
	}

	// The client can claim at most one new dslot.
	// This will change in the future.
	if (num_dslots < 0 || (num_dslots > 1 && rip->r_has_cp)) {
		rip->dprintf(D_ALWAYS, "Refusing to claim %d dslots\n", num_dslots);
		reply(stream, NOT_OK);
		goto abort;
	}

	// For static slots we need a pre-check to see if the START expression is true for this job.
	// Otherwise we may end up detecting that it is not true after we have already claimed the slot
	// Which can result in the claim object and stream being deleted out from under us
	// by the code in ResState, (which we are all afraid to change - sigh).   see HTCONDOR-3013
	if (rip->is_static_slot() && !rip->willingToRun(req_classad)) {
		reply(stream, NOT_OK);
		goto abort;
	}

	// When a pslot is already claimed, only the schedd that claimed it
	// can do new dslot requests.
	req_classad->LookupString(ATTR_SCHEDD_NAME, schedd_name);
	if (rip->is_partitionable_slot() && rip->state() == claimed_state) {
		if (schedd_name != rip->r_cur->client()->c_scheddName)
		{
			rip->dprintf(D_ALWAYS, "Refusing request from schedd %s for claimed pslot (claimed by schedd %s)\n",
				schedd_name.c_str(), rip->r_cur->client()->c_scheddName.c_str());
			reply(stream, NOT_OK);
			goto abort;
		}
		pslot_already_claimed = true;
	}


	// If we are being claimed to go to work for another CM
	// check here.
	if (claim_pslot) {
		req_classad->LookupString("WorkingCM", workingCM);
	}

	restore_cp_override = false;
	if (num_dslots > 0 && rip->can_create_dslot()) {
		// The old claim-a-pslot-and-get-a-dslot operation moves the incoming request_claim to the d-slot
		// and makes a new claim on the p-slot.  We *don't* want to do that when actually claiming the pslot
		// or when the pslot is already claimed.
		// For the new split-a-dslot code we always want to take the first (and only) r_claims claim
		bool take_claim = rip->is_dynamic_slot() || (( ! claim_pslot) && ( ! pslot_already_claimed));
		new_dslots = create_dslots(rip, req_classad, num_dslots, take_claim);
		if (new_dslots.empty()) {
			reply(stream, NOT_OK);
			goto abort;
		}

		// we have to do the consumption policy stuff against the p-slot, not the new d-slot
		if (cp_supports_policy(*rip->r_classad)) {
			cp_override_requested(*req_classad, *rip->r_classad, consumption);
			restore_cp_override = true;
		}

		pslot = rip;
		// delete d-slots that aren't willing to run the requested job
		for (size_t ix = 0; ix < new_dslots.size(); ++ix) {
			Resource * dslot = new_dslots[ix];
			if ( ! dslot->willingToRun(req_classad)) {
				new_dslots[ix] = nullptr;
				dslot->dprintf(D_ALWAYS, "Request to create dslot resource refused.\n");
				dslot->r_no_collector_updates = true; // don't send invalidate to collector
				resmgr->removeResource(dslot);
				resmgr->startd_stats.total_new_dslot_unwilling += 1;
			}
		}
		// remove any dslots that were deleted above
		auto last = std::remove(new_dslots.begin(), new_dslots.end(), nullptr);
		if (last != new_dslots.end()) { new_dslots.erase(last, new_dslots.end()); }

		// if the resulting dslot array is empty, fail the request
		if (new_dslots.empty()) {
			reply(stream, NOT_OK);
			goto abort;
		}
	}


	if (restore_cp_override) { cp_restore_requested(*req_classad, consumption); }

		// Now, make sure it's got a high enough rank to preempt us.
	rank = rip->compute_rank(req_classad);
	rip->dprintf( D_FULLDEBUG, "Rank of this claim is: %f\n", rank );

	if ( ! new_dslots.empty()) {
		rip->dprintf( D_ALWAYS, "Request accepted.\n" );
		cmd = OK;
	} else if (rip->state() == claimed_state) {
			// We're currently claimed.  We might want to preempt the
			// current claim to make way for this new one...
			// ...unless it is an OCU claim.  That is a guarantee to the
			// OCU's owner, so neither user priority nor machine rank can
			// take it away; only draining or the claim's holder can.
		if( rip->r_cur && rip->r_cur->isOCU() ) {
			rip->dprintf( D_ALWAYS,
				"Refusing to preempt OCU claim %s.\n",
				rip->r_cur->publicClaimId() );
			reply(stream, NOT_OK);
			goto abort;
		}
		if( !rip->r_pre ) {
			rip->dprintf( D_ALWAYS, 
			   "In CLAIMED state without preempting claim object, aborting.\n" );
			reply(stream, NOT_OK);
			goto abort;
		}
		if( rip->r_pre_pre ) {
			if(!rip->r_pre_pre->idMatches(id)) {
				rip->dprintf( D_ALWAYS,
							  "ClaimId from schedd (%s) doesn't match (%s)\n",
							  idp.publicClaimId(), rip->r_pre_pre->publicClaimId() );
				reply(stream, NOT_OK);
				goto abort;
			}
			rip->dprintf(
					 D_ALWAYS,
					"Preempting preempting claim has correct ClaimId.\n");
			if( rank < rip->r_pre->rank() ) {
				rip->dprintf( D_ALWAYS, 
							  "Preempting claim doesn't have sufficient "
							  "rank to replace existing preempting claim; "
							  "refusing.\n" );
				reply(stream, NOT_OK);
				goto abort;
			}

			if( rank > rip->r_pre->rank() ) {
				rip->dprintf(D_ALWAYS,
							 "Replacing existing preempting claim with "
							 "new preempting claim based on machine rank.\n");
			}
			else {
				rip->dprintf(D_ALWAYS,
							 "Replacing existing preempting claim with "
							 "new preempting claim based on user priority.\n");
			}

			Claim *pre_pre = rip->r_pre_pre;
			rip->r_pre_pre = NULL;
			rip->removeClaim(rip->r_pre); // cancel existing preempting claim
			rip->r_pre = pre_pre;         // replace with new one
		}

		if( rip->r_pre->idMatches(id) ) {
			rip->dprintf( D_ALWAYS, 
						  "Preempting claim has correct ClaimId.\n" );
			
				// Check rank, decided to preempt, if needed, do so.
			if( rank < rip->r_cur->rank() ) {
				rip->dprintf( D_ALWAYS, 
				  "Preempting claim doesn't have sufficient rank, refusing.\n" );
				cmd = NOT_OK;
			} else {
				rip->dprintf( D_ALWAYS, 
				  "New claim has sufficient rank, preempting current claim.\n" );

					// We're going to preempt.  Save everything we
					// need to know into r_pre.
				rip->r_pre->setRequestStream( stream );
				rip->r_pre->setjobad( req_classad );
				rip->r_pre->loadAccountingInfo();
				rip->r_pre->setrank( rank );
				rip->r_pre->setoldrank( rip->r_cur->rank() );
				rip->r_pre->loadRequestInfo();

					// Create a new claim id for preempting this preempting
					// claim (in case of long retirement).
				rip->r_pre_pre = new Claim( rip );

					// Get rid of the current claim.
				if( rank > rip->r_cur->rank() ) {
					rip->dprintf( D_ALWAYS, 
					 "State change: preempting claim based on machine rank\n" );
					 resmgr->startd_stats.total_rank_preemptions += 1;
				} else {
					rip->dprintf( D_ALWAYS, 
					 "State change: preempting claim based on user priority\n" );
					 resmgr->startd_stats.total_user_prio_preemptions += 1;
				}
				resmgr->startd_stats.total_preemptions += 1;

				    // Force resource to take note of the preempting claim.
				    // This results in a reversible transition to the
				    // retiring activity.  If the preempting claim goes
				    // away before the current claim retires, the current
				    // claim can unretire and continue without any disturbance.
				rip->eval_state();

					// Tell daemon core not to do anything to the stream.
				return KEEP_STREAM;
			}					
		} else {
			rip->dprintf( D_ALWAYS,
					 "ClaimId from schedd (%s) doesn't match (%s)\n",
					 idp.publicClaimId(), rip->r_pre->publicClaimId() );
			cmd = NOT_OK;
		}
	} else {
			// We're not claimed
		if( rip->r_cur->idMatches(id) ) {
			rip->dprintf( D_ALWAYS, "Request accepted.\n" );
			cmd = OK;
		} else {
			rip->dprintf( D_ALWAYS,
					"ClaimId from schedd (%s) doesn't match (%s)\n",
					idp.publicClaimId(), rip->r_cur->publicClaimId() );
			cmd = NOT_OK;
		}		
	}	

	if( cmd != OK ) {
		reply(stream, NOT_OK);
		goto abort;
	}

	// Not gonna refuse, so populate EP claim event with information about the claimant
	if (ep_eventlog.isEnabled()) {
		req_classad->Assign(ATTR_REMOTE_HOST, schedd_name);
		std::string tmp;
		if (req_classad->LookupString(ATTR_USER, tmp)) { ep_event.Ad().Assign(ATTR_REMOTE_USER, tmp); }
		if (req_classad->LookupString(ATTR_PROJECT_NAME, tmp)) { ep_event.Ad().Assign(ATTR_REMOTE_PROJECT, tmp); }
		JOB_ID_KEY jid(-1,-1);
		req_classad->LookupInteger(ATTR_PROC_ID, jid.proc);
		if (req_classad->LookupInteger(ATTR_CLUSTER_ID, jid.cluster)) {
			jid.sprint(tmp);
			ep_event.Ad().Assign(ATTR_JOB_ID, tmp);
		}
		if (claim_pslot) { ep_event.Ad().Assign("PSlotClaim", true); }
	}

		// We decided to accept the request, save the schedd's
		// stream, the rank and the classad of this request.
	claim->setRequestStream( stream );
	claim->setjobad( req_classad ); req_classad = nullptr; // give request ad (aka jobad) to the claim
	claim->setrank( rank );
	claim->setoldrank( oldrank );

	claim->client()->c_scheddName = schedd_name;

	// Claimed for a temporary CM
	if (claim_pslot) {
		claim->c_working_cm = workingCM;
		claim->setLeaseEndtime(time(NULL) + pslot_claim_lease);
		claim->c_want_matching = want_matching;

		// accept_request_claim will change the slot attached to the first arg to claimed state, so we only need to
		// change the pslot state here if we aren't passing the pslot's claim as the first arg to that function.
		if (pslot != claim->rip()) {
			pslot->change_state(claimed_state);
		}
	}

#if HAVE_BACKFILL
	if( rip->state() == backfill_state ) {
			// we're currently in Backfill, so we can't just accept
			// the request immediately, we have to first kill our
			// backfill job on this resource.  so, we'll set the
			// destination state to claimed, and allow that to finish
			// the claiming protocol once the backfill is gone...
		rip->set_destination_state( claimed_state );
		return KEEP_STREAM;
	}
#endif /* HAVE_BACKFILL */

		// If we're still here, we're ready to accept the claim now.
		// Call this other function to actually reply to the schedd
		// and perform the last half of the protocol.  We use the same
		// function after the preemption has completed when the startd
		// is finally ready to reply to the and finish the claiming
		// process
	success = accept_request_claim( claim, secure_claim_id, send_claimed_ad, send_leftovers, &new_dslots );

	// WARNING! when the above fails, it might delete the claim object

	ep_event.Ad().Assign("Success", success);
	if (ep_eventlog.isEnabled()) {
		if (success) {
			std::string tmp;
			for (auto * rip : new_dslots) {
				if ( ! tmp.empty()) tmp += ", ";
				tmp += rip->r_id_str;
			}
			ep_event.Ad().Assign("NewSlots", tmp);
		} else {
			// failure at this point will be because we could not send the success reply
			ep_event.Ad().Assign("Error", EIO); // TODO: define error codes?
		}
	}
	ep_eventlog.flush();

		// We always need to return KEEP_STREAM so that daemon core
		// doesn't try to delete the stream we've already deleted.
	return KEEP_STREAM;

abort:
	delete req_classad;
	int return_code = abort_claim(pslot ? pslot : rip);
	if ( ! new_dslots.empty()) {
		for (Resource * dslot : new_dslots) { 
			if (dslot) dslot->change_state( delete_state );
		}
	}
	ep_event.Ad().Assign("Success", false);
	ep_event.Ad().Assign("Error", ENOENT); // TODO: define error codes?
	ep_eventlog.flush();
	return return_code;
}


// helper for accept_request_claim
static bool accept_request_claim_send_slot_ad(Claim* claim, Stream* stream)
{
	if ( ! claim || ! stream) return false;

	Resource * rip = claim->rip();
	rip->dprintf(D_FULLDEBUG, "Will send claimed slot ad\n");
	if (!stream->put(REQUEST_CLAIM_SLOT_AD) ||
		!stream->put_secret(claim->id()) ||
		!putClassAd(stream, *rip->r_classad) )
	{
		rip->dprintf(D_ERROR, "Can't send claimed slot to schedd.\n" );
		return false;
	}

	return true;
}

bool
accept_request_claim(
	Claim* claim,
	bool secure_claim_id /*=true*/,
	bool send_claimed_ad /*=false*/,
	bool send_leftovers /*=false*/,
	std::vector<Resource*> * dslots /*=nullptr*/)
{
	int cmd = OK;

	Stream* stream = claim->requestStream();
	Sock* sock = (Sock*)stream;

	// Figure out the hostname of our client.
	ASSERT(sock->peer_addr().is_valid());
	std::string hostname = get_full_hostname(sock->peer_addr());
	if(hostname.empty()) {
		claim->client()->c_host = sock->peer_addr().to_ip_string();
		claim->rip()->dprintf( D_FULLDEBUG,
			"Can't find hostname of client machine %s\n",
			claim->client()->c_host.c_str() );
	} else {
		claim->client()->c_host = hostname;
	}

	// Get the owner of this claim out of the request classad.
	std::string RemoteOwner;
	if (claim->ad()->LookupString(ATTR_USER, RemoteOwner) == 0) {
		claim->rip()->dprintf(D_ALWAYS,  "Can't evaluate attribute %s in request ad.\n", ATTR_USER);
		RemoteOwner.clear();
	}
	if ( ! RemoteOwner.empty()) {
		claim->client()->c_owner = RemoteOwner;
		// For now, we say the remote user is the same as the
		// remote owner.  In the future, we might decide to leave
		// RemoteUser undefined until the resource is busy...
		claim->client()->c_user = RemoteOwner;
		claim->rip()->dprintf(D_ALWAYS, "Remote owner is %s\n", RemoteOwner.c_str());
	} else {
		claim->rip()->dprintf(D_ALWAYS, "Remote owner is NULL\n");
		// TODO: What else should we do here???
	}
	//
	// Get the project of this claim out of the request classad.
	std::string RemoteProject;
	claim->ad()->LookupString(ATTR_PROJECT_NAME, RemoteProject);
	if ( ! RemoteProject.empty()) {
		claim->client()->c_project = RemoteProject;
	}

	// Also look for ATTR_ACCOUNTING_GROUP and stash that
	claim->ad()->LookupString(ATTR_ACCOUNTING_GROUP, claim->client()->c_acctgrp);
	claim->loadRequestInfo();

	// The passed in claim is the claim that was claimed by request.
	// This claim will be attached to the p-slot when we are claiming the p-slot
	// it will be attached to the first d-slot when we did not claim the p-slot
	// this second case was the usual one for creating a single d-slot for many years.

	claim->rip()->change_state( claimed_state );
	if (claim->rip()->state() != claimed_state) {
		// remove claim client attrs and request info from the slot ad
		claim->unpublish(claim->rip()->r_classad);
		goto abort;
	}
	claim->rip()->dprintf( D_ALWAYS, "State change: claiming protocol successful\n" );

	{
		bool ocu_holder = false;
		std::string ocu_name;
		claim->ad()->LookupBool(ATTR_OCU_HOLDER, ocu_holder);
		claim->setOCU(ocu_holder);
		claim->ad()->LookupString(ATTR_OCU_NAME, ocu_name);
		claim->setOCUName(ocu_name);

		// The schedd stamps a slot-bundle request ad with IsBundleRequest and
		// BundleId; remember them so the slot advertises that it is held for a
		// bundle.
		bool is_bundle = false;
		std::string bundle_id;
		claim->ad()->LookupBool(ATTR_IS_BUNDLE_REQUEST, is_bundle);
		claim->setBundle(is_bundle);
		claim->ad()->LookupString(ATTR_BUNDLE_ID, bundle_id);
		claim->setBundleId(bundle_id);
	}

	// if an array of d-slots were passed, we want to change them to claimed state also.
	// The claim passed above may or may not be attached to the first d-slot here
	// It will have a bunch of info from the request ad stuffed into it.  the claims
	// on the other d-slots need to get copies of that info.
	if (dslots) {
		for (Resource * rip : *dslots) {
			// if the parent of the d-slot has a working CM, the dslot claim should
			// report to the same working CM.
			if (rip->get_parent() && rip->get_parent()->r_cur) {
				rip->r_cur->c_working_cm = rip->get_parent()->r_cur->c_working_cm;
			}

			// for the usual case of making a single d-slot without claiming the p-slot
			// the passed in claim will the the claim on the first d-slot, so we don't
			// need to copy anything or change the state.
			if (claim->rip() == rip) continue;

			// when the pslot was claimed at the same time as dslots were created
			// we still need to copy info from the passed-in claim
			// into the other dslot claims and change the dslot state to claimed.
			rip->r_cur->copyClientInfo(*claim);
			rip->r_cur->loadRequestInfo();
			rip->change_state(claimed_state);
		}
	}

	/* 
		Reply of 0 (NOT_OK) means claim rejected.
		Reply of 1 (OK) means claim accepted.
		Reply of 3 (REQUEST_CLAIM_LEFTOVERS) means claim accepted by a
		  partitionable slot, and the "leftovers" slot ad and claim id
		  will be sent next.
		Reply of 4 (REQUEST_CLAIM_PAIR) is no longer used
		Reply of 5 (REQUEST_CLAIM_LEFTOVERS_2) is the same as 3, but
		  the claim id is encrypted.
		Reply of 6 (REQUEST_CLAIM_PAIR_2) is no longer used
		Reply of 7 (REQUEST_CLAIM_SLOT_AD) means claim accepted, the
		  claimed slot ad will be sent next, and either OK or p-slot
		  leftovers will be sent after that.
	*/
	stream->encode();
	if (send_claimed_ad) {
		// send the slot of the incoming claim first (if it is not a p-slot)
		// if the slot on the claim is a p-slot we always send it as "leftovers" below
		if ( ! claim->rip()->is_partitionable_slot() &&
			 ! accept_request_claim_send_slot_ad(claim, stream)) {
			goto abort;
		}
		if (dslots) {
			// send the remaining d-slots
			for (Resource * rip : *dslots) {
				if ( ! rip || claim->rip() == rip) continue; // we did this one already
				if ( ! accept_request_claim_send_slot_ad(rip->r_cur, stream)) {
					goto abort;
				}
			}
		}
	}

	// send the p-slot ad if that was requested
	cmd = OK;
	if (send_leftovers) {
		// schedd wants leftovers, send reply code 3 (or 5)
		cmd = secure_claim_id ? REQUEST_CLAIM_LEFTOVERS_2 : REQUEST_CLAIM_LEFTOVERS;
	}

	if( !stream->put( cmd ) ) {
		claim->rip()->dprintf( D_ALWAYS,
			"Failed to send cmd %d to schedd as claim request reply.\n", cmd );
		goto abort;
	}
	if ( cmd == REQUEST_CLAIM_LEFTOVERS || cmd == REQUEST_CLAIM_LEFTOVERS_2 )
	{
		// schedd just claimed a dynamic slot, and it wants
		// us to send back to the classad and the new claim id for
		// leftovers in the parent partitionable slot.
		dprintf(D_FULLDEBUG,"Will send partitionable slot leftovers to schedd\n");
		Resource * rip = claim->rip();
		const char * last_name = nullptr;
		if (rip->is_dynamic_slot()) {
			// we want to stuff the name of the d-slot that took the claim into the leftovers ad
			last_name = rip->r_name;
			rip = rip->get_parent();
		}
		ClassAd *pad = rip->r_classad;

		// publish and flatten the p-slot ad
		ClassAd ad;
		rip->publish_single_slot_ad(ad, 0, Resource::Purpose::for_req_claim);
		pad = &ad;
		if (last_name) { pad->Assign(ATTR_LAST_SLOT_NAME, last_name); }

		const char* claimId = (rip->r_cur && rip->r_cur->id()) ? rip->r_cur->id() : "";
		if ( !(secure_claim_id ? stream->put_secret(claimId) : stream->put(claimId)) ||
			!putClassAd(stream, *pad) )
		{
			rip->dprintf( D_ALWAYS, 
				"Can't send partitionable slot leftovers to schedd.\n" );
			goto abort;
		}
	}

	if( !stream->end_of_message() ) {
		claim->rip()->dprintf( D_ALWAYS, "Can't to send eom to schedd.\n" );
		goto abort;
	}

	claim->setRequestStream(nullptr);

	// SUCCESS !

	return true;

abort:

	stream->encode();
	stream->end_of_message();
	claim->setRequestStream( NULL );

	Resource * rip = claim->rip();
#if HAVE_BACKFILL
	if (rip->state() == backfill_state &&
		rip->destination_state() != owner_state)
	{
		/*
		If we're still in backfill when this happens, we can't
		go directly to owner state.  We've got to just set our
		destination and then wait for the starter to exit before
		we actually change states...
		*/
		rip->dprintf( D_ALWAYS, "Claiming protocol failed\n" );
		rip->set_destination_state( owner_state );
		return false;
	}
#endif /* HAVE_BACKFILL */

	rip->dprintf( D_ALWAYS, "State change: claiming protocol failed\n" );

	if (dslots) {
		for (Resource * dslot : *dslots) {
			if (dslot != rip) dslot->change_state(delete_state);
		}
	}
	rip->change_state( owner_state );
	return false;
}


int
activate_claim( Resource* rip, Stream* stream, ClassAd * req_classad, bool send_failure_ad )
{
	consumption_map_t consumption;
	bool has_cp = false;
	bool cp_sufficient = true;
	bool reqexp_state_change = false;
	bool mach_requirements = true;
	int job_univ = 0;
	double rank = 0;
	std::unique_ptr<Starter> tmp_starter(nullptr);
	// we are responsible for attaching the request classad to the starter object or deleting it
	// So we will stuff it into a unique_ptr to simplify the failure case
	std::unique_ptr<ClassAd> requestAd(req_classad);
	ClassAd *mach_classad = rip->r_classad;
	pid_t starter_pid = 0;

	// the caller should have already checked to to see if the rip is claimed
	// so we don't expect this to ever trigger.
	// TJ 2025 I'm leaving this in for clarity, not because it is needed.
	if( rip->state() != claimed_state ) {
		rip->dprintf( D_ALWAYS, "got ACTIVATE while not in claimed state, refusing.\n" );
		refuse(stream, send_failure_ad, CONDOR_HOLD_CODE::ActivationRefusedUnclaimed, "Not in claimed state");
		return FALSE;
	}

	Sock* sock = (Sock*)stream;
	std::string shadow_addr_buf = sock->peer_addr().to_ip_string();
	const char* shadow_addr = shadow_addr_buf.c_str();

	auto & ep_event = ep_eventlog.composeEvent(ULOG_EP_ACTIVATE_CLAIM, rip);

	rip->dprintf( D_ALWAYS, "Got activate_claim request from shadow (%s)\n", shadow_addr );
	resmgr->startd_stats.total_activation_requests += 1;

	// variables for refuse_and_abort
	CONDOR_HOLD_CODE refuse_code = CONDOR_HOLD_CODE::Unspecified;
	const char * refuse_reason = "";

		// Now, ask the ResMgr to recompute so we have totally
		// up-to-date values for everything in our classad.
	resmgr->compute_and_refresh(rip);

		// Possibly print out the ads we just got to the logs.
	if( IsDebugLevel( D_JOB ) ) {
		std::string adbuf;
		rip->dprintf( D_JOB, "REQ_CLASSAD:\n%s", formatAd(adbuf, *req_classad, "\t") );
	}

	if( req_classad->LookupInteger(ATTR_JOB_UNIVERSE, job_univ) != 1 ) {
		refuse_code = CONDOR_HOLD_CODE::ActivationRefusedNoMatch;
		refuse_reason = "No JobUniverse in Job ClassAd";
		goto refuse_and_abort;
	}

	if( IsDebugLevel( D_MACHINE ) ) {
		std::string adbuf;
		rip->dprintf( D_MACHINE, "MACHINE_CLASSAD:\n%s", formatAd(adbuf, *mach_classad, "\t") );
	}

	// populate the ep_event from the request ad
	if (req_classad && ep_eventlog.isEnabled()) {
		std::string tmp;
		if (req_classad->LookupString(ATTR_USER, tmp)) {
			ep_event.Ad().Assign(ATTR_REMOTE_USER, tmp);
			tmp.clear();
		}
		JOB_ID_KEY jid(-1,-1);
		req_classad->LookupInteger(ATTR_CLUSTER_ID, jid.cluster);
		req_classad->LookupInteger(ATTR_PROC_ID, jid.proc);
		jid.sprint(tmp);
		ep_event.Ad().Assign(ATTR_JOB_ID, tmp);
	}

	if (rip->r_attr && rip->r_attr->is_broken()) {
		refuse_code = CONDOR_HOLD_CODE::ActivationRefusedBroken;
		refuse_reason = rip->r_attr->broken_reason();
		goto refuse_and_abort;
	}

	// TODO: check claim worklife ?

		// See if machine and job meet each other's requirements, if
		// so start the job and tell shadow, otherwise refuse and
		// clean up.  
    has_cp = cp_supports_policy(*mach_classad, false);
    cp_sufficient = true;
    if (has_cp) {
        cp_override_requested(*req_classad, *mach_classad, consumption);
        cp_sufficient = cp_sufficient_assets(*mach_classad, consumption);
    }

	reqexp_state_change = rip->reqexp_restore();
	if( EvalBool( ATTR_REQUIREMENTS, mach_classad,
								req_classad, mach_requirements ) == 0 ) {
		mach_requirements = false;
	}
	if (!(cp_sufficient && mach_requirements)) {
		rip->dprintf( D_ALWAYS, "Machine Requirements check (%sstate %d:%s) failed!\n",
			reqexp_state_change ? "changed " : "", rip->get_reqexp_state(), rip->get_reqexp_state_string() );

		// print why the requirements were not satisfied.
		std::string anabuf;
		rip->analyze_match(anabuf, req_classad, true, false);
		dprintf(D_ALWAYS, "Slot Requirements not satisfied. Analysis:\n%s\n", anabuf.c_str());

		refuse_code = CONDOR_HOLD_CODE::ActivationRefusedNoMatch;
		refuse_reason = "Slot does not match job";
		// TODO: add slot is healthy check so we can report more specific refuse reason

		if (send_failure_ad) {
			ClassAd replyAd;
			std::replace(anabuf.begin(), anabuf.end(), '\n', (char)0x1e);
			replyAd.Assign("Analyze", anabuf);
			replyAd.Assign(ATTR_VACATE_REASON_CODE, refuse_code);
			replyAd.Assign(ATTR_VACATE_REASON, refuse_reason);
			refuse(stream, &replyAd);
		} else {
			reply(stream, NOT_OK);
		}
		goto abort; // alredy refused, so just abort
	}

	if( job_univ == CONDOR_UNIVERSE_VM ) {
		if( resmgr->m_vmuniverse_mgr.canCreateVM(req_classad) == false ) {
			// Not enough memory or reaches to max number of VMs
			refuse_reason = "Cannot execute a VM universe job due to insufficient resource";
			refuse_code = CONDOR_HOLD_CODE::ActivationRefusedNoMatch;
			goto refuse_and_abort;
		}
	}

	tmp_starter.reset(new Starter);

    if (has_cp) {
        cp_restore_requested(*req_classad, consumption);
    }

		// If we're here, we've decided to activate the claim.  Tell
		// the shadow we're ok.
	stream->encode();
	if( !stream->put( OK ) ) {
		rip->dprintf( D_ALWAYS, "Can't send OK to shadow.\n" );
		goto abort;
	}
	if( !stream->end_of_message() ) {
		rip->dprintf( D_ALWAYS, "Can't send eom to shadow.\n" );
		goto abort;
	}

	// For Execute side job transforms, we build an execution overlay ad
	// and if the transform succeeds, we merge the changes into the request ad
	{
		ClassAd * overlay_ad = rip->r_cur->execution_overlay();
		overlay_ad->Clear();
		overlay_ad->ChainToAd(req_classad);
		resmgr->m_execution_xfm.transform(overlay_ad, nullptr);
		overlay_ad->Unchain();
		if (overlay_ad->size() > 0) {
			if (IsDebugLevel(D_JOB)) {
				std::string adbuf;
				rip->dprintf(D_JOB, "EXECUTION_OVERLAY:\n%s", formatAd(adbuf, *overlay_ad, "\t"));
			}
			req_classad->Update(*overlay_ad);
		}
	}

		// update the current rank on this claim
	rank = rip->compute_rank( req_classad );
	rip->r_cur->setrank( rank );

		// Actually spawn the starter, this transfers ownership of the
		// Starter object and the request classad (i.e. the job ad)
		// so spawnStarter will delete them if it fails, and keep them it if succeeds.
		// spawnStarter also transfers the stream object to the new process
		// so we should not touch it after spawnStarter returns;
	starter_pid = rip->r_cur->spawnStarter(tmp_starter.release(), requestAd.release(), stream);
	if ( ! starter_pid) {
			// if Claim::spawnStarter fails, it calls resetClaim()
		refuse_reason = "Failed to spawn starter";
		goto abort;
	}
	stream = nullptr; // the Starter will now be using this
	// Once we call spawnStarter, we no longer own the request ad or the Starter object
	// the ownership of the ad was transferred to the claim object, so while requestAd
	// no longer holds a pointer, the claim should have the info in its ad.
	req_classad = rip->r_cur->ad();

	if( job_univ == CONDOR_UNIVERSE_VM ) {
		if( ! resmgr->AllocVM(starter_pid, *req_classad, rip)) {
			refuse_reason = "Failed to allocVM";
			goto abort;
		}
	}

		// Finally, update all these things into the resource classad.
	rip->r_cur->publish(rip->r_classad);

	rip->dprintf( D_ALWAYS, "State change: claim-activation protocol successful, Starter %d\n", starter_pid );
	rip->change_state( busy_act );

	ep_event.Ad().Assign("StarterPid", starter_pid);
	ep_event.Ad().Assign("Success", true);
	ep_eventlog.flush();
	return TRUE;

refuse_and_abort:
	if (refuse_reason) rip->dprintf(D_ALWAYS, "activate_claim refused: %s\n", refuse_reason);
	refuse(stream, send_failure_ad, refuse_code, refuse_reason);
abort:
	ep_event.Ad().Assign("Success", false);
	if (refuse_reason) { ep_event.Ad().Assign("Reason", refuse_reason); }
	ep_eventlog.flush();
	return FALSE;
}

// If the negotiator told us this match is for a slot bundle, remember it on
// the claim that the match is for, so that the slot advertises IsBundle and
// BundleId while it is Matched, before the claim is ever activated.  An older
// negotiator sends no metadata ad at all; leave whatever the claim already has
// alone in that case, since REQUEST_CLAIM will stamp it from the request ad.
static void
set_bundle_info( Claim* claim, const ClassAd & match_ad )
{
	bool is_bundle = false;
	if( ! match_ad.LookupBool(ATTR_IS_BUNDLE, is_bundle) ) {
		return;
	}
	std::string bundle_id;
	match_ad.LookupString(ATTR_BUNDLE_ID, bundle_id);
	claim->setBundle(is_bundle);
	claim->setBundleId(bundle_id);
	if( is_bundle ) {
		claim->rip()->dprintf( D_ALWAYS,
							   "MATCH_INFO: match is for slot bundle %s\n",
							   bundle_id.c_str() );
	}
}

int
match_info( Resource* rip, const char* id, const ClassAd & match_ad )
{
	int rval = FALSE;
	ClaimIdParser idp(id);

	rip->dprintf(D_ALWAYS, "match_info called\n");

	switch( rip->state() ) {
	case claimed_state:
		if( rip->r_cur->idMatches(id) ) {
				// The ClaimId we got matches the one for the
				// current claim, and we're already claimed.  There's
				// nothing to do here.  The negotiator notifies us and
				// the schedd at the same time, so the schedd's
				// REQUEST_CLAIM can beat this message here; it has
				// already stamped the bundle info from the request ad.
			bool is_bundle = false;
			if( match_ad.LookupBool(ATTR_IS_BUNDLE, is_bundle) && is_bundle ) {
				std::string bundle_id;
				match_ad.LookupString(ATTR_BUNDLE_ID, bundle_id);
				rip->dprintf( D_ALWAYS,
							  "MATCH_INFO: arrived after claim, match is for slot bundle %s\n",
							  bundle_id.c_str() );
			}
			rval = TRUE;
		} else if( rip->r_pre && rip->r_pre->idMatches(id) ) {
				// The ClaimId we got matches the preempting
				// ClaimId we've been advertising.  Advertise
				// ourself as unavailable for future claims, update
				// the CM, and set the timer for this match.
			set_bundle_info( rip->r_pre, match_ad );
			rip->reqexp_unavail();
			rip->update_needed(Resource::WhyFor::wf_preemptingClaim);
			rip->r_pre->start_match_timer();
			rval = TRUE;
		} else if( rip->r_pre_pre && rip->r_pre_pre->idMatches(id) ) {
				// The ClaimId we got matches the preempting preempting
				// ClaimId we've been advertising.  Advertise
				// ourself as unavailable for future claims, update
				// the CM, and set the timer for this match.
			set_bundle_info( rip->r_pre_pre, match_ad );
			rip->reqexp_unavail();
			rip->update_needed(Resource::WhyFor::wf_preemptingClaim);
			rip->r_pre_pre->start_match_timer();
			rval = TRUE;
		} else {
				// The ClaimId doesn't match any of our ClaimIds.
				// Should never get here, since we found the rip by
				// some id in the first place.
			EXCEPT( "Should never get here" );
		}
		break;

#if HAVE_BACKFILL
	case backfill_state:
#endif /* HAVE_BACKFILL */
	case unclaimed_state:
	case owner_state:
        if (rip->r_cur->idMatches(id)) {
			rip->dprintf( D_ALWAYS, "Received match %s\n", idp.publicClaimId() );

			set_bundle_info( rip->r_cur, match_ad );

			if( rip->destination_state() != no_state ) {
					// we've already got a destination state.
					// therefore, we don't want to act on this match
					// notification, we want to allow our destination
					// logic to run its course and just return.
				dprintf( D_ALWAYS, "Got match while destination state "
						 "set to %s, ignoring\n",
						 state_to_string(rip->destination_state()) );
				return TRUE;
			}

				// Start a timer to prevent staying in matched state
				// too long. 
			rip->r_cur->start_match_timer();

			rip->dprintf( D_ALWAYS, "State change: "
						  "match notification protocol successful\n" );

#if HAVE_BACKFILL
			if( rip->state() == backfill_state ) {
					// if we're currently in backfill, we can't go
					// immediately to matched, since we have to kill
					// our existing backfill client/starter, first.
				rip->set_destination_state( matched_state );
				return TRUE;
			}
#endif /* HAVE_BACKFILL */

				// Entering matched state sets our reqexp to unavail
				// and updates CM.
			rip->change_state( matched_state );
			rval = TRUE;
		} else {
			rip->dprintf( D_ALWAYS, 
						  "Invalid ClaimId from negotiator (%s)\n", id );
			rval = FALSE;
		}
		break;
	case drained_state:
		dprintf( D_ALWAYS, "Got match while in Drained state; ignoring.\n" );
		return TRUE;
		break;
	default:
		EXCEPT( "match_info() called with unexpected state (%s)", 
				state_to_string(rip->state()) );
		break;
	}
	return rval;
}


int
caRequestCODClaim( Stream *s, char* cmd_str, ClassAd* req_ad )
{
	const char* requirements_str = NULL;
	Resource* rip;
	Claim* claim;
	std::string err_msg;
	ExprTree *tree;
	ReliSock* rsock = (ReliSock*)s;
	int lease_duration = 0;
	const char* owner = rsock->getOwner();

	if( ! authorizedForCOD(owner) ) {
		err_msg = "User '";
		err_msg += owner;
		err_msg += "' is not authorized for using COD at this machine"; 
		return sendErrorReply( s, cmd_str, CA_NOT_AUTHORIZED,
							   err_msg.c_str() );
	}
	dprintf( D_COMMAND, 
			 "Serving request for a new COD claim by user '%s'\n", 
			 owner );

		// Make sure the ad's got a requirements expression at all.
	tree = req_ad->LookupExpr( ATTR_REQUIREMENTS );
	if( ! tree ) {
		dprintf( D_FULLDEBUG, 
				 "Request did not contain %s, assuming TRUE\n",
				 ATTR_REQUIREMENTS );
		requirements_str = "TRUE";
		req_ad->Assign( ATTR_REQUIREMENTS, true );
	} else {
		requirements_str = ExprTreeToString( tree );
	}

		// Find the right resource for this claim
	rip = resmgr->findRipForNewCOD( req_ad );

	if( ! rip ) {
		err_msg = "Can't find Resource matching ";
		err_msg += ATTR_REQUIREMENTS;
		err_msg += " (";
		err_msg += requirements_str;
		err_msg += ')';
		return sendErrorReply( s, cmd_str, CA_FAILURE, err_msg.c_str() );
	}

	if( !req_ad->LookupInteger(ATTR_JOB_LEASE_DURATION, lease_duration) ) {
		lease_duration = -1;
	}
		// try to create the new claim
	claim = rip->newCODClaim( lease_duration );
	if( ! claim ) {
		return sendErrorReply( s, cmd_str, CA_FAILURE, 
							   "Can't create new COD claim" );
	}

		// Stash some info about who made this request in the Claim  
	claim->client()->c_user = owner;
	claim->client()->c_owner = owner;
	claim->client()->c_host = rsock->peer_ip_str();

		// now, we just fill in the reply ad appropriately.  publish
		// a complete resource ad (like what we'd send to the
		// collector), and include the ClaimID  
	ClassAd reply;
	rip->publish_single_slot_ad(reply, time(NULL), Resource::Purpose::for_cod);

	reply.Assign( ATTR_CLAIM_ID, claim->id() );
	
	reply.Assign( ATTR_RESULT, getCAResultString( CA_SUCCESS ) );

	int rval = sendCAReply( s, cmd_str, &reply );
	if( ! rval ) {
		dprintf( D_ALWAYS, 
				 "Failed to reply to request, removing new claim\n" );
		rip->r_cod_mgr->removeClaim( claim );
			// removeClaim() deletes the object, so don't have a
			// dangling pointer...
		claim = NULL;
	}
	return rval;
}


int
caRequestClaim( Stream *s, char* cmd_str, ClassAd* req_ad )
{
	ClaimType claim_type;
	std::string ct_str;
	std::string err_msg; 

		// Now, depending on what kind of claim they're asking for, do
		// the right thing
	if( ! req_ad->LookupString(ATTR_CLAIM_TYPE, ct_str) ) {
		err_msg = "No ";
		err_msg += ATTR_CLAIM_TYPE;
		err_msg += " in ClassAd";
		return sendErrorReply( s, cmd_str, CA_INVALID_REQUEST, 
							   err_msg.c_str() );
	}
	claim_type = getClaimTypeNum( ct_str.c_str() );
	switch( claim_type ) {
	case CLAIM_COD:
		return caRequestCODClaim( s, cmd_str, req_ad );
		break;
	case CLAIM_OPPORTUNISTIC:
		err_msg = ATTR_CLAIM_TYPE;
		err_msg += " (";
		err_msg += ct_str;
		err_msg += ") not supported by this startd";
		return sendErrorReply( s, cmd_str, CA_INVALID_REQUEST,
							   err_msg.c_str() );
		break;
	default:
		err_msg = "Unrecognized ";
		err_msg += ATTR_CLAIM_TYPE;
		err_msg += " (";
		err_msg += ct_str;
		err_msg += ") in request ClassAd";
		return sendErrorReply( s, cmd_str, CA_INVALID_REQUEST,
							   err_msg.c_str() );
		break;
	}
	return FALSE;
}


int
caLocateStarter( Stream *s, char* cmd_str, ClassAd* req_ad )
{
	std::string global_job_id;
	std::string claimid;
	std::string schedd_addr;
	Claim* claim = NULL;
	int rval = TRUE;
	ClassAd reply;

	req_ad->LookupString(ATTR_CLAIM_ID, claimid);
	req_ad->LookupString(ATTR_GLOBAL_JOB_ID, global_job_id);
	req_ad->LookupString(ATTR_SCHEDD_IP_ADDR, schedd_addr);
	claim = resmgr->getClaimByGlobalJobIdAndId(global_job_id.c_str(), claimid.c_str());

	if( ! claim ) {
		std::string err_msg = ATTR_CLAIM_ID;
		err_msg += " (";
		err_msg += claimid;
		err_msg += ") and ";
		err_msg += ATTR_GLOBAL_JOB_ID;
		err_msg += " ( ";
		err_msg += global_job_id;
		err_msg += " ) not found";
		sendErrorReply( s, cmd_str, CA_FAILURE, err_msg.c_str() );
		rval = FALSE;
		goto cleanup;
	}

		// if startd is sending keepalives to the schedd,
		// then we _must_ be passed the address of the schedd
		// since it likely changed.
	if ( schedd_addr.empty() )
	{
		std::string err_msg;
		formatstr(err_msg, "Required %s, not found in request",
						ATTR_SCHEDD_IP_ADDR);
		sendErrorReply( s, cmd_str, CA_FAILURE, err_msg.c_str() );
		rval = FALSE;
		goto cleanup;
	}

	claim->publish(&reply);
	if( ! claim->publishStarterAd(&reply) ) {
		std::string err_msg = "No starter found for ";
		err_msg += ATTR_GLOBAL_JOB_ID;
		err_msg += " (";
		err_msg += global_job_id;
		err_msg += ")";
		sendErrorReply( s, cmd_str, CA_FAILURE, err_msg.c_str() );
		rval = FALSE;
		goto cleanup;
	}
	
		// if we are passed an updated schedd addr, stash it
	if ( ! schedd_addr.empty() ) {
		Client *client = claim->client();
		if ( client ) {
			client->c_addr = schedd_addr;
		}
	}

		// if we're still here, everything worked, so we can reply
		// with success...
	reply.Assign( ATTR_RESULT, getCAResultString( CA_SUCCESS ) );

	rval = sendCAReply( s, cmd_str, &reply );
	if( ! rval ) {
		dprintf( D_ALWAYS, "Failed to reply to request\n" );
	}

cleanup:

	return rval;
}


int
caUpdateMachineAd( Stream * s, char * c, ClassAd * ad ) {
	//
	// Update the machine ad (for the lifetime of this startd).
	//
	resmgr->updateExtrasClassAd( ad );

	// Force an update to the collector right away.
	resmgr->update_all();

	if( false ) {
		std::string errorMessage = "Unable to update machine ad.";
		sendErrorReply( s, c, CA_FAILURE, errorMessage.c_str() );
		return FALSE;
	}

	ClassAd reply;
	reply.Assign( ATTR_RESULT, getCAResultString( CA_SUCCESS ) );
	if( ! sendCAReply( s, c, & reply ) ) {
		dprintf( D_ERROR, "Failed to send update machine ad reply.\n" );
		return FALSE;
	}

	return TRUE;
}


int
command_classad_handler(int dc_cmd, Stream* s )
{
	int rval=0;
	ClassAd ad;
	ReliSock* rsock = (ReliSock*)s;
	int cmd = 0;
	char* cmd_str = NULL;

	if( dc_cmd == CA_AUTH_CMD ) {
		cmd = getCmdFromReliSock( rsock, &ad, true );
	} else {
		cmd = getCmdFromReliSock( rsock, &ad, false );
	}

		// since we really care about the command string for a lot of
		// things, let's just grab it out of the classad once right
		// here.
	if( ! ad.LookupString(ATTR_COMMAND, &cmd_str) ) {
		cmd_str = strdup( "UNKNOWN" );
	}

	switch( cmd ) {
	case CA_UPDATE_MACHINE_AD:
		rval = caUpdateMachineAd( s, cmd_str, & ad );
		free( cmd_str );
		return rval;
		break;

	case CA_LOCATE_STARTER:
			// special case, since it's not really about claims at
			// all, but instead are worrying about trying to find a
			// starter given a global job id.  this is used for
			// shadow/starter reconnect mode, so the shadow can find
			// the right ip/port to reconnect to (since it already has
			// our address in the job classad).
		rval = caLocateStarter( s, cmd_str, &ad );
		free( cmd_str );
		return rval;
		break;

	case CA_REQUEST_CLAIM:
			// this one's a special case, since we're creating a new
			// claim... 
		rval = caRequestClaim( s, cmd_str, &ad );
		free( cmd_str );
		return rval;
		break;

	default:
			// for all the rest, we need to read the ClaimId out of
			// the ad, find the right claim, and call the appropriate
			// method on it.  nothing more to do here...
		break;
	}

	char* claim_id = NULL;
	Claim* claim = NULL;

	if( ! ad.LookupString(ATTR_CLAIM_ID, &claim_id) ) {
		dprintf( D_ALWAYS, "Failed to read %s from ClassAd "
				 "for cmd %s, aborting\n", ATTR_CLAIM_ID, cmd_str );
		free( cmd_str );
		return FALSE;
	}
	claim = resmgr->getClaimById( claim_id );
	if( ! claim ) {
		std::string err_msg = "ClaimID (";
		err_msg += claim_id;
		err_msg += ") not found";
		sendErrorReply( s, cmd_str, CA_FAILURE, err_msg.c_str() );
		free( claim_id );
		free( cmd_str );
		return FALSE;
	}

		// make sure the user attempting this action (whatever it
		// might be) is the same as the owner of the claim
	const char* owner = rsock->getOwner();
	if( ! claim->ownerMatches(owner) ) {
		std::string err_msg = "User '";
		err_msg += owner;
		err_msg += "' does not match the owner of this claim";
		sendErrorReply( s, cmd_str, CA_NOT_AUTHORIZED, err_msg.c_str() ); 
		free( claim_id );
		free( cmd_str );
		return FALSE;
	}
	dprintf( D_COMMAND, "Serving request for %s by user '%s'\n", 
			 cmd_str, owner );

	char* tmp = NULL;
	ad.LookupString( ATTR_OWNER, &tmp );
	if( tmp ) {
		if( strcmp(tmp, owner) ) {
				// they're different!
			std::string err_msg = ATTR_OWNER;
			err_msg += " specified in ClassAd as '";
			err_msg += tmp;
			err_msg += "' yet request sent by user '";
			err_msg += owner;
			err_msg += "', possible security attack, request refused!";
			sendErrorReply( s, cmd_str, CA_FAILURE, err_msg.c_str() );
			free( claim_id );
			free( cmd_str );
			free( tmp );
			return FALSE;
		} 
		free( tmp );
	} else {
			// ATTR_OWNER not defined, set it ourselves...
		ad.Assign( ATTR_OWNER, owner );
	}
 

		// now, find the CODMgr managing this Claim, and call the
		// appropriate method for the given command
	CODMgr* cod_mgr = claim->getCODMgr();
	if( ! cod_mgr ) {
		EXCEPT( "Resource does not have a CODMgr!" );
	}

	switch( cmd ) {
	case CA_RELEASE_CLAIM:
		rval = cod_mgr->release( s, &ad, claim );
		break;
	case CA_ACTIVATE_CLAIM:
		rval = cod_mgr->activate( s, &ad, claim );
		break;
	case CA_DEACTIVATE_CLAIM:
		rval = cod_mgr->deactivate( s, &ad, claim );
		break;
	case CA_SUSPEND_CLAIM:
		rval = cod_mgr->suspend( s, &ad, claim );
		break;
	case CA_RESUME_CLAIM:
		rval = cod_mgr->resume( s, &ad, claim );
		break;
	case CA_REQUEST_CLAIM:
		EXCEPT( "Already handled CA_REQUEST_CLAIM, shouldn't be here" );
		break;
	case CA_RENEW_LEASE_FOR_CLAIM:
		rval = cod_mgr->renew( s, &ad, claim );
		break;
	default:
		unknownCmd( s, cmd_str );
		free( claim_id );
		free( cmd_str );
		return FALSE;
	}
	free( claim_id );
	free( cmd_str );
	return rval;
}

int
command_drain_jobs(int /*dc_cmd*/, Stream* s )
{
	ClassAd ad;

	s->decode();
	if( !getClassAd(s, ad) ) {
		dprintf(D_ALWAYS,"command_drain_jobs: failed to read classad from %s\n",s->peer_description());
		return FALSE;
	}
	if( !s->end_of_message() ) {
		dprintf(D_ALWAYS,"command_drain_jobs: failed to read end of message from %s\n",s->peer_description());
		return FALSE;
	}

	dprintf(D_ALWAYS,"Processing drain request from %s\n",s->peer_description());
	dPrintAd(D_ALWAYS, ad);

	int how_fast = DRAIN_GRACEFUL;
	ad.LookupInteger(ATTR_HOW_FAST,how_fast);

	int on_completion = DRAIN_NOTHING_ON_COMPLETION;
	ad.LookupInteger(ATTR_RESUME_ON_COMPLETION,on_completion);

	time_t deadline = 0;
	ad.LookupInteger("Deadline", deadline);

	// get the drain reason out of the command. if no reason supplied, 
	// assume that the command is coming from the Defrag daemon unless the peer version is 8.9.12 or later
	// an 8.9.12 defrag will never send an empty reason, so the caller must be a tool
	std::string reason;
	if ( ! ad.LookupString(ATTR_DRAIN_REASON, reason)) {
		reason = "Defrag";
		if (s->get_peer_version() && s->get_peer_version()->built_since_version(8,9,12)) {
			reason = "by command";
		}
	}

	ExprTree *check_expr = ad.LookupExpr( ATTR_CHECK_EXPR );
	ExprTree *start_expr = ad.LookupExpr( ATTR_START_EXPR );

	std::string new_request_id;
	std::string error_msg;
	int error_code = 0;
	bool ok = resmgr->startDraining(how_fast,deadline,reason,on_completion,check_expr,start_expr,new_request_id,error_msg,error_code);
	if( !ok ) {
		dprintf(D_ALWAYS,"Failed to start draining, error code %d: %s\n",error_code,error_msg.c_str());
	}

	ClassAd response_ad;
	response_ad.Assign(ATTR_RESULT,ok);
	if( !ok ) {
		response_ad.Assign(ATTR_ERROR_STRING,error_msg);
		response_ad.Assign(ATTR_ERROR_CODE,error_code);
	} else if ( ! new_request_id.empty()) {
		response_ad.Assign(ATTR_REQUEST_ID, new_request_id);
	}
	s->encode();
	if( !putClassAd(s, response_ad) || !s->end_of_message() ) {
		dprintf(D_ALWAYS,"command_drain_jobs: failed to send response to %s\n",s->peer_description());
		return FALSE;
	}

	return TRUE;
}

int
command_cancel_drain_jobs(int /*dc_cmd*/, Stream* s )
{
	ClassAd ad;

	s->decode();
	if( !getClassAd(s, ad) ) {
		dprintf(D_ALWAYS,"command_cancel_drain_jobs: failed to read classad from %s\n",s->peer_description());
		return FALSE;
	}
	if( !s->end_of_message() ) {
		dprintf(D_ALWAYS,"command_cancel_drain_jobs: failed to read end of message from %s\n",s->peer_description());
		return FALSE;
	}

	dprintf(D_ALWAYS,"Processing cancel drain request from %s\n",s->peer_description());
	dPrintAd(D_ALWAYS, ad);

	std::string request_id;
	ad.LookupString(ATTR_REQUEST_ID,request_id);
	bool reconfig = false; // set to true to reconfig after cancelling the drain

	std::string error_msg;
	int error_code = 0;
	bool ok = resmgr->cancelDraining(request_id,reconfig,error_msg,error_code);
	if( !ok ) {
		dprintf(D_ALWAYS,"Failed to cancel draining, error code %d: %s\n",error_code,error_msg.c_str());
	}

	ClassAd response_ad;
	response_ad.Assign(ATTR_RESULT,ok);
	if( !ok ) {
		response_ad.Assign(ATTR_ERROR_STRING,error_msg);
		response_ad.Assign(ATTR_ERROR_CODE,error_code);
	}
	s->encode();
	if( !putClassAd(s, response_ad) || !s->end_of_message() ) {
		dprintf(D_ALWAYS,"command_cancel_drain_jobs: failed to send response to %s\n",s->peer_description());
		return FALSE;
	}

	return TRUE;
}

int
command_rehome(int /*dc_cmd*/, Stream* s)
{
	ClassAd ad;

	s->decode();
	if( !getClassAd(s, ad) ) {
		dprintf(D_ALWAYS, "command_rehome: failed to read classad from %s\n", s->peer_description());
		return FALSE;
	}
	if( !s->end_of_message() ) {
		dprintf(D_ALWAYS, "command_rehome: failed to read end of message from %s\n", s->peer_description());
		return FALSE;
	}

	dprintf(D_ALWAYS, "Processing rehome request from %s\n", s->peer_description());
	dPrintAd(D_ALWAYS, ad);

	// Extract parameters from the request ad
	[[maybe_unused]] int timeout = 0;
	ad.LookupInteger("RehomeTimeout", timeout);
	// TODO: use timeout to set a deadline for the rehome operation

	bool cancel = false;
	ad.LookupBool("Cancel", cancel);

	bool reboot = false;
	ad.LookupBool("Reboot", reboot);

	std::string schedd_name;
	std::string schedd_pool;
	if( !ad.LookupString("ScheddName", schedd_name) || schedd_name.empty() ) {
		dprintf(D_ALWAYS, "command_rehome: ScheddName not specified in request from %s\n", s->peer_description());
		ClassAd response_ad;
		response_ad.Assign(ATTR_RESULT, false);
		response_ad.Assign(ATTR_ERROR_STRING, "ScheddName not specified");
		s->encode();
		putClassAd(s, response_ad);
		s->end_of_message();
		return FALSE;
	}
	
	// ScheddPool is optional - if not specified, COLLECTOR_HOST will be used
	ad.LookupString("ScheddPool", schedd_pool);

	// These values are written into a persistent config file, so a newline
	// would let the peer set knobs it is not allowed to set.
	if( schedd_name.find_first_of("\r\n") != std::string::npos ||
		schedd_pool.find_first_of("\r\n") != std::string::npos ) {
		dprintf(D_ALWAYS, "command_rehome: rejecting request from %s: value contains a newline\n",
				s->peer_description());
		ClassAd response_ad;
		response_ad.Assign(ATTR_RESULT, false);
		response_ad.Assign(ATTR_ERROR_STRING, "ScheddName and ScheddPool may not contain newlines");
		s->encode();
		putClassAd(s, response_ad);
		s->end_of_message();
		return FALSE;
	}

	if( cancel ) {
		// Cancel rehome: unset STARTD_DIRECT_ATTACH_SCHEDD_NAME without evicting jobs
		int rc = set_persistent_config(strdup("rehome"), strdup(""));
		if( rc < 0 ) {
			dprintf(D_ALWAYS, "command_rehome: failed to unset persistent config STARTD_DIRECT_ATTACH_SCHEDD_NAME\n");
			ClassAd response_ad;
			response_ad.Assign(ATTR_RESULT, false);
			response_ad.Assign(ATTR_ERROR_STRING, "Failed to unset persistent config");
			s->encode();
			putClassAd(s, response_ad);
			s->end_of_message();
			return FALSE;
		}

		dprintf(D_ALWAYS, "command_rehome: cancelled rehome, unset STARTD_DIRECT_ATTACH_SCHEDD_NAME\n");

		ClassAd response_ad;
		response_ad.Assign(ATTR_RESULT, true);

		s->encode();
		if( !putClassAd(s, response_ad) || !s->end_of_message() ) {
			dprintf(D_ALWAYS, "command_rehome: failed to send response to %s\n", s->peer_description());
			return FALSE;
		}

		return TRUE;
	}

	// Check if already attached to the requested schedd
	auto_free_ptr current_schedd(param("STARTD_DIRECT_ATTACH_SCHEDD_NAME"));
	if( current_schedd && schedd_name == current_schedd.ptr() ) {
		dprintf(D_ALWAYS, "command_rehome: already attached to schedd %s\n", schedd_name.c_str());
		ClassAd response_ad;
		response_ad.Assign(ATTR_RESULT, false);
		response_ad.Assign(ATTR_ERROR_STRING, "Already attached to this schedd");
		s->encode();
		putClassAd(s, response_ad);
		s->end_of_message();
		return FALSE;
	}

	// If the caller asked us to reboot the host after rehoming, the
	// STARTD_REHOME_ALLOW_REBOOT guard expression must permit it.  Check
	// before evicting anything so a denied reboot doesn't disrupt jobs.
	if( reboot && !resmgr->rehomeRebootAllowed() ) {
		dprintf(D_ALWAYS, "command_rehome: reboot requested but STARTD_REHOME_ALLOW_REBOOT does not permit it\n");
		ClassAd response_ad;
		response_ad.Assign(ATTR_RESULT, false);
		response_ad.Assign(ATTR_ERROR_STRING, "Reboot on rehome not permitted by STARTD_REHOME_ALLOW_REBOOT");
		s->encode();
		putClassAd(s, response_ad);
		s->end_of_message();
		return FALSE;
	}

	// Persist STARTD_DIRECT_ATTACH_SCHEDD_NAME and STARTD_DIRECT_ATTACH_SCHEDD_POOL so they survive restarts
	std::string config_value;
	formatstr(config_value, "STARTD_DIRECT_ATTACH_SCHEDD_NAME = %s\n", schedd_name.c_str());
	if( !schedd_pool.empty() ) {
		formatstr_cat(config_value, "STARTD_DIRECT_ATTACH_SCHEDD_POOL = %s\n", schedd_pool.c_str());
	}
	int rc = set_persistent_config(strdup("rehome"), strdup(config_value.c_str()));
	if( rc < 0 ) {
		dprintf(D_ALWAYS, "command_rehome: failed to set persistent config STARTD_DIRECT_ATTACH_SCHEDD_NAME = %s\n", schedd_name.c_str());
		ClassAd response_ad;
		response_ad.Assign(ATTR_RESULT, false);
		response_ad.Assign(ATTR_ERROR_STRING, "Failed to set persistent config");
		s->encode();
		putClassAd(s, response_ad);
		s->end_of_message();
		return FALSE;
	}

	dprintf(D_ALWAYS, "command_rehome: set STARTD_DIRECT_ATTACH_SCHEDD_NAME = %s", schedd_name.c_str());
	if( !schedd_pool.empty() ) {
		dprintf(D_ALWAYS | D_NOHEADER, ", STARTD_DIRECT_ATTACH_SCHEDD_POOL = %s", schedd_pool.c_str());
	}
	dprintf(D_ALWAYS | D_NOHEADER, "\n");

	// Fast-kill all running starters
	resmgr->killAllClaims("rehome", CONDOR_HOLD_CODE::StartdRehoming, 0);

	// If requested (and permitted above), reboot the host once all claims
	// have been evicted.  The persistent config written above is already on
	// disk, so the startd will direct-attach to the schedd after the reboot.
	if( reboot ) {
		std::string reboot_command;
		if( !param(reboot_command, "STARTD_REBOOT_COMMAND") || reboot_command.empty() ) {
			reboot_command = "/sbin/reboot";
		}
		resmgr->rebootAfterRehome(reboot_command);
	}

	// TODO: use timeout parameter
	// TODO: report back to schedd when all starters have exited
	// TODO: determine end state after rehome completes

	ClassAd response_ad;
	response_ad.Assign(ATTR_RESULT, true);

	s->encode();
	if( !putClassAd(s, response_ad) || !s->end_of_message() ) {
		dprintf(D_ALWAYS, "command_rehome: failed to send response to %s\n", s->peer_description());
		return FALSE;
	}

	return TRUE;
}

// Path to the file where the startd stores the capability token granted by
// its controller (the AP allowed to evict any claim here).  Lives in SPOOL
// and is written mode 0600, since it is a security-sensitive secret.
static std::string
controller_token_path()
{
	std::string path;
	if( !param(path, "SPOOL") ) {
		return "";
	}
	path += DIR_DELIM_CHAR;
	path += "startd_controller.token";
	return path;
}

// Persist the controller token to disk (mode 0600).  Returns true on success.
static bool
store_controller_token(const std::string &token)
{
	std::string path = controller_token_path();
	if( path.empty() ) {
		dprintf(D_ALWAYS, "store_controller_token: SPOOL not configured\n");
		return false;
	}
	FILE *fp = safe_fcreate_replace_if_exists(path.c_str(), "w", 0600);
	if( !fp ) {
		dprintf(D_ERROR, "store_controller_token: failed to open %s: %s\n",
				path.c_str(), strerror(errno));
		return false;
	}
	bool ok = token.empty() ||
		(fwrite(token.data(), 1, token.size(), fp) == token.size());
	fclose(fp);
	if( !ok ) {
		dprintf(D_ERROR, "store_controller_token: failed to write %s\n", path.c_str());
	}
	return ok;
}

// Remove the persisted controller token, if any.
static void
remove_controller_token()
{
	std::string path = controller_token_path();
	if( !path.empty() ) {
		unlink(path.c_str());
	}
}

// Helper to send a {Result, ErrorString} response ad and return rc.
static int
send_controller_response(Stream* s, bool result, const char* err_msg = nullptr)
{
	ClassAd response_ad;
	response_ad.Assign(ATTR_RESULT, result);
	if( err_msg ) {
		response_ad.Assign(ATTR_ERROR_STRING, err_msg);
	}
	s->encode();
	if( !putClassAd(s, response_ad) || !s->end_of_message() ) {
		dprintf(D_ALWAYS, "command_*_controller: failed to send response to %s\n", s->peer_description());
		return FALSE;
	}
	return result ? TRUE : FALSE;
}

int
command_set_controller(int /*dc_cmd*/, Stream* s)
{
	ClassAd ad;

	s->decode();
	if( !getClassAd(s, ad) || !s->end_of_message() ) {
		dprintf(D_ALWAYS, "command_set_controller: failed to read request from %s\n", s->peer_description());
		return FALSE;
	}

	dprintf(D_ALWAYS, "Processing set controller request from %s\n", s->peer_description());

	std::string controller_name;
	if( !ad.LookupString("ControllerName", controller_name) || controller_name.empty() ) {
		dprintf(D_ALWAYS, "command_set_controller: ControllerName not specified in request from %s\n", s->peer_description());
		return send_controller_response(s, false, "ControllerName not specified");
	}

	std::string token;
	if( !ad.LookupString("ControllerToken", token) || token.empty() ) {
		dprintf(D_ALWAYS, "command_set_controller: ControllerToken not specified in request from %s\n", s->peer_description());
		return send_controller_response(s, false, "ControllerToken not specified");
	}

	std::string controller_pool;
	ad.LookupString("ControllerPool", controller_pool);

	// The authenticated security identity the controller will present when it
	// later connects to evict claims.  Recorded now ("bind at set time") and
	// used to grant that identity authorization.  Falls back to the controller
	// name if the caller did not supply a distinct identity.
	std::string controller_identity;
	ad.LookupString("ControllerIdentity", controller_identity);
	if( controller_identity.empty() ) {
		controller_identity = controller_name;
	}

	// These values are written into a persistent config file, so a newline
	// would let the peer set knobs it is not allowed to set.
	for( const std::string * value : { &controller_name, &controller_identity, &controller_pool } ) {
		if( value->find_first_of("\r\n") != std::string::npos ) {
			dprintf(D_ALWAYS, "command_set_controller: rejecting request from %s: value contains a newline\n",
					s->peer_description());
			return send_controller_response(s, false, "Controller values may not contain newlines");
		}
	}

	// A startd may have at most one controller.  If one is already set,
	// reject the request; the existing controller must be cleared first.
	std::string current_controller;
	param(current_controller, "STARTD_CONTROLLER_NAME");
	if( !current_controller.empty() ) {
		dprintf(D_ALWAYS, "command_set_controller: already controlled by %s, rejecting request to set %s\n",
				current_controller.c_str(), controller_name.c_str());
		std::string err;
		formatstr(err, "Already controlled by %s", current_controller.c_str());
		return send_controller_response(s, false, err.c_str());
	}

	// Persist the token before recording the controller name, so we never
	// advertise a controller whose token we failed to save.
	if( !store_controller_token(token) ) {
		return send_controller_response(s, false, "Failed to store controller token");
	}

	// Persist the controller name (and optional pool) so it survives a
	// restart, and inject it into the running config so it takes effect now.
	std::string config_value;
	formatstr(config_value, "STARTD_CONTROLLER_NAME = %s\n", controller_name.c_str());
	formatstr_cat(config_value, "STARTD_CONTROLLER_IDENTITY = %s\n", controller_identity.c_str());
	if( !controller_pool.empty() ) {
		formatstr_cat(config_value, "STARTD_CONTROLLER_POOL = %s\n", controller_pool.c_str());
	}
	int rc = set_persistent_config(strdup("controller"), strdup(config_value.c_str()));
	if( rc < 0 ) {
		dprintf(D_ALWAYS, "command_set_controller: failed to persist STARTD_CONTROLLER_NAME = %s\n", controller_name.c_str());
		remove_controller_token();
		return send_controller_response(s, false, "Failed to set persistent config");
	}

	param_insert("STARTD_CONTROLLER_NAME", controller_name.c_str());
	param_insert("STARTD_CONTROLLER_IDENTITY", controller_identity.c_str());
	if( !controller_pool.empty() ) {
		param_insert("STARTD_CONTROLLER_POOL", controller_pool.c_str());
	}

	dprintf(D_ALWAYS, "command_set_controller: set STARTD_CONTROLLER_NAME = %s (identity %s)\n",
			controller_name.c_str(), controller_identity.c_str());

	// Grant the controller's identity authorization to evict claims here, and
	// re-advertise so the Controller attribute is published promptly.
	reconfig_controller_authz();
	resmgr->refreshControllerAttrs();
	resmgr->update_all();

	return send_controller_response(s, true);
}

int
command_clear_controller(int /*dc_cmd*/, Stream* s)
{
	ClassAd ad;

	s->decode();
	if( !getClassAd(s, ad) || !s->end_of_message() ) {
		dprintf(D_ALWAYS, "command_clear_controller: failed to read request from %s\n", s->peer_description());
		return FALSE;
	}

	dprintf(D_ALWAYS, "Processing clear controller request from %s\n", s->peer_description());

	std::string current_controller;
	param(current_controller, "STARTD_CONTROLLER_NAME");
	if( current_controller.empty() ) {
		// Nothing to do; treat as success so the operation is idempotent.
		dprintf(D_ALWAYS, "command_clear_controller: no controller set\n");
		return send_controller_response(s, true);
	}

	// Remove the persisted controller config and token, and clear the
	// running config so the Controller attribute stops being advertised.
	int rc = set_persistent_config(strdup("controller"), strdup(""));
	if( rc < 0 ) {
		dprintf(D_ALWAYS, "command_clear_controller: failed to clear persistent config\n");
		return send_controller_response(s, false, "Failed to clear persistent config");
	}
	remove_controller_token();
	param_insert("STARTD_CONTROLLER_NAME", "");
	param_insert("STARTD_CONTROLLER_IDENTITY", "");
	param_insert("STARTD_CONTROLLER_POOL", "");

	dprintf(D_ALWAYS, "command_clear_controller: cleared controller (was %s)\n", current_controller.c_str());

	// Revoke the controller's authorization and re-advertise without the
	// Controller attribute.
	reconfig_controller_authz();
	resmgr->refreshControllerAttrs();
	resmgr->update_all();

	return send_controller_response(s, true);
}

int
command_coalesce_slots(int, Stream * stream ) {
	Sock * sock = (Sock *)stream;
	ClassAd commandAd;
	// This becomes owned by the new slot's claim.
	ClassAd * requestAd = new ClassAd();

	int failureMode = param_integer( "COALESCE_FAILURE_MODE", 0 );

	if( failureMode == 1 ) {
		// FIXME: Consider dprintf() ing and returning FALSE, instead, as
		// that may be better for the startd than a long blocking call here.
		sleep( 21 );
	}

	if(! getClassAd( sock, commandAd )) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): failed to get command ad\n" );
		delete requestAd;
		return FALSE;
	}

	if(! getClassAd( sock, * requestAd ) || ! sock->end_of_message()) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): failed to get resource request\n" );
		delete requestAd;
		return FALSE;
	}

	std::string claimIDListString;
	if(! commandAd.LookupString( ATTR_CLAIM_ID_LIST, claimIDListString )) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): command ad missing claim ID list\n" );
		delete requestAd;
		return FALSE;
	}

	// Remove duplicate claims.
	std::set<std::string> ucil;
	for (auto& claimID: StringTokenIterator(claimIDListString)) {
		ucil.insert( claimID );
	}

	if (ucil.empty()) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): command ad's claim ID list empty or invalid\n" );
		delete requestAd;
		return FALSE;
	}

	//
	// Coalesce the claims.
	//
	std::string errorString;
	CAResult result = CA_SUCCESS;

	Resource * parent = NULL;
	for(auto& claimID : ucil) {

		// If a slot has been preempted, don't coalesce it.
		Resource * r = resmgr->get_by_cur_id( claimID.c_str() );

		// We'll ignore failed preconditions on the basis that if we return
		// what we can, the schedd may (eventually) be able to do something
		// useful with the remaining resources.
		if(! r) {
			formatstr( errorString, "can't find slot with given claim ID" );
			result = CA_INVALID_REQUEST;
			break;
		}

		if( r->state() != claimed_state ) {
			formatstr( errorString, "given slot is not claimed" );
			result = CA_INVALID_REQUEST;
			break;
		}

		if( r->is_broken_slot() || (r->r_attr && r->r_attr->is_broken()) ) {
			formatstr( errorString, "given slot is broken" );
			result = CA_INVALID_REQUEST;
			break;
		}

		// This is a hack to allow the schedd to retry instead of fixing the
		// race condition where a starter tells the shadow it's done but,
		// because it exits an arbitrary amount of time later (after deleting
		// the sandbox), the startd doesn't switch the slot's state to Idle.
		if( r->activity() != idle_act ) {
			formatstr( errorString, "given slot is not idle" );
			result = CA_INVALID_STATE;
			break;
		}

		// I don't know under which circumstances this would arise, but it may
		// be a legitimate retry opportunity.
		if( r->isDeactivating() ) {
			formatstr( errorString, "given slot is deactivating, try again later" );
			result = CA_INVALID_STATE;
			break;
		}

		// Only deal with dynamic slots.
		if( r->get_parent() == NULL ) {
			formatstr( errorString, "given slot is not dynamic" );
			result = CA_INVALID_REQUEST;
			break;
		}

		if( parent == NULL ) {
			parent = r->get_parent();
		} else if( parent != r->get_parent() ) {
			formatstr( errorString, "all slots must have the same parent" );
			result = CA_INVALID_REQUEST;
			break;
		}
	}

	if( failureMode == 2 ) {
		result = CA_FAILURE;
		errorString = "FAILURE INJECTION: 2";
	} else if( failureMode == 3 ) {
		result = CA_INVALID_STATE;
		errorString = "FAILURE INJECTION: 3";
	}

	sock->encode();

	if( result != CA_SUCCESS ) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): %s\n", errorString.c_str() );
		delete requestAd;

		ClassAd replyAd;
		replyAd.InsertAttr( ATTR_RESULT, getCAResultString( result ) );
		replyAd.InsertAttr( ATTR_ERROR_STRING, errorString.c_str() );
		putClassAd( sock, replyAd );

		ClassAd slotAd;
		putClassAd( sock, slotAd );

		sock->end_of_message();

		return FALSE;
	}

	if( ! parent ) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): unable to coalesce any slots\n" );
		delete requestAd;

		ClassAd replyAd;
		replyAd.InsertAttr( ATTR_RESULT, getCAResultString( CA_FAILURE ) );
		replyAd.InsertAttr( ATTR_ERROR_STRING, "Unable to coalesce any slots" );
		putClassAd( sock, replyAd );

		ClassAd slotAd;
		putClassAd( sock, slotAd );

		sock->end_of_message();

		return FALSE;
	}

	dprintf( D_ALWAYS, "command_coalesce_slots(): coalescing slots...\n" );
	for(auto& claimID : ucil) {

		// If a slot has been preempted, don't coalesce it.
		Resource * r = resmgr->get_by_cur_id( claimID.c_str() );
		if (r) {
			dprintf( D_ALWAYS, "command_coalesce_slots(): coalescing %s...\n", r->r_id_str );

			// Despite appearances, this also transfers the nonfungible resources.
			(r->r_attr)->unbind_DevIds(resmgr->m_attr, r->r_id, r->r_sub_id, 0);
			*(parent->r_attr) += *(r->r_attr);
			*(r->r_attr) -= *(r->r_attr);

			// Destroy the old slot.
			r->kill_claim("Claim was coalesced", CONDOR_HOLD_CODE::StartdCoalesce, 0);
		}
	}

	// We just updated the partitionable slot's resources...
	// TODO: should we call resmgr->compute_resource_conflicts(); here?
	resmgr->refresh_classad_resources(parent);

	dprintf( D_ALWAYS, "command_coalesce_slots(): creating coalesced slot...\n" );
	Resource * coalescedSlot = parent; // is it possible to get here when parent is a static slot?
	if (parent->can_create_dslot()) {
		coalescedSlot = create_dslot(parent, requestAd, false);
	}
	if( coalescedSlot == NULL ) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): unable to coalesce slots\n" );
		delete requestAd;

		ClassAd replyAd;
		replyAd.InsertAttr( ATTR_RESULT, getCAResultString( CA_FAILURE ) );
		replyAd.InsertAttr( ATTR_ERROR_STRING, "Unable to coalesce any slots" );
		putClassAd( sock, replyAd );

		ClassAd slotAd;
		putClassAd( sock, slotAd );

		sock->end_of_message();

		return FALSE;
	}

	// Assign the coalesced slot a new claim ID.  It's currently got
	// whatever its parent slot had, which may belong to someone else.
	coalescedSlot->r_cur->invalidateID();

	// Sadly, launching a starter requires us to do this.
	ASSERT( sock->peer_addr().is_valid() );
	std::string hostname = get_full_hostname( sock->peer_addr() );
	if(! hostname.empty() ) {
		coalescedSlot->r_cur->client()->c_host = hostname;
	} else {
		coalescedSlot->r_cur->client()->c_host = sock->peer_addr().to_ip_string();
	}

	// We'e ignoring consumption policy here.  (See request_claim().)  This
	// is probably a good thing.

	coalescedSlot->r_cur->setjobad( requestAd );
	// We're ignoring rank here.  (See request_claim().)
	coalescedSlot->r_cur->loadAccountingInfo();
	coalescedSlot->r_cur->loadRequestInfo();

	// The coalesced slot is born claimed.
	coalescedSlot->change_state( claimed_state );
	resmgr->compute_resource_conflicts();
	resmgr->refresh_classad_resources(coalescedSlot);
	resmgr->refresh_classad_resources(parent);

	dprintf( D_ALWAYS, "command_coalesce_slots(): coalescing complete, sending reply\n" );

	ClassAd replyAd;
	replyAd.InsertAttr( ATTR_RESULT, getCAResultString( CA_SUCCESS ) );

	// ATTR_CLAIM_ID is magic and will be encrypted.
	if( failureMode != 4 ) {
		replyAd.InsertAttr( ATTR_CLAIM_ID, coalescedSlot->r_cur->id() );
	}

	if(! putClassAd( sock, replyAd )) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): failed to send reply ad\n" );
		return FALSE;
	}

	ClassAd slotAd( * coalescedSlot->r_classad );
	// coalescedSlot->publish_private( & slotAd );
	if(! putClassAd( sock, slotAd ) || !sock->end_of_message()) {
		dprintf( D_ALWAYS, "command_coalesce_slots(): failed to send slot ad\n" );
		return FALSE;
	}

	return TRUE;
}


int
command_data_slot(int, Stream * stream ) {
	Sock * sock = (Sock *)stream;
	// dprintf( D_ALWAYS, "command_data_slot(): begin\n" );
	const char * auth_method = sock->getAuthenticationMethodUsed();
	dprintf( D_TEST,
		"command_data_slot(): authenticated via %s.\n",
		auth_method ? auth_method : "(none)"
	);


	ClassAd commandAd;
	if(! getClassAd( sock, commandAd )) {
		dprintf( D_ALWAYS, "command_data_slot(): failed to get command ad\n" );
		return FALSE;
	}


	// This becomes owned by the new slot's claim.
	ClassAd * requestAd = new ClassAd();
	if(! getClassAd( sock, * requestAd ) || ! sock->end_of_message()) {
		dprintf( D_ALWAYS, "command_data_slot(): failed to get resource request\n" );
		delete requestAd;
		return FALSE;
	}


	std::string claimID;
	if(! commandAd.LookupString( ATTR_CLAIM_ID, claimID )) {
		dprintf( D_ALWAYS, "command_data_slot(): command ad missing claim ID\n" );
		delete requestAd;
		return FALSE;
	}

	//
	// Confirm that we can use this resource to build a data slot.
	//
	std::string errorString;
	CAResult result = CA_SUCCESS;
	Resource * r = resmgr->get_by_cur_id( claimID.c_str() );

	if(! r) {
		formatstr( errorString, "can't find slot with given claim ID" );
		result = CA_INVALID_REQUEST;
	} else if( r->state() != claimed_state ) {
		formatstr( errorString, "given slot is not claimed" );
		result = CA_INVALID_REQUEST;
	} else if( r->is_broken_slot() || (r->r_attr && r->r_attr->is_broken()) ) {
		formatstr( errorString, "given slot is broken" );
		result = CA_INVALID_REQUEST;
	} else if( r->get_parent() == NULL ) {
		formatstr( errorString, "given slot is not dynamic" );
		result = CA_INVALID_REQUEST;
	} else if( r->isDeactivating() ) {
		formatstr( errorString, "given slot is deactivating, try again later" );
		// In case we ever decide to implement a delayed retry, make sure
		// that this result code isn't used anywhere else in this function.
		result = CA_INVALID_STATE;
	} else if( r->activity() != idle_act ) {
		formatstr( errorString, "given slot is not idle" );
		result = CA_INVALID_REQUEST;
	}

	sock->encode();

	if( result != CA_SUCCESS ) {
		dprintf( D_ALWAYS, "command_data_slot(): %s\n", errorString.c_str() );
		delete requestAd;

		ClassAd replyAd;
		replyAd.InsertAttr( ATTR_RESULT, getCAResultString( result ) );
		replyAd.InsertAttr( ATTR_ERROR_STRING, errorString.c_str() );
		putClassAd( sock, replyAd );

		ClassAd slotAd;
		putClassAd( sock, slotAd );

		sock->end_of_message();

		return FALSE;
	}

	//
	// Because we only have one slot, it's easy to make a new slot out of the
	// resources of the old one without invalidating the original claim ID.
	//
	std::string nsp;
	const char * new_slot_prefix = nullptr;
	if( commandAd.LookupString( "DesiredSlotPrefix", nsp ) ) {
		new_slot_prefix = nsp.c_str();
	}
	Resource * data_slot = create_dslot( r, requestAd, true, new_slot_prefix, true );
	// It's not clear what's logically consistent here, especially if turns
	// out (below) that the data slot was created but doesn't have a claim.
	//
	// For now, we'll just try to avoid the immediate segfault.
	r->change_state( unclaimed_state );

	if( data_slot == nullptr ) {
		dprintf( D_ALWAYS, "command_data_slot(): create_dslot() failed\n" );
		delete requestAd;

		ClassAd replyAd;
		replyAd.InsertAttr( ATTR_RESULT, getCAResultString( CA_FAILURE ) );
		replyAd.InsertAttr( ATTR_ERROR_STRING, "command_data_slot(): create_dslot() failed" );
		putClassAd( sock, replyAd );

		ClassAd slotAd;
		putClassAd( sock, slotAd );

		sock->end_of_message();

		return FALSE;
	}
	data_slot->is_data_slot = true;


	if( data_slot->r_cur == nullptr ) {
		dprintf( D_ALWAYS, "command_data_slot(): create_dslot() failed to set a claim\n" );
		delete requestAd;

		ClassAd replyAd;
		replyAd.InsertAttr( ATTR_RESULT, getCAResultString( CA_FAILURE ) );
		replyAd.InsertAttr( ATTR_ERROR_STRING, "command_data_slot(): create_dslot() failed to set a claim" );
		putClassAd( sock, replyAd );

		ClassAd slotAd;
		putClassAd( sock, slotAd );

		sock->end_of_message();

		return FALSE;
	}

	// Hand the request ad to the new slot's claim, which now owns it and
	// will delete it when the claim is destroyed.
	data_slot->r_cur->setjobad( requestAd );


	//
	// Reply with success.
	//
	ClassAd replyAd;
	replyAd.InsertAttr( ATTR_RESULT, getCAResultString( CA_SUCCESS ) );
	replyAd.InsertAttr( ATTR_CLAIM_ID, data_slot->r_cur->id() );

	if(! putClassAd( sock, replyAd )) {
		dprintf( D_ALWAYS, "command_data_slot(): failed to send reply ad\n" );
		return FALSE;
	}

	ClassAd slotAd( * data_slot->r_classad );
	if(! putClassAd( sock, slotAd ) || !sock->end_of_message()) {
		dprintf( D_ALWAYS, "command_data_slot(): failed to send slot ad\n" );
		return FALSE;
	}

	// dprintf( D_ALWAYS, "command_data_slot(): end\n" );
	return TRUE;
}
