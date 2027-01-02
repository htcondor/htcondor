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
#include "condor_config.h"
#include "ccb_listener.h"
#include "ccb_server.h"
#include "subsystem_info.h"
#include "condor_attributes.h"

static int CCB_TIMEOUT = 300;

CCBListener::CCBListener(char const *ccb_address):
	m_ccb_address(ccb_address),
	m_sock(NULL),
	m_waiting_for_connect(false),
	m_waiting_for_registration(false),
	m_registered(false),
	m_reconnect_timer(-1),
	m_heartbeat_timer(-1),
	m_heartbeat_interval(0),
	m_last_contact_from_peer(0),
	m_heartbeat_disabled(false),
	m_heartbeat_initialized(false)
{
}

CCBListener::~CCBListener()
{
	if( m_sock ) {
		daemonCore->Cancel_Socket( m_sock );
		delete m_sock;
	}
	if( m_reconnect_timer != -1 ) {
		daemonCore->Cancel_Timer( m_reconnect_timer );
	}
	StopHeartbeat();
}

void
CCBListener::InitAndReconfig()
{
	int new_heartbeat_interval = param_integer("CCB_HEARTBEAT_INTERVAL",1200,0);
	if( new_heartbeat_interval != m_heartbeat_interval ) {
		if( new_heartbeat_interval < 30 && new_heartbeat_interval > 0 ) {
			new_heartbeat_interval = 30;
				// CCB server doesn't expect a high rate of unsolicited
				// input from us
			dprintf(D_ALWAYS,
					"CCBListener: using minimum heartbeat interval of %ds\n",
					new_heartbeat_interval);
		}
		m_heartbeat_interval = new_heartbeat_interval;
		if( m_heartbeat_initialized ) {
			RescheduleHeartbeat();
		}
	}

	// Globals are evil, but at least now it's configurable.
	CCB_TIMEOUT = param_integer("CCB_TIMEOUT", 300);
}

bool
CCBListener::RegisterWithCCBServer(bool blocking)
{
	ClassAd msg;

	if( m_waiting_for_connect || m_reconnect_timer != -1 || m_waiting_for_registration || m_registered) {
			// already registered or being registered
		return m_registered;
	}

	msg.Assign( ATTR_COMMAND, CCB_REGISTER );
	if( !m_ccbid.empty() ) {
		// we are reconnecting; trying to preserve ccbid so that prospective
		// clients with stale information can still contact us
		msg.Assign( ATTR_CCBID, m_ccbid );
		msg.Assign( ATTR_CLAIM_ID, m_reconnect_cookie );
	}

		// for debugging purposes only, identify ourselves to the CCB server
	std::string name;
	formatstr(name, "%s %s",get_mySubSystem()->getName(),daemonCore->publicNetworkIpAddr());
	msg.Assign( ATTR_NAME, name );

	bool success = SendMsgToCCB(msg,blocking);
	if( success ) {
		if( blocking ) {
			success = ReadMsgFromCCB();
		}
		else {
			// now we wait for CCB server to respond with our CCBID
			m_waiting_for_registration = true;
		}
	}
	return success;
}

bool
CCBListener::SendMsgToCCB(ClassAd &msg,bool blocking)
{
	if( !m_sock ) {
		Daemon ccb(DT_COLLECTOR,m_ccb_address.c_str());

		int cmd = -1;
		msg.LookupInteger( ATTR_COMMAND, cmd );
		if( cmd != CCB_REGISTER ) {
			dprintf(D_ALWAYS,"CCBListener: no connection to CCB server %s"
					" when trying to send command %d\n",
					m_ccb_address.c_str(), cmd );
			return false;
		}

		if( blocking ) {
			m_sock = ccb.startCommand(cmd, Stream::reli_sock, CCB_TIMEOUT);
			if( m_sock ) {
				Connected();
			}
			else {
				Disconnected();
				return false;
			}
		}
		else if( !m_waiting_for_connect ) {
			if (IsDebugLevel(D_COMMAND)) {
				const char * addr = ccb.addr();
				dprintf (D_COMMAND, "CCBListener::SendMsgToCCB(%s,...) making non-blocking connection to %s\n", getCommandStringSafe(cmd), addr ? addr : "NULL");
			}
			m_sock = ccb.makeConnectedSocket(Stream::reli_sock, CCB_TIMEOUT, 0, NULL, true /*nonblocking*/ );
			if( !m_sock ) {
				Disconnected();
				return false;
			}
			m_waiting_for_connect = true;
				// The lambda captures a classy_counted_ptr to us, keeping us
				// alive until the callback fires (or the closure is destroyed).
				// This replaces the old manual incRefCount()/decRefCount() pair.
			classy_counted_ptr<CCBListener> self(this);
			CondorError* errstack = new CondorError();
			ccb.startCommand_nonblocking( cmd, m_sock, CCB_TIMEOUT, errstack,
				[self](bool success, Sock *sock, CondorError * errstack,
						const std::string & /*trust_domain*/, bool /*should_try_token_auth*/) {
					self->handleCCBConnect(success, sock, errstack);
				}
			);
			return false;
		}
	}

	return WriteMsgToCCB(msg);
}

