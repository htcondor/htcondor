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
#include "condor_debug.h"

#include "librarian_client.h"
#include "basename.h"
#include "historyFileFinder.h"

#include <filesystem>
#include <system_error>
#include <tuple>   // std::ignore

#ifdef HAVE_SQLITE3_H
#include <sqlite3.h>
#endif

// ---- PIMPL implementation struct ----------------------------------------

struct LibrarianClient::Impl {
#ifdef HAVE_SQLITE3_H
	sqlite3* db{nullptr};
	std::string history_base{}; // basename of HISTORY, to recognize rotated archive files
	int schema_version{0};      // PRAGMA user_version read at open
	std::function<bool()> should_stop{}; // see SetInterruptCheck()

	~Impl() {
		if (db) {
			sqlite3_close(db);
			db = nullptr;
		}
	}

	// Run a COUNT(*) query with one integer bind parameter.
	// Appends the optional extra_filter clause (e.g. "AND f.DateOfDeletion IS NULL")
	// before executing.
	int countQuery(const char* base_sql, const char* extra_filter, int param) const {
		std::string sql = base_sql;
		if (extra_filter) { sql += extra_filter; }
		sqlite3_stmt* stmt = nullptr;
		if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
			dprintf(D_ERROR, "LibrarianClient: prepare failed: %s\n", sqlite3_errmsg(db));
			return 0;
		}
		std::ignore = sqlite3_bind_int(stmt, 1, param);
		int count = 0;
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			count = sqlite3_column_int(stmt, 0);
		}
		std::ignore = sqlite3_finalize(stmt);
		return count;
	}

	// Run a COUNT(*) query with one text bind parameter.
	int countQueryText(const char* base_sql, const char* extra_filter, const std::string& param) const {
		std::string sql = base_sql;
		if (extra_filter) { sql += extra_filter; }
		sqlite3_stmt* stmt = nullptr;
		if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
			dprintf(D_ERROR, "LibrarianClient: prepare failed: %s\n", sqlite3_errmsg(db));
			return 0;
		}
		std::ignore = sqlite3_bind_text(stmt, 1, param.c_str(), -1, SQLITE_STATIC);
		int count = 0;
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			count = sqlite3_column_int(stmt, 0);
		}
		std::ignore = sqlite3_finalize(stmt);
		return count;
	}

	// Shared by all GetRecords* methods: append
	// base_sql's OnlyExisting filter clause (if requested) and prepare it.
	// Returns nullptr (error already logged) on prepare failure; caller binds
	// params, fetches rows via fetchRecordRows(), and finalizes the statement.
	sqlite3_stmt* prepareRecordsQuery(const char* base_sql, FileFilter filter) const {
		std::string sql = base_sql;
		if (filter == FileFilter::OnlyExisting) { sql += " AND f.DateOfDeletion IS NULL"; }
		sqlite3_stmt* stmt = nullptr;
		if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
			dprintf(D_ERROR, "LibrarianClient: prepare failed: %s\n", sqlite3_errmsg(db));
			return nullptr;
		}
		return stmt;
	}

	// Step an already-prepared, already-bound statement to completion,
	// appending one LibrarianRecord per row: column 0 = Offset (int64),
	// column 1 = FileName (text), column 2 = FileId (int64). Shared row-processing for all
	// GetRecords* methods.
	void fetchRecordRows(sqlite3_stmt* stmt, std::vector<LibrarianRecord>& out) const {
		while (sqlite3_step(stmt) == SQLITE_ROW) {
			LibrarianRecord rec;
			rec.offset    = sqlite3_column_int64(stmt, 0);
			const char* fn = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
			rec.file_path = fn ? fn : "";
			rec.file_id   = sqlite3_column_int64(stmt, 2);
			time_t backup_time = -1;
			if (isHistoryBackup(rec.file_path.c_str(), &backup_time, history_base.c_str())) {
				rec.rotation_time = backup_time;
			}
			out.push_back(std::move(rec));
		}
	}
#endif // HAVE_SQLITE3_H
};

// ---- LibrarianClient public interface -----------------------------------

LibrarianClient::LibrarianClient() : m_impl(std::make_unique<Impl>()) {
#ifdef HAVE_SQLITE3_H
	if ( ! param_boolean("USING_LIBRARIAN", false)) { return; }

	std::string db_path;
	param(db_path, "LIBRARIAN_DATABASE");
	if (db_path.empty()) { return; }

	std::string history;
	param(history, "HISTORY");
	m_impl->history_base = condor_basename(history.c_str());

	if (sqlite3_open_v2(db_path.c_str(), &m_impl->db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
		dprintf(D_ERROR, "LibrarianClient: failed to open '%s': %s\n",
		        db_path.c_str(), sqlite3_errmsg(m_impl->db));
		std::ignore = sqlite3_close(m_impl->db);
		m_impl->db = nullptr;
		return;
	}

	sqlite3_stmt* stmt = nullptr;
	if (sqlite3_prepare_v2(m_impl->db, "PRAGMA user_version;", -1, &stmt, nullptr) == SQLITE_OK) {
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			m_impl->schema_version = sqlite3_column_int(stmt, 0);
		}
	} else {
		dprintf(D_ERROR, "LibrarianClient: failed to read schema version: %s\n", sqlite3_errmsg(m_impl->db));
	}
	std::ignore = sqlite3_finalize(stmt);
#endif
}

