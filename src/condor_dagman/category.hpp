/***************************************************************
 *
 * Copyright (C) 1990-2026, Condor Team, Computer Sciences Department,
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

#pragma once

#include <cstddef>
#include <unordered_set>

class Node;

constexpr int NO_THROTTLE_SET = -1;

class Category {
public:
	Category() = default;
	~Category() = default;

	// Membership is a set so that reassigning a node to a new category is O(1)
	// rather than a linear scan (CATEGORY ALL_NODES reassignment is otherwise quadratic)
	void insert(Node* node) { m_nodes.insert(node); }
	void erase(Node* node) { m_nodes.erase(node); }

	const std::unordered_set<Node*>& Nodes() const { return m_nodes; }
	size_t size() const { return m_nodes.size(); }
	bool empty() const { return m_nodes.empty(); }

	size_t Active() const { return m_running_nodes; }
	// Adjust the number of running nodes in this category by change (+/-)
	// Note: Caller is responsible for not dropping the count below zero
	void UpdateActive(const int change) {
		if (change < 0) {
			m_running_nodes -= static_cast<size_t>(-change);
		} else {
			m_running_nodes += static_cast<size_t>(change);
		}
	}

	int GetLimit() const { return m_node_limit; }
	void SetLimit(const int limit) {
		m_node_limit = limit < 0 ? NO_THROTTLE_SET : limit;
	}

	bool HasLimit() const { return m_node_limit != NO_THROTTLE_SET; }
	bool Throttle() const { return HasLimit() && m_running_nodes >= static_cast<size_t>(m_node_limit); }
private:
	std::unordered_set<Node*> m_nodes{};
	size_t m_running_nodes{0};
	int m_node_limit{NO_THROTTLE_SET};
};