bool
CCBListener::WriteMsgToCCB(ClassAd &msg)
{
	if( !m_sock || m_waiting_for_connect ) {
		return false;
	}

	m_sock->encode();
	if( !putClassAd( m_sock, msg ) || !m_sock->end_of_message() ) {
		Disconnected();
		return false;
	}

	return true;
}

void
CCBListener::handleCCBConnect(bool success, Sock *sock, CondorError* errstack)
{
	m_waiting_for_connect = false;

	ASSERT( m_sock == sock );

	if( success ) {
		ASSERT( m_sock->is_connected() );
		Connected();
		RegisterWithCCBServer();
	}
	else {
		delete m_sock;
		m_sock = nullptr;
		// If the server didn't like our security session, that likely means
		// it just restarted. We've just purged the session from our cache,
		// so retry the connection quickly, where we'll authenticate from
		// scratch.
		bool fast_retry = (errstack->code() == SECMAN_ERR_NO_SESSION);
		Disconnected(fast_retry);
	}

	delete errstack;

	// Our refcount (held by the lambda that called us) drops when the lambda
	// is destroyed after this returns.
}

void
CCBListener::ReconnectTime(int /* timerID */)
{
	m_reconnect_timer = -1;

	RegisterWithCCBServer();
}

void
CCBListener::Connected()
{
	int rc = daemonCore->Register_Socket(
		m_sock,
		m_sock->peer_description(),
		[this](Stream* stream) -> int { return this->HandleCCBMsg(stream); },
		"CCBListener::HandleCCBMsg");

	ASSERT( rc >= 0 );

	m_last_contact_from_peer = time(NULL);
	RescheduleHeartbeat();
}

void
CCBListener::Disconnected(bool fast_retry)
{
	if( m_sock ) {
		daemonCore->Cancel_Socket( m_sock );
		delete m_sock;
		m_sock = NULL;
	}

	if( m_waiting_for_connect ) {
		m_waiting_for_connect = false;
	}

	m_waiting_for_registration = false;
	m_registered = false;

	StopHeartbeat();

	if( m_reconnect_timer != -1 ) {
		return; // already in progress
	}

	int reconnect_time = fast_retry ? 5 : param_integer("CCB_RECONNECT_TIME",60);

	dprintf(D_ALWAYS,
			"CCBListener: connection to CCB server %s failed; "
			"will try to reconnect in %d seconds.\n",
			m_ccb_address.c_str(), reconnect_time);

	m_reconnect_timer = daemonCore->Register_Timer(
		reconnect_time,
		[this](int timerID) -> void { this->ReconnectTime(timerID); },
		"CCBListener::ReconnectTime");

	ASSERT( m_reconnect_timer != -1 );
}

void
CCBListener::StopHeartbeat()
{
	if( m_heartbeat_timer != -1 ) {
		daemonCore->Cancel_Timer( m_heartbeat_timer );
		m_heartbeat_timer = -1;
	}
}