LibrarianClient::~LibrarianClient() = default;

void LibrarianClient::SetInterruptCheck([[maybe_unused]] std::function<bool()> should_stop) {
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return; }

	m_impl->should_stop = std::move(should_stop);
	if ( ! m_impl->should_stop) {
		sqlite3_progress_handler(m_impl->db, 0, nullptr, nullptr);
		return;
	}
	// A non-zero return makes the running query fail with SQLITE_INTERRUPT
	const int vm_steps_between_checks = 10000;
	sqlite3_progress_handler(m_impl->db, vm_steps_between_checks,
		[](void* impl) -> int { return static_cast<Impl*>(impl)->should_stop() ? 1 : 0; },
		m_impl.get());
#endif
}

bool LibrarianClient::IsTrackingFile([[maybe_unused]] const std::string& path) const {
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid() || path.empty()) { return false; }

	// The tracked (live) history file is not rotated and not deleted
	static const char* sql =
		"SELECT FileName, FileInode FROM Files"
		" WHERE DateOfDeletion IS NULL AND DateOfRotation IS NULL";
	sqlite3_stmt* stmt = nullptr;
	if (sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
		dprintf(D_ERROR, "LibrarianClient: prepare failed: %s\n", sqlite3_errmsg(m_impl->db));
		return false;
	}

	bool tracked = false;
	while ( ! tracked && sqlite3_step(stmt) == SQLITE_ROW) {
		const char* fn = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
		std::error_code ec;
		if ( ! fn || ! std::filesystem::equivalent(path, fn, ec) || ec) { continue; }

	#ifndef WIN32
		// The file at path must still be the one indexed: a file rotated since the
		// librarian's last update has a new inode. Inode 0 means none was recorded.
		const int64_t inode = sqlite3_column_int64(stmt, 1);
		struct stat st;
		if (inode != 0 && (stat(path.c_str(), &st) != 0 || static_cast<int64_t>(st.st_ino) != inode)) {
			dprintf(D_FULLDEBUG, "LibrarianClient: '%s' does not match indexed inode (rotated since last update?)\n",
			        path.c_str());
			continue;
		}
	#endif
		tracked = true;
	}
	std::ignore = sqlite3_finalize(stmt);
	return tracked;
#else
	return false;
#endif
}

bool LibrarianClient::IsValid() const {
#ifdef HAVE_SQLITE3_H
	return m_impl && m_impl->db != nullptr;
#else
	return false;
#endif
}

int LibrarianClient::SchemaVersion() const {
#ifdef HAVE_SQLITE3_H
	return IsValid() ? m_impl->schema_version : 0;
#else
	return 0;
#endif
}

int LibrarianClient::CountByCluster([[maybe_unused]] int cluster_id, [[maybe_unused]] FileFilter filter) const {
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return 0; }

	static const char* base_sql =
		"SELECT COUNT(*) FROM JobRecords jr"
		" JOIN Files f    ON jr.FileId    = f.FileId"
		" JOIN JobLists jl ON jr.JobListId = jl.JobListId"
		" WHERE jl.ClusterId = ?";
	const char* extra = (filter == FileFilter::OnlyExisting)
		? " AND f.DateOfDeletion IS NULL" : nullptr;
	return m_impl->countQuery(base_sql, extra, cluster_id);
#else
	return 0;
#endif
}

int LibrarianClient::CountByUser([[maybe_unused]] const std::string& username, [[maybe_unused]] FileFilter filter) const {
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return 0; }

	static const char* base_sql =
		"SELECT COUNT(*) FROM JobRecords jr"
		" JOIN Files f    ON jr.FileId    = f.FileId"
		" JOIN JobLists jl ON jr.JobListId = jl.JobListId"
		" JOIN Users u    ON jl.UserId    = u.UserId"
		" WHERE u.UserName = ? COLLATE NOCASE";
	const char* extra = (filter == FileFilter::OnlyExisting)
		? " AND f.DateOfDeletion IS NULL" : nullptr;
	return m_impl->countQueryText(base_sql, extra, username);
#else
	return 0;
#endif
}

std::vector<LibrarianRecord> LibrarianClient::GetRecords([[maybe_unused]] const std::vector<std::pair<int,int>>& job_ids,
                                                         [[maybe_unused]] FileFilter filter) const {
	std::vector<LibrarianRecord> results;
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return results; }

	static const char* base_sql =
		"SELECT jr.Offset, f.FileName, f.FileId FROM JobRecords jr"
		" JOIN Files f ON jr.FileId = f.FileId"
		" JOIN Jobs j  ON jr.JobId  = j.JobId"
		" WHERE j.ClusterId = ? AND j.ProcId = ?";

	sqlite3_stmt* stmt = m_impl->prepareRecordsQuery(base_sql, filter);
	if ( ! stmt) { return results; }

	for (const auto& [cluster, proc] : job_ids) {
		std::ignore = sqlite3_reset(stmt);
		std::ignore = sqlite3_bind_int(stmt, 1, cluster);
		std::ignore = sqlite3_bind_int(stmt, 2, proc);
		m_impl->fetchRecordRows(stmt, results);
	}
	std::ignore = sqlite3_finalize(stmt);
