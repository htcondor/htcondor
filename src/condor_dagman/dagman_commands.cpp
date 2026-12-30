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
#include "dagman_main.h"
#include "debug.h"
#include "parse.h"
#include "dagman_commands.h"
#include "stl_string_utils.h"

#include <algorithm>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace conf = DagmanConfigOptions;

static void command_halt(const ClassAd& request, Dagman& dm) {
	bool pause = false;

	if (request.LookupBool("IsPause", pause) && pause) {
		debug_printf(DEBUG_NORMAL, dm.paused ? "DAG Pause: Already-paused DAG\n" : "DAG Pause: Freezing all work...\n");
		dm.paused = true;
	} else if (dm.dag->IsHalted()) {
		debug_printf(DEBUG_NORMAL, "DAGMan is already halted\n");
	} else {
		debug_printf(DEBUG_NORMAL, "Halting DAGMan progess...\n");
		dm.dag->Halt();
		dm.update_ad = true;
	}

	std::string reason;
	if (request.LookupString("HaltReason", reason)) {
		debug_printf(DEBUG_NORMAL, "%s reason: %s\n", pause ? "Pause" : "Halt", reason.c_str());
	}
}

static void command_resume(Dagman& dm) {
	// Resume clear both pause and halt (in case both have been set for some reason)
	if (dm.paused) {
		debug_printf(DEBUG_NORMAL, "DAG Un-Pause: Resuming work...\n");
		dm.paused = false;
	}

	if (dm.dag->IsHalted()) {
		debug_printf(DEBUG_NORMAL, "Resuming DAG progress...\n");
		dm.dag->UnHalt();
		dm.update_ad = true;
	}
}

static void command_set_throttles(const ClassAd& request, ClassAd& response, Dagman& dm) {
	Throttles new_throttles = dm.throttles;

	// Lookup throttles in request ad
	for (size_t i = 0; i < static_cast<size_t>(Throttle::_SIZE); i++) {
		int new_value = 0;
		if (request.LookupInteger(THROTTLE_ATTR[i], new_value)) { new_throttles[i] = new_value; }
	}

	// Update throttles (with admin limits)
	dm.SetThrottles(new_throttles);

	// Fill response ad with all set throttles
	for (size_t i = 0; i < static_cast<size_t>(Throttle::_SIZE); i++) { response.InsertAttr(THROTTLE_ATTR[i], dm.throttles[i]); }
}

static void insert_dag_info(ClassAd& response, const Dagman& dm) {
	const JobStateCounts counts = dm.dag->NumJobProcStates();

	response.InsertAttr(ATTR_DAG_NODES_TOTAL, dm.dag->NumNodes(true));
	response.InsertAttr("DAG_NodesJoin", dm.dag->NumJoinNodes()); // Included in the total
	response.InsertAttr(ATTR_DAG_NODES_DONE, dm.dag->NumNodesDone(true));
	response.InsertAttr(ATTR_DAG_NODES_PRERUN, dm.dag->PreRunNodeCount());
	response.InsertAttr(ATTR_DAG_NODES_QUEUED, dm.dag->NumNodesSubmitted());
	response.InsertAttr(ATTR_DAG_NODES_POSTRUN, dm.dag->PostRunNodeCount());
	response.InsertAttr(ATTR_DAG_NODES_HOLDRUN, dm.dag->HoldRunNodeCount());
	response.InsertAttr(ATTR_DAG_NODES_READY, dm.dag->NumNodesReady());
	response.InsertAttr(ATTR_DAG_NODES_FAILED, dm.dag->NumNodesFailed());
	response.InsertAttr(ATTR_DAG_NODES_UNREADY, dm.dag->NumNodesUnready(true));
	response.InsertAttr(ATTR_DAG_NODES_FUTILE, dm.dag->NumNodesFutile());
	response.InsertAttr(ATTR_DAG_STATUS, (int)dm.dag->GetStatus());
	response.InsertAttr(ATTR_DAG_IN_RECOVERY, dm.dag->Recovery());
	if (dm.paused) { response.InsertAttr("DAG_Paused", dm.paused); }
	response.InsertAttr(ATTR_DAG_JOBS_SUBMITTED, dm.dag->TotalJobsSubmitted());
	response.InsertAttr(ATTR_DAG_JOBS_IDLE, counts.idle);
	response.InsertAttr(ATTR_DAG_JOBS_HELD, counts.held);
	response.InsertAttr(ATTR_DAG_JOBS_RUNNING, counts.running);
	response.InsertAttr(ATTR_DAG_JOBS_COMPLETED, dm.dag->TotalJobsCompleted());

	// Throttles in effect (0 means no limit)
	for (size_t i = 0; i < static_cast<size_t>(Throttle::_SIZE); i++) { response.InsertAttr(THROTTLE_ATTR[i], dm.throttles[i]); }

	// Only reported when tracking so that 0 always means no jobs are transferring
	if (dm.config[conf::b::TrackTransfers]) {
		response.InsertAttr(ATTR_DAG_JOBS_TRANSFERRING_INPUT, counts.transferring_input);
		response.InsertAttr(ATTR_DAG_JOBS_TRANSFERRING_OUTPUT, counts.transferring_output);
		response.InsertAttr(ATTR_DAG_JOBS_TRANSFER_QUEUED, counts.transfer_queued);
	}
}