void
CCBListener::RescheduleHeartbeat()
{
	if( !m_heartbeat_initialized ) {
		if( !m_sock ) {
			return;
		}

		m_heartbeat_initialized = true;

		m_heartbeat_disabled = false;
		CondorVersionInfo const *server_version = m_sock->get_peer_version();
		if( m_heartbeat_interval <= 0 ) {
			dprintf(D_ALWAYS,"CCBListener: heartbeat disabled because interval is configured to be 0\n");
		}
		else if( server_version ) {
			if( !server_version->built_since_version(7,5,0) ) {
				m_heartbeat_disabled = true;
				dprintf(D_ALWAYS,"CCBListener: server is too old to support heartbeat, so not sending one.\n");
			}
		}
	}

	if( m_heartbeat_interval <= 0 || m_heartbeat_disabled ) {
		StopHeartbeat();
		m_heartbeat_initialized = true;
	}
	else if( m_sock && m_sock->is_connected() ) {
		time_t next_time = m_heartbeat_interval - (time(nullptr) - m_last_contact_from_peer);
		if( next_time < 0 || next_time > m_heartbeat_interval) {
			next_time = 0;
		}
		if( m_heartbeat_timer == -1 ) {
			m_last_contact_from_peer = time(nullptr);
			m_heartbeat_timer = daemonCore->Register_Timer(
				next_time,
				m_heartbeat_interval,
				[this](int timerID) -> void { this->HeartbeatTime(timerID); },
				"CCBListener::HeartbeatTime");
			ASSERT( m_heartbeat_timer != -1 );
		}
		else {
			daemonCore->Reset_Timer(
				m_heartbeat_timer,
				next_time,
				m_heartbeat_interval);
		}
	}
}

void
CCBListener::HeartbeatTime(int /* timerID */)
{
	time_t age = time(nullptr) - m_last_contact_from_peer;
	if( age > 3*m_heartbeat_interval ) {
		dprintf(D_ALWAYS, "CCBListener: no activity from CCB server in %llds; "
				"assuming connection is dead.\n", (long long)age);
		Disconnected();
		return;
	}

	dprintf(D_FULLDEBUG, "CCBListener: sent heartbeat to server.\n");

	ClassAd msg;
	msg.Assign(ATTR_COMMAND, ALIVE);
	SendMsgToCCB(msg,false);
}

int
CCBListener::HandleCCBMsg(Stream * /*sock*/)
{
	ReadMsgFromCCB();
	return KEEP_STREAM;
}

bool
CCBListener::ReadMsgFromCCB()
{
	if( !m_sock ) {
		return false;
	}
	m_sock->timeout(CCB_TIMEOUT);
		// Switch the socket to decode mode before reading.  In the non-blocking
		// path DaemonCore delivers the socket ready to read, but in the blocking
		// registration path this is called right after WriteMsgToCCB() left the
		// socket in encode mode, so without this the read gets garbage.
	m_sock->decode();
	ClassAd msg;
	if( !getClassAd( m_sock, msg ) || !m_sock->end_of_message() ) {
		dprintf(D_ALWAYS,
				"CCBListener: failed to receive message from CCB server %s\n",
				m_ccb_address.c_str());
		Disconnected();
		return false;
	}

	m_last_contact_from_peer = time(nullptr);
	RescheduleHeartbeat();

	int cmd = -1;
	msg.LookupInteger( ATTR_COMMAND, cmd );
	switch( cmd ) {
	case CCB_REGISTER:
		return HandleCCBRegistrationReply( msg );
	case CCB_REQUEST:
		return HandleCCBRequest( msg );
	case ALIVE:
		dprintf(D_FULLDEBUG,"CCBListener: received heartbeat from server.\n");
		return true;
	}

	std::string msg_str;
	sPrintAd(msg_str, msg);
	dprintf( D_ALWAYS,
			 "CCBListener: Unexpected message received from CCB "
			 "server: %s\n",
			 msg_str.c_str() );
	return false;
}

bool
CCBListener::HandleCCBRegistrationReply( ClassAd &msg )
{
	if( !msg.LookupString(ATTR_CCBID,m_ccbid) ) {
		std::string msg_str;
		sPrintAd(msg_str, msg);
		EXCEPT("CCBListener: no ccbid in registration reply: %s",
			   msg_str.c_str() );
	}
	msg.LookupString(ATTR_CLAIM_ID,m_reconnect_cookie);
	dprintf(D_ALWAYS,
			"CCBListener: registered with CCB server %s as ccbid %s\n",
			m_ccb_address.c_str(),
			m_ccbid.c_str() );

	m_waiting_for_registration = false;
	m_registered = true;

	daemonCore->daemonContactInfoChanged();

		// Notify any interested party (e.g. a CCB server that registered upstream)
		// that registration completed and a ccbid is now assigned -- fires again on
		// each reconnect/re-registration, so a changed ccbid is picked up too.
	if( m_on_registered ) {
		m_on_registered();
	}

	return true;
}