#endif
	return results;
}

std::vector<LibrarianRecord> LibrarianClient::GetRecordsByCluster([[maybe_unused]] int cluster_id,
                                                                   [[maybe_unused]] FileFilter filter) const {
	std::vector<LibrarianRecord> results;
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return results; }

	static const char* base_sql =
		"SELECT jr.Offset, f.FileName, f.FileId FROM JobRecords jr"
		" JOIN Files f    ON jr.FileId    = f.FileId"
		" JOIN JobLists jl ON jr.JobListId = jl.JobListId"
		" WHERE jl.ClusterId = ?";

	sqlite3_stmt* stmt = m_impl->prepareRecordsQuery(base_sql, filter);
	if ( ! stmt) { return results; }

	std::ignore = sqlite3_bind_int(stmt, 1, cluster_id);
	m_impl->fetchRecordRows(stmt, results);
	std::ignore = sqlite3_finalize(stmt);
#endif
	return results;
}

std::vector<LibrarianRecord> LibrarianClient::GetRecordsByUser([[maybe_unused]] const std::string& username,
                                                                [[maybe_unused]] FileFilter filter) const {
	std::vector<LibrarianRecord> results;
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return results; }

	static const char* base_sql =
		"SELECT jr.Offset, f.FileName, f.FileId FROM JobRecords jr"
		" JOIN Files f     ON jr.FileId    = f.FileId"
		" JOIN JobLists jl ON jr.JobListId = jl.JobListId"
		" JOIN Users u     ON jl.UserId    = u.UserId"
		" WHERE u.UserName = ? COLLATE NOCASE";

	sqlite3_stmt* stmt = m_impl->prepareRecordsQuery(base_sql, filter);
	if ( ! stmt) { return results; }

	std::ignore = sqlite3_bind_text(stmt, 1, username.c_str(), -1, SQLITE_STATIC);
	m_impl->fetchRecordRows(stmt, results);
	std::ignore = sqlite3_finalize(stmt);
#endif
	return results;
}

std::vector<LibrarianRecord> LibrarianClient::GetRecordsByDagId([[maybe_unused]] int dag_id,
                                                                 [[maybe_unused]] FileFilter filter) const {
	std::vector<LibrarianRecord> results;
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return results; }

	static const char* base_sql =
		"SELECT jr.Offset, f.FileName, f.FileId FROM JobRecords jr"
		" JOIN Files f ON jr.FileId = f.FileId"
		" WHERE jr.DAGManJobId = ?";

	sqlite3_stmt* stmt = m_impl->prepareRecordsQuery(base_sql, filter);
	if ( ! stmt) { return results; }

	std::ignore = sqlite3_bind_int(stmt, 1, dag_id);
	m_impl->fetchRecordRows(stmt, results);
	std::ignore = sqlite3_finalize(stmt);
#endif
	return results;
}

std::vector<LibrarianRecord> LibrarianClient::GetRecordsByBatchId([[maybe_unused]] const std::string& batch_id,
                                                                   [[maybe_unused]] FileFilter filter) const {
	std::vector<LibrarianRecord> results;
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return results; }

	static const char* base_sql =
		"SELECT jr.Offset, f.FileName, f.FileId FROM JobRecords jr"
		" JOIN Files f ON jr.FileId = f.FileId"
		" WHERE jr.JobBatchId = ?";

	sqlite3_stmt* stmt = m_impl->prepareRecordsQuery(base_sql, filter);
	if ( ! stmt) { return results; }

	std::ignore = sqlite3_bind_text(stmt, 1, batch_id.c_str(), -1, SQLITE_STATIC);
	m_impl->fetchRecordRows(stmt, results);
	std::ignore = sqlite3_finalize(stmt);
#endif
	return results;
}

std::vector<LibrarianRecord> LibrarianClient::GetRecordsByBatchName([[maybe_unused]] const std::string& batch_name,
                                                                     [[maybe_unused]] FileFilter filter) const {
	std::vector<LibrarianRecord> results;
#ifdef HAVE_SQLITE3_H
	if ( ! IsValid()) { return results; }

	static const char* base_sql =
		"SELECT jr.Offset, f.FileName, f.FileId FROM JobRecords jr"
		" JOIN Files f ON jr.FileId = f.FileId"
		" WHERE jr.JobBatchName = ?";

	sqlite3_stmt* stmt = m_impl->prepareRecordsQuery(base_sql, filter);
	if ( ! stmt) { return results; }

	std::ignore = sqlite3_bind_text(stmt, 1, batch_name.c_str(), -1, SQLITE_STATIC);
	m_impl->fetchRecordRows(stmt, results);
	std::ignore = sqlite3_finalize(stmt);
#endif
	return results;
}