// Request attributes (any combination):
//     DagInfo    = boolean (default is true if no nodes are requested)
//     AllNodes   = boolean (if true then Nodes and Categories are ignored)
//     Nodes      = string of comma separated node names
//     Categories = string of comma separated category names to get all nodes of
// Response has DAG wide attributes at the top level, and Nodes is a list with one ad for each
// requested node. Unknown names don't fail the request, but are listed in UnknownNodes and
// UnknownCategories (strings of comma separated names).
//
// Note: The node ads are intentionally independent of the node status file, so changes to
//       what can be queried never affect the file (and vice versa)
// Returns an error message (empty on success)
static std::string command_status(const ClassAd& request, ClassAd& response, const Dagman& dm) {
	std::string error;

	// Get comma separated names from the request (names is not set if the attribute doesn't exist)
	auto parse_names = [&](const char* attr, std::optional<std::vector<std::string>>& names) -> bool {
		if (!request.Lookup(attr)) { return true; }

		std::string list;
		if (!request.LookupString(attr, list)) {
			formatstr(error, "%s must be a string of comma separated names", attr);
			return false;
		}

		names = split(list, ",");
		return true;
	};

	auto fill_node_ad = [&](const Node& node, ClassAd& ad) {
		const Node::status_t status = node.GetEffectiveStatus();

		JobStateCounts counts;
		node.CountJobStates(counts);
		if (node.IsJobTrackingDone()) {
			counts.terminated = node.NumJobsTerminated();
			counts.succeeded = node.NumJobsSucceeded();
		}

		ad.InsertAttr("Node", node.GetNodeName());
		ad.InsertAttr("NodeType", node.GetTypeName());
		ad.InsertAttr("NodeStatus", (int)status);
		ad.InsertAttr("NodeStatusName", node.GetEffectiveStatusName());
		// Only nodes that can still run are waiting (i.e. not FUTILE)
		if (status == Node::STATUS_NOT_READY) {
			if (const int parents = node.NumWaitingParents(*dm.dag); parents > 0) { ad.InsertAttr("WaitingParents", parents); }
		}
		const std::string wait_reason = dm.dag->GetWaitReason(node, dm);
		if ( ! wait_reason.empty()) { ad.InsertAttr("WaitReason", wait_reason); }
		if (node.HasCategory()) { ad.InsertAttr(ATTR_DAG_NODE_CATEGORY, node.GetCategory().data()); }

		std::string_view error_msg = node.GetErrorMsg();
		if ( ! error_msg.empty()) { ad.InsertAttr("ErrorMsg", error_msg.data()); }

		if (node.GetRetryMax() > 0) {
			ad.InsertAttr("RetryCount", node.GetRetries());
			ad.InsertAttr("RetryMax", node.GetRetryMax());
		}
		// Return value is only meaningful once the node has finished executing, and is never
		// set for nodes marked as DONE without running (i.e. by the DAG, rescue, or save file)
		const bool finished = status == Node::STATUS_DONE || (status == Node::STATUS_ERROR && !node.SubmitFailed());
		if (finished && node.HasReturnValue()) {
			ad.InsertAttr("ReturnValue", node.GetReturnValue());
		}

		// Before submission the ID is not set or is from the previous attempt of a retried node
		// (and is never valid for NOOP nodes). Note: the number of submitted jobs can't be used
		// to check for this because it is not restored in recovery mode
		const bool pre_submit = status == Node::STATUS_NOT_READY || status == Node::STATUS_READY || status == Node::STATUS_PRERUN;
		if (!pre_submit && node.GetCluster() > 0) { ad.InsertAttr(ATTR_CLUSTER_ID, node.GetCluster()); }
		if (node.GetLastEventTime() > 0) { ad.InsertAttr("LastEventTime", (long long)node.GetLastEventTime()); }

		ad.InsertAttr("JobProcsSubmitted", node.NumSubmitted());
		ad.InsertAttr("JobProcsQueued", counts.Queued());
		ad.InsertAttr("JobProcsIdle", counts.idle);
		ad.InsertAttr("JobProcsHeld", counts.held);
		ad.InsertAttr("JobProcsRunning", counts.running);
		// Only reported when tracking so that 0 always means no jobs are transferring
		if (dm.config[conf::b::TrackTransfers]) {
			ad.InsertAttr("JobProcsTransferringInput", counts.transferring_input);
			ad.InsertAttr("JobProcsTransferringOutput", counts.transferring_output);
			ad.InsertAttr("JobProcsTransferQueued", counts.transfer_queued);
		}
		ad.InsertAttr("JobProcsCompleted", counts.succeeded);
		ad.InsertAttr("JobProcsFailed", counts.terminated - counts.succeeded);
	};

	bool all_nodes = false;
	std::optional<std::vector<std::string>> node_names, category_names;

	request.LookupBool("AllNodes", all_nodes);
	if (!parse_names("Nodes", node_names) || !parse_names("Categories", category_names)) { return error; }

	const bool want_nodes = all_nodes || node_names || category_names;
	bool want_dag = !want_nodes;
	request.LookupBool("DagInfo", want_dag);
	if (want_dag) { insert_dag_info(response, dm); }

	if (!want_nodes) { return error; }

	auto* nodes = new classad::ExprList();
	response.Insert("Nodes", nodes); // Takes ownership

	std::unordered_set<const Node*> added; // Nodes can be requested by both name and category
	auto add_node = [&](const Node* node) {
		if (!added.insert(node).second) { return; }
		auto* ad = new ClassAd();
		nodes->push_back(ad); // Takes ownership
		fill_node_ad(*node, *ad);
	};

	if (all_nodes) {
		for (const Node* node : dm.dag->FindAllNodes(DAG::ALL_NODES, ALL_NODES_EVERYTHING)) { add_node(node); }
		for (const Node* node : dm.dag->GetServiceNodes()) { add_node(node); } // Stored separately
	} else { // Names and categories can't add anything to all nodes
		if (node_names) {
			std::vector<std::string> unknown;
			for (const auto& name : *node_names) {
				// Check first since FindNodeByName() logs an error for unknown nodes
				if (dm.dag->NodeExists(name.c_str())) {
					add_node(dm.dag->FindNodeByName(name.c_str()));
				} else {
					unknown.push_back(name);
				}
			}
			if (!unknown.empty()) { response.InsertAttr("UnknownNodes", join(unknown, ",")); }
		}

		if (category_names) {
			const auto& categories = dm.dag->GetAllCategories();
			std::vector<std::string> unknown;
			for (const auto& name : *category_names) {
				auto it = categories.find(name);
				if (it == categories.end()) {
					unknown.push_back(name);
					continue;
				}
				// Category nodes are not ordered, so report them in the order they were created
				std::vector<const Node*> members(it->second.Nodes().begin(), it->second.Nodes().end());
				std::ranges::sort(members, {}, &Node::GetNodeID);
				for (const Node* node : members) { add_node(node); }
			}
			if (!unknown.empty()) { response.InsertAttr("UnknownCategories", join(unknown, ",")); }
		}
	}

	return error;
}

bool handle_command_generic(const ClassAd& request, ClassAd& response, Dagman& dm) {
	int cmd = 0;
	if (!request.LookupInteger("DagCommand", cmd)) {
		response.InsertAttr(ATTR_ERROR_STRING, "No DAG command provided in request");
		return false;
	}

	std::string error;

	if (cmd <= (int)DAG_GENERIC_CMD::MIN || cmd >= (int)DAG_GENERIC_CMD::MAX) {
		formatstr(error, "Unknown DAG command (%d) provided", cmd);
	} else {
		switch (static_cast<DAG_GENERIC_CMD>(cmd)) {
		case DAG_GENERIC_CMD::HALT:
			command_halt(request, dm);
			break;
		case DAG_GENERIC_CMD::RESUME:
			command_resume(dm);
			break;
		case DAG_GENERIC_CMD::SET_THROTTLES:
			command_set_throttles(request, response, dm);
			break;
		case DAG_GENERIC_CMD::STATUS:
			error = command_status(request, response, dm);
			break;
		default:
			formatstr(error, "DAG command (%d) not implemented", cmd);
			break;
		}
	}

	if (!error.empty()) { response.InsertAttr(ATTR_ERROR_STRING, error); }

	return error.empty();
}