bool
CCBListener::HandleCCBRequest( ClassAd &msg )
{
	std::string address;
	std::string connect_id;
	std::string request_id;
	std::string name;
	if( !msg.LookupString( ATTR_MY_ADDRESS, address) ||
		!msg.LookupString( ATTR_CLAIM_ID, connect_id) ||
		!msg.LookupString( ATTR_REQUEST_ID, request_id) )
	{
		std::string msg_str;
		sPrintAd(msg_str, msg);
		EXCEPT("CCBListener: invalid CCB request from %s: %s",
			   m_ccb_address.c_str(),
			   msg_str.c_str() );
	}

	msg.LookupString( ATTR_NAME, name );

	if( name.find(address) == std::string::npos ) {
		formatstr_cat(name, " with reverse connect address %s",address.c_str());
	}
	dprintf(D_FULLDEBUG|D_NETWORK,
			"CCBListener: received request to connect to %s, request id %s.\n",
			name.c_str(), request_id.c_str());

	return DoReversedCCBConnect( address.c_str(), connect_id.c_str(), request_id.c_str(), name.c_str(), &msg );
}

bool
CCBListener::DoReversedCCBConnect( char const *address, char const *connect_id, char const *request_id, char const *peer_description, ClassAd const *route_ad )
{
	Daemon daemon( DT_ANY, address );
	CondorError errstack;
	Sock *sock = daemon.makeConnectedSocket(
		Stream::reli_sock,CCB_TIMEOUT,0,&errstack,true /*nonblocking*/);

	ClassAd *msg_ad = new ClassAd;
	ASSERT( msg_ad );
	msg_ad->Assign( ATTR_CLAIM_ID, connect_id );
	msg_ad->Assign( ATTR_REQUEST_ID, request_id );
		// the following is put in the message because that is an easy (lazy)
		// way to make it available to ReportReverseConnectResult
	msg_ad->Assign( ATTR_MY_ADDRESS, address);
		// Carry a tunnel route + audit trail (if any) through to ReverseConnected: a
		// non-empty CCBRoute means we are an intermediate CCB and must, once our
		// reverse connection to the requester is up, set up the next hop and relay
		// rather than handle a command locally.
	if( route_ad ) {
		std::string route, orig_req, prior_hop;
		if( route_ad->LookupString( ATTR_CCB_ROUTE, route ) && !route.empty() ) {
			msg_ad->Assign( ATTR_CCB_ROUTE, route );
		}
		if( route_ad->LookupString( ATTR_CCB_ORIGINAL_REQUESTER, orig_req ) ) {
			msg_ad->Assign( ATTR_CCB_ORIGINAL_REQUESTER, orig_req );
		}
		if( route_ad->LookupString( ATTR_CCB_PRIOR_HOP, prior_hop ) ) {
			msg_ad->Assign( ATTR_CCB_PRIOR_HOP, prior_hop );
		}
	}

	if( !sock ) {
			// Failed to create socket or initiate connect
		ReportReverseConnectResult(msg_ad,false,"failed to initiate connection");
		delete msg_ad;
		return false;
	}

	if( peer_description ) {
		char const *peer_ip = sock->peer_ip_str();
		if( peer_ip && !strstr(peer_description,peer_ip)) {
			std::string desc;
			formatstr(desc, "%s at %s",peer_description,sock->get_sinful_peer());
			sock->set_peer_description(desc.c_str());
		}
		else {
			sock->set_peer_description(peer_description);
		}
	}

	incRefCount();      // do not delete self until called back

	int rc = daemonCore->Register_Socket(
		sock,
		sock->peer_description(),
		[this](Stream* stream) -> int { return this->ReverseConnected(stream); },
		"CCBListener::ReverseConnected");

	if( rc < 0 ) {
		ReportReverseConnectResult(msg_ad,false,"failed to register socket for non-blocking reversed connection");
		delete msg_ad;
		delete sock;
		decRefCount();
		return false;
	}

	rc = daemonCore->Register_DataPtr(msg_ad);
	ASSERT( rc );

	return true;
}

bool
CCBListener::IsOurCCB( char const *address ) const
{
	if( !m_sock || !address ) {
		return false;
	}
	condor_sockaddr ccb = m_sock->peer_addr();
	if( !ccb.is_valid() ) {
		return false;
	}
	auto same_endpoint = [&ccb]( const condor_sockaddr &addr ) {
		return addr.compare_address( ccb ) && addr.get_port() == ccb.get_port();
	};

		// The CCB sends its own sinful string, whose primary address may be in
		// a different family from the one we reach it on; check its addrs too.
	condor_sockaddr primary;
	if( primary.from_sinful( address ) && same_endpoint( primary ) ) {
		return true;
	}
	Sinful sinful( address );
	if( !sinful.valid() ) {
		return false;
	}
	const auto &addrs = sinful.getAddrs();
	return std::any_of( addrs.begin(), addrs.end(), same_endpoint );
}

int
CCBListener::ReverseConnected(Stream *stream)
{
	Sock *sock = (Sock *)stream;
	ClassAd *msg_ad = (ClassAd *)daemonCore->GetDataPtr();
	ASSERT( msg_ad );

	if( sock ) {
		daemonCore->Cancel_Socket( sock );
	}

	if( !sock || !sock->is_connected() ) {
		ReportReverseConnectResult(msg_ad,false,"failed to connect");
	}
	else {

			// The reverse-connect protocol is designed to look like a
			// raw cedar command, in case the thing we are connecting
			// to is a cedar command socket.

		sock->encode();
		int cmd = CCB_REVERSE_CONNECT;
		if( !sock->put(cmd) ||
			!putClassAd( sock, *msg_ad ) ||
			!sock->end_of_message() )
		{
			ReportReverseConnectResult(msg_ad,false,"failure writing reverse connect command");
		}
		else {
			((ReliSock*)sock)->isClient(false);
			static_cast<ReliSock*>(sock)->resetHeaderMD();

			std::string address;
			msg_ad->LookupString( ATTR_MY_ADDRESS, address );
			if( IsOurCCB( address.c_str() ) ) {
					// A streaming request: our CCB relays this connection.
				sock->set_peer_is_ccb_broker( true );
			}

			std::string route;
			msg_ad->LookupString( ATTR_CCB_ROUTE, route );
			if( !route.empty() && m_ccb_server ) {
					// Intermediate CCB hop: this reverse connection is the upstream
					// pipe to the requesting broker.  Hand it to our CCB server, which
					// sets up the next hop toward the route head and splices the two --
					// no local command handling, no client authentication.
				CCBServer::CCBRouteContext ctx;
				ctx.route = route;
				msg_ad->LookupString( ATTR_CCB_ORIGINAL_REQUESTER, ctx.original_requester );
				msg_ad->LookupString( ATTR_CCB_PRIOR_HOP, ctx.prior_hop );
				ctx.reply_to_requester = false;
				m_ccb_server->StartInboundRelay( static_cast<ReliSock*>(sock), ctx );
				sock = NULL; // CCB server took ownership of sock
				ReportReverseConnectResult(msg_ad,true);
			}
			else {
				daemonCore->HandleReqAsync(sock);
				sock = NULL; // daemonCore took ownership of sock
				ReportReverseConnectResult(msg_ad,true);
			}
		}
	}

	delete msg_ad;
	delete sock;
	decRefCount(); // we incremented ref count when setting up callback

	return KEEP_STREAM;
}

void
CCBListener::ReportReverseConnectResult(ClassAd *connect_msg,bool success,char const *error_msg)
{
	ClassAd msg = *connect_msg;

	std::string request_id;
	std::string address;
	connect_msg->LookupString(ATTR_REQUEST_ID,request_id);
	connect_msg->LookupString(ATTR_MY_ADDRESS,address);
	if( !success ) {
		dprintf(D_ALWAYS,
				"CCBListener: failed to create reversed connection for "
				"request id %s to %s: %s\n",
				request_id.c_str(),
				address.c_str(),
				error_msg ? error_msg : "");
	}
	else {
		dprintf(D_FULLDEBUG|D_NETWORK,
				"CCBListener: created reversed connection for "
				"request id %s to %s: %s\n",
				request_id.c_str(),
				address.c_str(),
				error_msg ? error_msg : "");
	}

	msg.Assign(ATTR_RESULT,success);
	if( error_msg ) {
		msg.Assign(ATTR_ERROR_STRING,error_msg);
	}
	WriteMsgToCCB( msg );
}

bool
CCBListener::operator ==(CCBListener const &other)
{
	char const *other_addr = other.getAddress();
	if( m_ccb_address.c_str() == other_addr ) {
		return true;
	}
	return other_addr && !strcmp(m_ccb_address.c_str(),other_addr);
}


CCBListener *
CCBListeners::GetCCBListener(char const *address)
{
	classy_counted_ptr<CCBListener> ccb_listener;

	if( !address ) {
		return NULL;
	}

	for(auto & m_ccb_listener : m_ccb_listeners) {
		ccb_listener = m_ccb_listener;
		if( !strcmp(address,ccb_listener->getAddress()) ) {
			return ccb_listener.get();
		}
	}
	return NULL;
}

void
CCBListeners::GetCCBContactString(std::string &result)
{
	classy_counted_ptr<CCBListener> ccb_listener;

	for(auto & m_ccb_listener : m_ccb_listeners) {
		ccb_listener = m_ccb_listener;
		char const *ccbid = ccb_listener->getCCBID();
		if( ccbid && *ccbid ) {
			if( !result.empty() ) {
				result += " ";
			}
			result += ccbid;
		}
	}
}

int
CCBListeners::RegisterWithCCBServer(bool blocking)
{
	int result = 0;

	classy_counted_ptr<CCBListener> ccb_listener;
	for(auto & m_ccb_listener : m_ccb_listeners) {
		ccb_listener = m_ccb_listener;
		if( !ccb_listener->RegisterWithCCBServer(blocking) && blocking ) {
		} else {
			++result;
		}
	}
	return result;
}

void
CCBListeners::Configure(char const *addresses)
{
	CCBListenerList new_ccbs;

	if (addresses) {
		for (const auto& address: StringTokenIterator(addresses)) {
			CCBListener *listener;

			// preserve existing CCBListener if there is one connected
			// to this address
			listener = GetCCBListener(address.c_str());

			if( !listener ) {

				Daemon daemon(DT_COLLECTOR, address.c_str());
				char const *ccb_addr_str = daemon.addr();
				char const *my_addr_str = daemonCore->publicNetworkIpAddr();
				Sinful ccb_addr( ccb_addr_str );
				Sinful my_addr( my_addr_str );

				if( my_addr.addressPointsToMe( ccb_addr ) ) {
					dprintf(D_ALWAYS,"CCBListener: skipping CCB Server %s because it points to myself.\n",address.c_str());
					continue;
				}
				dprintf(D_FULLDEBUG,"CCBListener: good: CCB address %s does not point to my address %s\n",
						ccb_addr_str?ccb_addr_str:"null",
						my_addr_str?my_addr_str:"null");

				listener = new CCBListener(address.c_str());
			}

			new_ccbs.push_back( listener );
		}
	}

	m_ccb_listeners.clear();

	classy_counted_ptr<CCBListener> ccb_listener;
	for(auto & new_ccb : new_ccbs) {
		ccb_listener = new_ccb;
		if( GetCCBListener( ccb_listener->getAddress() ) ) {
				// ignore duplicate entries with same address
			continue;
		}
		m_ccb_listeners.push_back( ccb_listener );

		ccb_listener->SetCCBServer( m_ccb_server );
		if( m_on_registered ) {
			ccb_listener->SetRegistrationCallback( m_on_registered );
		}
		ccb_listener->InitAndReconfig();
	}
}

void
CCBListeners::SetCCBServer( CCBServer *s )
{
	m_ccb_server = s;
	for( auto & l : m_ccb_listeners ) {
		l->SetCCBServer( s );
	}
}

void
CCBListeners::SetRegistrationCallback( std::function<void()> cb )
{
	m_on_registered = cb;
	for( auto & l : m_ccb_listeners ) {
		l->SetRegistrationCallback( cb );
	}
}
