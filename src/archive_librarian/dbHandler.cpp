/**
 * @file dbHandler.cpp
 * @brief DBHandler class that manages all interactions with the SQLite database.
 *
 * Responsibilities:
 * - Insert job records and metadata into relevant tables.
 * - Maintain and cache job ID mappings for fast lookup.
 * - Track which parts of history files have been processed (via ArchiveFile).
 * - Provide rolling status metrics.
 */

#include "condor_common.h"
#include "condor_config.h"
#include "condor_debug.h"
#include "condor_attributes.h"
#include "to_string_si_units.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>
#include <tuple>

#include <sqlite3.h>

#ifndef _WIN32
    #include <sys/stat.h>
#endif

#include "dbHandler.h"
#include "SavedQueries.h"

namespace conf = LibrarianConfigOptions;
namespace fs   = std::filesystem;


#define ROLLBACK_AND_RETURN()\
    char* err; \
    if (sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, &err) != SQLITE_OK) { \
        dprintf(D_ERROR, "Error: Failed to rollback: %s\n", err); \
        sqlite3_free(err); \
    } \
    return false;


// -------------------------
// DBHandler Initialization / Teardown
// -------------------------

bool DBHandler::initialize() {
    jobIdCache_.setLimit(static_cast<size_t>(config[conf::i::DBMaxJobCacheSize]));

    if (sqlite3_open(config[conf::str::DBPath].c_str(), &db_) != SQLITE_OK) {
        std::string err = sqlite3_errmsg(db_);
        dprintf(D_ERROR, "Failed to open SQLite database: %s\n", err.c_str());
        std::ignore = sqlite3_close(db_);
        return false;
    }

    // Retry on lock contention instead of failing immediately. Normal reads/writes are
    // unaffected by this (WAL mode isolates readers from writers), but WAL checkpointing
    // (checkpointWAL()) and the VACUUM / incremental_vacuum below can still hit
    // SQLITE_BUSY against a lingering reader snapshot; this timeout matters most there.
    sqlite3_busy_timeout(db_, config[conf::i::DBBusyTimeoutMs]);

#ifndef _WIN32
    // Best effort set database file permissions (readable by all, writable by librarian).
    // Open with O_NOFOLLOW (safe_open_wrapper, no _follow) so that if the path has been
    // replaced with a symlink since sqlite3_open, the open fails rather than following it.
    const std::string& db_path = config[conf::str::DBPath];
    int fd = safe_open_wrapper(db_path.c_str(), O_RDONLY, 0);
    if (fd == -1) {
        dprintf(D_ERROR, "DBHandler::initialize: failed to open '%s' to set permissions: %s\n",
                db_path.c_str(), strerror(errno));
    } else {
        if (fchmod(fd, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH) == -1) {
            dprintf(D_ERROR, "DBHandler::initialize: failed to set permissions on '%s': %s\n",
                db_path.c_str(), strerror(errno));
        }
        close(fd);
    }
#endif

    char* errMsg = nullptr;
    int rc = 0;

    rc = sqlite3_exec(db_, "PRAGMA journal_mode=WAL;", nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to enable WAL journal mode: %s\n", errMsg ? errMsg : "Unknown");
        sqlite3_free(errMsg);
        return false;
    }

    rc = sqlite3_exec(db_, "PRAGMA foreign_keys = ON;", nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to enable foreign keys: %s\n", errMsg ? errMsg : "Unknown");
        sqlite3_free(errMsg);
        return false;
    }

    // Lets garbage collection actually shrink the file (see runGarbageCollection()).
    // The pragma below is a silent no-op on a database that already has rows and a
    // different auto_vacuum mode -- SQLite only lets auto_vacuum change take effect on
    // an empty database or immediately after a VACUUM. So detect the current mode and,
    // if it isn't already INCREMENTAL, do the one-time VACUUM ourselves.
    constexpr int AUTO_VACUUM_INCREMENTAL = 2;
    int currentAutoVacuum = -1;
    {
        sqlite3_stmt* avStmt = nullptr;
        if (sqlite3_prepare_v2(db_, "PRAGMA auto_vacuum;", -1, &avStmt, nullptr) == SQLITE_OK
                && sqlite3_step(avStmt) == SQLITE_ROW) {
            currentAutoVacuum = sqlite3_column_int(avStmt, 0);
        }
        sqlite3_finalize(avStmt);
    }

    if (currentAutoVacuum != AUTO_VACUUM_INCREMENTAL) {
        std::error_code spaceEc, sizeEc;
        auto space  = fs::space(fs::path(config[conf::str::DBPath]).parent_path(), spaceEc);
        auto dbSize = fs::file_size(config[conf::str::DBPath], sizeEc);
        if (sizeEc) dbSize = 0;
        // 1.1x: VACUUM's copy is never larger than dbSize; +10% covers temp overhead.
        if ( ! spaceEc && space.available < dbSize * 1.1) {
            dprintf(D_ERROR, "Not enough free disk space to convert database to incremental "
                    "auto-vacuum (need ~%s, have %s free). Leaving auto_vacuum as-is; "
                    "garbage collection will not shrink the file until this is resolved.\n",
                    to_string_byte_units(static_cast<filesize_t>(dbSize * 1.1)).c_str(),
                    to_string_byte_units(static_cast<filesize_t>(space.available)).c_str());
        } else {
            dprintf(D_ALWAYS, "auto_vacuum is not INCREMENTAL (mode %d); converting via a "
                    "one-time VACUUM. This may take a while for a large database.\n",
                    currentAutoVacuum);

            // Neither step here is fatal to startup on failure -- worst case we just
            // retry this conversion on the next restart, same as the insufficient-disk-
            // space case above. Blocking the whole daemon from starting over a one-time
            // maintenance operation (e.g. transient lock contention despite the busy
            // timeout, or a mid-VACUUM disk issue) would be worse than leaving auto_vacuum
            // as-is for now.
            rc = sqlite3_exec(db_, "PRAGMA auto_vacuum = INCREMENTAL;", nullptr, nullptr, &errMsg);
            if (rc != SQLITE_OK) {
                dprintf(D_ERROR, "Failed to set auto_vacuum pragma: %s. Leaving auto_vacuum as-is; "
                        "will retry on next restart.\n", errMsg ? errMsg : "Unknown");
                sqlite3_free(errMsg);
            } else {
                auto vacuumStart = std::chrono::steady_clock::now();
                rc = sqlite3_exec(db_, "VACUUM;", nullptr, nullptr, &errMsg);
                auto vacuumMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - vacuumStart).count();
                if (rc != SQLITE_OK) {
                    dprintf(D_ERROR, "One-time VACUUM to enable incremental auto-vacuum failed "
                            "after %lld ms: %s. Leaving auto_vacuum as-is; will retry on next "
                            "restart.\n", (long long)vacuumMs, errMsg ? errMsg : "Unknown");
                    sqlite3_free(errMsg);
                } else {
                    dprintf(D_ALWAYS, "Database converted to auto_vacuum=INCREMENTAL in %lld ms.\n",
                            (long long)vacuumMs);

                    // Belt-and-suspenders: re-assert WAL mode in case VACUUM reset it.
                    rc = sqlite3_exec(db_, "PRAGMA journal_mode=WAL;", nullptr, nullptr, &errMsg);
                    if (rc != SQLITE_OK) {
                        dprintf(D_ERROR, "Failed to re-enable WAL journal mode after VACUUM: %s\n",
                                errMsg ? errMsg : "Unknown");
                        sqlite3_free(errMsg);
                        return false;
                    }
                }
            }
        }
    }

    int version = getSchemaVersion();
    if (version == -1) {
        dprintf(D_ERROR, "Failed to get current schema version.\n");
        return false;
    }

    dprintf(D_ALWAYS, "Database Schema Version: %d\n", version);

    rc = sqlite3_exec(db_, "BEGIN IMMEDIATE TRANSACTION;", nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to begin transaction: %s\n", errMsg ? errMsg : "Unknown");
        sqlite3_free(errMsg);
        return false;
    }

    rc = sqlite3_exec(db_, SavedQueries::SCHEMA_SQL.c_str(), nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to initialize DB schema: %s\n", errMsg ? errMsg : "Unknown");
        sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    }

    // Older librarians wrote DateOfRotation = 0 (rather than leaving it NULL) for
    // files that were never rotated. Readers treat NULL as "not rotated", so normalize
    // any such rows. Idempotent, so it is safe to run on every startup.
    rc = sqlite3_exec(db_,
                      "UPDATE Files SET DateOfRotation = NULL"
                      " WHERE DateOfRotation = 0 AND DateOfDeletion IS NULL;",
                      nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to normalize unrotated Files.DateOfRotation: %s\n", errMsg ? errMsg : "Unknown");
        sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    } else if (int changed = sqlite3_changes(db_); changed > 0) {
        dprintf(D_ALWAYS, "Reset DateOfRotation from 0 to NULL for %d unrotated file(s).\n", changed);
    }

    constexpr int SCHEMA_VERSION = 4;

    if (version > SCHEMA_VERSION) {
        dprintf(D_ALWAYS, "Database schema version (%d) is newer than my version (%d).\n",
                version, SCHEMA_VERSION);
        ROLLBACK_AND_RETURN();
    } else if (version < SCHEMA_VERSION) {
        std::string version_stmt;
        formatstr(version_stmt, "PRAGMA user_version = %d;", SCHEMA_VERSION);
        switch (version) {
            case 1: {
                // v1→v2: FileName changed from basename to absolute path.
                // Prepend the archive directory to all existing basename entries.
                std::error_code migEc;
                std::string dir = (fs::absolute(fs::path(config[conf::str::ArchiveFile]).parent_path(), migEc)
                                   / "").string();
                if (migEc) {
                    dprintf(D_ERROR, "v1→v2 migration: could not resolve absolute archive dir: %s\n",
                            migEc.message().c_str());
                    ROLLBACK_AND_RETURN();
                }
                const char* migSql = "UPDATE Files SET FileName = ? || FileName;";
                sqlite3_stmt* migStmt = nullptr;
                if (sqlite3_prepare_v2(db_, migSql, -1, &migStmt, nullptr) != SQLITE_OK) {
                    dprintf(D_ERROR, "v1→v2 migration prepare failed: %s\n", sqlite3_errmsg(db_));
                    ROLLBACK_AND_RETURN();
                }
                std::ignore = sqlite3_bind_text(migStmt, 1, dir.c_str(), -1, SQLITE_TRANSIENT);
                if (sqlite3_step(migStmt) != SQLITE_DONE) {
                    dprintf(D_ERROR, "v1→v2 migration failed: %s\n", sqlite3_errmsg(db_));
                    std::ignore = sqlite3_finalize(migStmt);
                    ROLLBACK_AND_RETURN();
                }
                std::ignore = sqlite3_finalize(migStmt);
                dprintf(D_ALWAYS, "Database migrated from schema v1 to v2 (FileName → absolute path).\n");
                [[fallthrough]];
            }
            case 2: {
                // v2→v3: Add DAGManJobId, JobBatchId, JobBatchName to JobRecords.
                // Existing rows default to NULL (attributes may not have existed).
                const char* alters =
                    "ALTER TABLE JobRecords ADD COLUMN DAGManJobId INTEGER;"
                    "ALTER TABLE JobRecords ADD COLUMN JobBatchId TEXT;"
                    "ALTER TABLE JobRecords ADD COLUMN JobBatchName TEXT;";
                if (sqlite3_exec(db_, alters, nullptr, nullptr, &errMsg) != SQLITE_OK) {
                    dprintf(D_ERROR, "v2→v3 migration failed: %s\n", errMsg ? errMsg : "Unknown");
                    sqlite3_free(errMsg);
                    ROLLBACK_AND_RETURN();
                }
                dprintf(D_ALWAYS, "Database migrated from schema v2 to v3 (JobRecords DAG/batch columns).\n");
                [[fallthrough]];
            }
            case 3: {
                // v3→v4: Users.DateOfLastJob now records when GC removed a user's last
                // indexed job (NULL while the user still has jobs). The JobLists(UserId)
                // index is created by SCHEMA_SQL above. Backfill users that were already
                // orphaned by earlier GC passes so they become eligible for pruning.
                const char* backfill =
                    "UPDATE Users SET DateOfLastJob = strftime('%s','now')"
                    " WHERE DateOfLastJob IS NULL"
                    " AND NOT EXISTS (SELECT 1 FROM Jobs j WHERE j.UserId = Users.UserId)"
                    " AND NOT EXISTS (SELECT 1 FROM JobLists jl WHERE jl.UserId = Users.UserId);";
                if (sqlite3_exec(db_, backfill, nullptr, nullptr, &errMsg) != SQLITE_OK) {
                    dprintf(D_ERROR, "v3→v4 migration failed: %s\n", errMsg ? errMsg : "Unknown");
                    sqlite3_free(errMsg);
                    ROLLBACK_AND_RETURN();
                }
                dprintf(D_ALWAYS, "Database migrated from schema v3 to v4 (Users.DateOfLastJob tracking; "
                        "%d user(s) without indexed jobs timestamped).\n", sqlite3_changes(db_));
                [[fallthrough]];
            }
            default:
                if (sqlite3_exec(db_, version_stmt.c_str(), nullptr, nullptr, &errMsg) != SQLITE_OK) {
                    dprintf(D_ERROR, "Failed to set new schema version: %s\n", errMsg ? errMsg : "Unknown");
                    sqlite3_free(errMsg);
                    ROLLBACK_AND_RETURN();
                }
        }
    }

    rc = sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to commit schema transaction: %s\n", errMsg ? errMsg : "Unknown");
        sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    }

    const char* jobLookupSQL = "SELECT JobId, JobListId FROM Jobs WHERE ClusterId = ? AND ProcId = ?";
    if (sqlite3_prepare_v2(db_, jobLookupSQL, -1, &jobIdLookupStmt_, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare jobIdLookupStmt_: %s\n", sqlite3_errmsg(db_));
        jobIdLookupStmt_ = nullptr;
    }

    const char* userInsertSQL = "INSERT OR IGNORE INTO Users (UserName) VALUES (?)";
    if (sqlite3_prepare_v2(db_, userInsertSQL, -1, &userInsertStmt_, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare userInsertStmt: %s\n", sqlite3_errmsg(db_));
        userInsertStmt_ = nullptr;
    }

    const char* userLookupSQL = "SELECT UserId FROM Users WHERE UserName = ?";
    if (sqlite3_prepare_v2(db_, userLookupSQL, -1, &userSelectStmt_, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare userSelectStmt: %s\n", sqlite3_errmsg(db_));
        userSelectStmt_ = nullptr;
    }

    if (sqlite3_prepare_v2(db_, SavedQueries::USER_CLEAR_LAST_JOB_SQL.c_str(), -1, &userClearLastJobStmt_, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare userClearLastJobStmt: %s\n", sqlite3_errmsg(db_));
        userClearLastJobStmt_ = nullptr;
    }

    const char* jobListInsertSQL = "INSERT OR IGNORE INTO JobLists (ClusterId, UserId) VALUES (?, ?)";
    if (sqlite3_prepare_v2(db_, jobListInsertSQL, -1, &jobListInsertStmt_, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare jobListInsertStmt: %s\n", sqlite3_errmsg(db_));
        jobListInsertStmt_ = nullptr;
    }

    const char* jobListLookupSQL = "SELECT JobListId FROM JobLists WHERE ClusterId = ? AND UserId = ?";
    if (sqlite3_prepare_v2(db_, jobListLookupSQL, -1, &jobListSelectStmt_, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare jobListSelectStmt: %s\n", sqlite3_errmsg(db_));
        jobListSelectStmt_ = nullptr;
    }

    const char* jobInsertSQL =
        "INSERT OR IGNORE INTO Jobs (ClusterId, ProcId, UserId, JobListId, TimeOfCreation) "
        "VALUES (?, ?, ?, ?, ?)";
    if (sqlite3_prepare_v2(db_, jobInsertSQL, -1, &jobInsertStmt_, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare jobInsertStmt: %s\n", sqlite3_errmsg(db_));
        jobInsertStmt_ = nullptr;
    }

    const char* jobSelectSQL = "SELECT JobId FROM Jobs WHERE ClusterId = ? AND ProcId = ?";
    if (sqlite3_prepare_v2(db_, jobSelectSQL, -1, &jobSelectStmt_, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare jobSelectStmt: %s\n", sqlite3_errmsg(db_));
        jobSelectStmt_ = nullptr;
    }

    return true;
}

DBHandler::~DBHandler() {
    if (jobIdLookupStmt_)   { std::ignore = sqlite3_finalize(jobIdLookupStmt_);    jobIdLookupStmt_   = nullptr; }
    if (userInsertStmt_)    { std::ignore = sqlite3_finalize(userInsertStmt_);     userInsertStmt_    = nullptr; }
    if (userSelectStmt_)    { std::ignore = sqlite3_finalize(userSelectStmt_);     userSelectStmt_    = nullptr; }
    if (userClearLastJobStmt_) { std::ignore = sqlite3_finalize(userClearLastJobStmt_); userClearLastJobStmt_ = nullptr; }
    if (jobListInsertStmt_) { std::ignore = sqlite3_finalize(jobListInsertStmt_);  jobListInsertStmt_ = nullptr; }
    if (jobListSelectStmt_) { std::ignore = sqlite3_finalize(jobListSelectStmt_);  jobListSelectStmt_ = nullptr; }
    if (jobInsertStmt_)     { std::ignore = sqlite3_finalize(jobInsertStmt_);      jobInsertStmt_     = nullptr; }
    if (jobSelectStmt_)     { std::ignore = sqlite3_finalize(jobSelectStmt_);      jobSelectStmt_     = nullptr; }

    if (db_) {
        int rc = sqlite3_close(db_);
        if (rc != SQLITE_OK) {
            dprintf(D_ERROR, "Failed to close db: %s\n", sqlite3_errmsg(db_));
        }
        db_ = nullptr;
    }
}

bool DBHandler::testDatabaseConnection() {
    if ( ! db_) {
        dprintf(D_ERROR, "Database handle is null\n");
        return false;
    }
    int result = sqlite3_exec(db_, "SELECT 1;", nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) {
        dprintf(D_ERROR, "Basic query failed: %s\n", sqlite3_errmsg(db_));
        return false;
    }
    return true;
}

bool DBHandler::verifyDatabaseSchema(const std::string& schemaSQL) {
    std::string searchStr = "CREATE TABLE";
    int expectedTableCount = 0;
    size_t pos = 0;
    while ((pos = schemaSQL.find(searchStr, pos)) != std::string::npos) {
        expectedTableCount++;
        pos += searchStr.length();
    }
    if (expectedTableCount == 0) {
        dprintf(D_ERROR, "No CREATE TABLE statements found in schema SQL\n");
        return false;
    }

    const char* countTablesQuery = R"(
        SELECT COUNT(*) FROM sqlite_master
        WHERE type='table' AND name NOT LIKE 'sqlite_%';
    )";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, countTablesQuery, -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Table count prepare failed: %s\n", sqlite3_errmsg(db_));
        return false;
    }
    int actualTableCount = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        actualTableCount = sqlite3_column_int(stmt, 0);
    }
    std::ignore = sqlite3_finalize(stmt);

    if (actualTableCount != expectedTableCount) {
        dprintf(D_ERROR, "Table count mismatch. Expected: %d, Found: %d\n",
                expectedTableCount, actualTableCount);
        return false;
    }
    return true;
}

int DBHandler::getSchemaVersion() {
    if ( ! db_) {
        dprintf(D_ERROR, "Database connection is not created.\n");
        return -1;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "PRAGMA user_version;", -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare version query: %s\n", sqlite3_errmsg(db_));
        return -1;
    }
    int version = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        version = sqlite3_column_int(stmt, 0);
    }
    std::ignore = sqlite3_finalize(stmt);
    return version;
}


// -------------------------
// JobRecord Insertion
// -------------------------

std::pair<int, int> DBHandler::jobIdLookup(int clusterId, int procId) {
    std::pair<int, int> key = {clusterId, procId};

    if (jobIdCache_.contains(key)) {
        return jobIdCache_[key];
    }

    if ( ! jobIdLookupStmt_) {
        dprintf(D_ERROR, "No prepared job id lookup statement\n");
        return {-1, -1};
    }

    std::ignore = sqlite3_reset(jobIdLookupStmt_);
    std::ignore = sqlite3_clear_bindings(jobIdLookupStmt_);
    std::ignore = sqlite3_bind_int(jobIdLookupStmt_, 1, clusterId);
    std::ignore = sqlite3_bind_int(jobIdLookupStmt_, 2, procId);

    int rc = sqlite3_step(jobIdLookupStmt_);
    if (rc == SQLITE_ROW) {
        int jobId     = sqlite3_column_int(jobIdLookupStmt_, 0);
        int jobListId = sqlite3_column_int(jobIdLookupStmt_, 1);
        jobIdCache_.insert(key, {jobId, jobListId});
        return {jobId, jobListId};
    }

    if (rc != SQLITE_DONE) {
        dprintf(D_ERROR, "sqlite3_step failed for ClusterId=%d, ProcId=%d: %s\n",
                clusterId, procId, sqlite3_errmsg(db_));
    }
    return {-1, -1};
}

static int getOrInsertIdPrepared(
    sqlite3_stmt* insertStmt,
    sqlite3_stmt* selectStmt,
    std::function<void(sqlite3_stmt*)> bindInsert,
    std::function<void(sqlite3_stmt*)> bindSelect,
    std::function<int(sqlite3_stmt*)>  extractId)
{
    int id = -1;

    bindSelect(selectStmt);
    int rc = sqlite3_step(selectStmt);
    if (rc == SQLITE_ROW) {
        id = extractId(selectStmt);
        std::ignore = sqlite3_reset(selectStmt);
        std::ignore = sqlite3_clear_bindings(selectStmt);
        return id;
    } else if (rc != SQLITE_DONE) {
        dprintf(D_ERROR, "Select failed: %s\n", sqlite3_errmsg(sqlite3_db_handle(selectStmt)));
        std::ignore = sqlite3_reset(selectStmt);
        std::ignore = sqlite3_clear_bindings(selectStmt);
        return -1;
    }
    std::ignore = sqlite3_reset(selectStmt);
    std::ignore = sqlite3_clear_bindings(selectStmt);

    bindInsert(insertStmt);
    rc = sqlite3_step(insertStmt);
    if (rc == SQLITE_DONE) {
        id = static_cast<int>(sqlite3_last_insert_rowid(sqlite3_db_handle(insertStmt)));
    } else if (rc == SQLITE_CONSTRAINT) {
        std::ignore = sqlite3_reset(insertStmt);
        std::ignore = sqlite3_clear_bindings(insertStmt);
        bindSelect(selectStmt);
        rc = sqlite3_step(selectStmt);
        if (rc == SQLITE_ROW) {
            id = extractId(selectStmt);
        } else {
            dprintf(D_ERROR, "Race condition SELECT fallback failed: %s\n",
                    sqlite3_errmsg(sqlite3_db_handle(selectStmt)));
        }
        std::ignore = sqlite3_reset(selectStmt);
        std::ignore = sqlite3_clear_bindings(selectStmt);
    } else {
        dprintf(D_ERROR, "Insert failed: %s\n", sqlite3_errmsg(sqlite3_db_handle(insertStmt)));
    }

    std::ignore = sqlite3_reset(insertStmt);
    std::ignore = sqlite3_clear_bindings(insertStmt);
    return id;
}

bool DBHandler::insertUnseenJob(const std::string& owner, int clusterId, int procId, int64_t timeOfCreation) {
    int userId = getOrInsertIdPrepared(
        userInsertStmt_, userSelectStmt_,
        [&](sqlite3_stmt* s) { std::ignore = sqlite3_bind_text(s, 1, owner.c_str(), -1, SQLITE_TRANSIENT); },
        [&](sqlite3_stmt* s) { std::ignore = sqlite3_bind_text(s, 1, owner.c_str(), -1, SQLITE_TRANSIENT); },
        [](sqlite3_stmt* s)  { return sqlite3_column_int(s, 0); }
    );
    if (userId == -1) {
        dprintf(D_ERROR, "Failed to insert/lookup user: %s\n", owner.c_str());
        return false;
    }

    // User has an indexed job again: clear any GC-set DateOfLastJob so they aren't pruned.
    // Non-fatal on failure; the GC prune query independently refuses to delete users with jobs.
    if (userClearLastJobStmt_) {
        std::ignore = sqlite3_bind_int(userClearLastJobStmt_, 1, userId);
        if (sqlite3_step(userClearLastJobStmt_) != SQLITE_DONE) {
            dprintf(D_ERROR, "Failed to clear DateOfLastJob for user %s: %s\n",
                    owner.c_str(), sqlite3_errmsg(db_));
        }
        std::ignore = sqlite3_reset(userClearLastJobStmt_);
        std::ignore = sqlite3_clear_bindings(userClearLastJobStmt_);
    }

    int jobListId = getOrInsertIdPrepared(
        jobListInsertStmt_, jobListSelectStmt_,
        [&](sqlite3_stmt* s) {
            std::ignore = sqlite3_bind_int(s, 1, clusterId);
            std::ignore = sqlite3_bind_int(s, 2, userId);
        },
        [&](sqlite3_stmt* s) {
            std::ignore = sqlite3_bind_int(s, 1, clusterId);
            std::ignore = sqlite3_bind_int(s, 2, userId);
        },
        [](sqlite3_stmt* s)  { return sqlite3_column_int(s, 0); }
    );
    if (jobListId == -1) {
        dprintf(D_ERROR, "Failed to insert/lookup jobListId for {cluster, user}: {%d, %d}\n",
                clusterId, userId);
        return false;
    }

    int jobId = getOrInsertIdPrepared(
        jobInsertStmt_, jobSelectStmt_,
        [&](sqlite3_stmt* s) {
            std::ignore = sqlite3_bind_int(s, 1, clusterId);
            std::ignore = sqlite3_bind_int(s, 2, procId);
            std::ignore = sqlite3_bind_int(s, 3, userId);
            std::ignore = sqlite3_bind_int(s, 4, jobListId);
            std::ignore = sqlite3_bind_int64(s, 5, timeOfCreation);
        },
        [&](sqlite3_stmt* s) {
            std::ignore = sqlite3_bind_int(s, 1, clusterId);
            std::ignore = sqlite3_bind_int(s, 2, procId);
        },
        [](sqlite3_stmt* s) { return sqlite3_column_int(s, 0); }
    );
    if (jobId == -1) {
        dprintf(D_ERROR, "Failed to insert/lookup jobId for {cluster, proc}: {%d, %d}\n",
                clusterId, procId);
        return false;
    }

    jobIdCache_.insert({clusterId, procId}, {jobId, jobListId});
    return true;
}

bool DBHandler::batchInsertJobRecords(const std::vector<ArchiveRecord>& records, long fileId) {
    if (records.empty()) {
        dprintf(D_FULLDEBUG, "No records to batch insert\n");
        return false;
    }

    const char* sql = R"(
        INSERT INTO JobRecords (Offset, CompletionDate, JobId, FileId, JobListId,
                                DAGManJobId, JobBatchId, JobBatchName)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?);
    )";

    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare JobRecords insert: %s\n", sqlite3_errmsg(db_));
        return false;
    }

    for (const auto& rec : records) {
        int clusterId = 0, procId = 0;
        long completionDate = 0;
        std::string owner;
        rec.Banner().LookupInteger(ATTR_CLUSTER_ID, clusterId);
        rec.Banner().LookupInteger(ATTR_PROC_ID, procId);
        rec.Banner().LookupInteger(ATTR_COMPLETION_DATE, completionDate);
        rec.Banner().LookupString(ATTR_OWNER, owner);
        int64_t offset = rec.GetRecordOffset();

        int jobId, jobListId;
        std::tie(jobId, jobListId) = jobIdLookup(clusterId, procId);

        if (jobId == -1) {
            if ( ! insertUnseenJob(owner, clusterId, procId, completionDate)) {
                dprintf(D_ERROR, "Failed to create job info for %d.%d\n", clusterId, procId);
                sqlite3_finalize(stmt);
                return false;
            }
            std::tie(jobId, jobListId) = jobIdLookup(clusterId, procId);
        }

        std::ignore = sqlite3_bind_int64(stmt, 1, offset);
        std::ignore = sqlite3_bind_int64(stmt, 2, completionDate);
        std::ignore = sqlite3_bind_int(stmt,  3, jobId);
        std::ignore = sqlite3_bind_int64(stmt, 4, fileId);
        std::ignore = sqlite3_bind_int(stmt,  5, jobListId);

        std::unique_ptr<ClassAd> ad(rec.GetAd());
        int dagmanJobId = 0;
        std::string jobBatchId, jobBatchName;

        if (ad && ad->LookupInteger(ATTR_DAGMAN_JOB_ID, dagmanJobId)) {
            std::ignore = sqlite3_bind_int(stmt, 6, dagmanJobId);
        } else {
            std::ignore = sqlite3_bind_null(stmt, 6);
        }

        if (ad && ad->LookupString(ATTR_JOB_BATCH_ID, jobBatchId)) {
            std::ignore = sqlite3_bind_text(stmt, 7, jobBatchId.c_str(), -1, SQLITE_TRANSIENT);
        } else {
            std::ignore = sqlite3_bind_null(stmt, 7);
        }

        if (ad && ad->LookupString(ATTR_JOB_BATCH_NAME, jobBatchName)) {
            std::ignore = sqlite3_bind_text(stmt, 8, jobBatchName.c_str(), -1, SQLITE_TRANSIENT);
        } else {
            std::ignore = sqlite3_bind_null(stmt, 8);
        }

        rc = sqlite3_step(stmt);
        if (rc != SQLITE_DONE) {
            dprintf(D_ERROR, "Failed to insert record at offset %lld for %d.%d: %s\n",
                    (long long)offset, clusterId, procId, sqlite3_errmsg(db_));
        }

        std::ignore = sqlite3_reset(stmt);
        std::ignore = sqlite3_clear_bindings(stmt);
    }

    std::ignore = sqlite3_finalize(stmt);
    return true;
}

// Converts a rotation timestamp string ("YYYYMMDDTHHMMSS") to a Unix timestamp.
static int64_t convertRotationStringToTimestamp(const std::string& rotationStr) {
    if (rotationStr.empty()) return 0;
    std::tm tm = {};
    std::istringstream ss(rotationStr);
    ss >> std::get_time(&tm, "%Y%m%dT%H%M%S");
    tm.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&tm));
}

/**
 * Inserts ArchiveRecords and updates the File table offset atomically.
 */
bool DBHandler::insertJobFileRecords(const std::vector<ArchiveRecord>& records, const ArchiveFile& info) {
    char* errMsg = nullptr;
    int result = sqlite3_exec(db_, "BEGIN TRANSACTION;", nullptr, nullptr, &errMsg);
    if (result != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to begin transaction for job file records insertion: %s\n", errMsg);
        sqlite3_free(errMsg);
        return false;
    }

    if ( ! batchInsertJobRecords(records, info.id)) { ROLLBACK_AND_RETURN(); }

    std::string updateFilesSql;
    if ( ! info.rotation_time.empty()) {
        updateFilesSql = "UPDATE Files SET LastOffset = ?, DateOfRotation = ?, FullyRead = ?, "
                         "AvgRecordSize = ?, RecordsRead = ? WHERE FileId = ?;";
    } else {
        updateFilesSql = "UPDATE Files SET LastOffset = ?, FullyRead = ?, "
                         "AvgRecordSize = ?, RecordsRead = ? WHERE FileId = ?;";
    }

    sqlite3_stmt* stmt = nullptr;
    result = sqlite3_prepare_v2(db_, updateFilesSql.c_str(), -1, &stmt, nullptr);
    if (result != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare Files update statement: %s\n", sqlite3_errmsg(db_));
        ROLLBACK_AND_RETURN();
    }

    sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(info.last_offset));

    if ( ! info.rotation_time.empty()) {
        int64_t rotationTimestamp = convertRotationStringToTimestamp(info.rotation_time);
        std::ignore = sqlite3_bind_int64(stmt,  2, rotationTimestamp);
        std::ignore = sqlite3_bind_int(stmt,    3, info.fully_read ? 1 : 0);
        std::ignore = sqlite3_bind_double(stmt, 4, info.avg_record_size);
        std::ignore = sqlite3_bind_int64(stmt,  5, info.records_read);
        std::ignore = sqlite3_bind_int64(stmt,  6, info.id);
    } else {
        std::ignore = sqlite3_bind_int(stmt,    2, info.fully_read ? 1 : 0);
        std::ignore = sqlite3_bind_double(stmt, 3, info.avg_record_size);
        std::ignore = sqlite3_bind_int64(stmt,  4, info.records_read);
        std::ignore = sqlite3_bind_int64(stmt,  5, info.id);
    }

    result = sqlite3_step(stmt);
    std::ignore = sqlite3_finalize(stmt);

    if (result != SQLITE_DONE) {
        dprintf(D_ERROR, "Failed to update Files table for FileId %" PRId64 ": %s\n",
                info.id, sqlite3_errmsg(db_));
        ROLLBACK_AND_RETURN();
    }

    result = sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to commit transaction: %s\n", sqlite3_errmsg(db_));
        ROLLBACK_AND_RETURN();
    }

    return true;
}


// -------------------------
// File Info Insertion / Update
// -------------------------

/**
 * Inserts a new file row (INSERT OR IGNORE) then reads back FileId and LastOffset.
 * Populates info.id and info.last_offset on return.
 */
void DBHandler::writeFileInfo(ArchiveFile& info) {
    const char* insertSql = R"(
        INSERT OR IGNORE INTO Files(FileName, FileInode, FileHash, LastOffset, AvgRecordSize, RecordsRead)
        VALUES (?, ?, ?, ?, ?, ?)
    )";

    sqlite3_stmt* insertStmt = nullptr;
    if (sqlite3_prepare_v2(db_, insertSql, -1, &insertStmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare insert statement: %s\n", sqlite3_errmsg(db_));
        return;
    }

    std::ignore = sqlite3_bind_text(insertStmt,   1, info.filename.c_str(), -1, SQLITE_TRANSIENT);
    std::ignore = sqlite3_bind_int64(insertStmt,  2, info.inode);
    std::ignore = sqlite3_bind_text(insertStmt,   3, info.hash.c_str(), -1, SQLITE_TRANSIENT);
    std::ignore = sqlite3_bind_int64(insertStmt,  4, info.last_offset);
    std::ignore = sqlite3_bind_double(insertStmt, 5, info.avg_record_size);
    std::ignore = sqlite3_bind_int64(insertStmt,  6, info.records_read);

    if (sqlite3_step(insertStmt) != SQLITE_DONE) {
        dprintf(D_ERROR, "Insert (or ignore) failed: %s\n", sqlite3_errmsg(db_));
        std::ignore = sqlite3_finalize(insertStmt);
        return;
    }
    std::ignore = sqlite3_finalize(insertStmt);

    const char* selectSql = R"(
        SELECT FileId, LastOffset, AvgRecordSize, RecordsRead FROM Files WHERE FileInode = ? AND FileHash = ?
    )";

    sqlite3_stmt* selectStmt = nullptr;
    if (sqlite3_prepare_v2(db_, selectSql, -1, &selectStmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare select statement: %s\n", sqlite3_errmsg(db_));
        return;
    }

    std::ignore = sqlite3_bind_int64(selectStmt, 1, info.inode);
    std::ignore = sqlite3_bind_text(selectStmt,  2, info.hash.c_str(), -1, SQLITE_TRANSIENT);

    if (sqlite3_step(selectStmt) == SQLITE_ROW) {
        info.id              = sqlite3_column_int(selectStmt, 0);
        info.last_offset     = sqlite3_column_int64(selectStmt, 1);
        info.avg_record_size = sqlite3_column_double(selectStmt, 2);
        info.records_read    = sqlite3_column_int64(selectStmt, 3);
    } else {
        dprintf(D_ERROR, "Failed to fetch FileId/LastOffset after insert/ignore.\n");
    }
    std::ignore = sqlite3_finalize(selectStmt);
}

/**
 * Updates an existing file row — filename, rotation timestamp, offset, and fully_read —
 * keyed by FileId so the update succeeds even after a filename change.
 */
void DBHandler::updateFileInfo(const ArchiveFile& info) {
    const char* updateSQL = R"(
        UPDATE Files
        SET FileName = ?, DateOfRotation = ?, LastOffset = ?, FullyRead = ?,
            AvgRecordSize = ?, RecordsRead = ?
        WHERE FileId = ?
    )";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, updateSQL, -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare update statement: %s\n", sqlite3_errmsg(db_));
        return;
    }

    std::ignore = sqlite3_bind_text(stmt,   1, info.filename.c_str(), -1, SQLITE_TRANSIENT);
    // DateOfRotation stays NULL until the file is actually rotated
    if (info.rotation_time.empty()) {
        std::ignore = sqlite3_bind_null(stmt, 2);
    } else {
        std::ignore = sqlite3_bind_int64(stmt, 2, convertRotationStringToTimestamp(info.rotation_time));
    }
    std::ignore = sqlite3_bind_int64(stmt,  3, info.last_offset);
    std::ignore = sqlite3_bind_int(stmt,    4, info.fully_read ? 1 : 0);
    std::ignore = sqlite3_bind_double(stmt, 5, info.avg_record_size);
    std::ignore = sqlite3_bind_int64(stmt,  6, info.records_read);
    std::ignore = sqlite3_bind_int64(stmt,  7, info.id);

    if (sqlite3_step(stmt) != SQLITE_DONE) {
        dprintf(D_ERROR, "Failed to update file info for FileId %" PRId64 " (%s): %s\n",
                info.id, info.filename.c_str(), sqlite3_errmsg(db_));
    }
    std::ignore = sqlite3_finalize(stmt);
}


void DBHandler::markFileDeleted(long fileId, int64_t deletionTime) {
    const char* sql = "UPDATE Files SET DateOfDeletion = ? WHERE FileId = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "markFileDeleted: prepare failed: %s\n", sqlite3_errmsg(db_));
        return;
    }
    std::ignore = sqlite3_bind_int64(stmt, 1, deletionTime);
    std::ignore = sqlite3_bind_int64(stmt, 2, fileId);
    if (sqlite3_step(stmt) != SQLITE_DONE) {
        dprintf(D_ERROR, "markFileDeleted: update failed for FileId %ld: %s\n",
                fileId, sqlite3_errmsg(db_));
    }
    std::ignore = sqlite3_finalize(stmt);
}


// -------------------------
// Status Tracking
// -------------------------

bool DBHandler::writeStatusAndData(const Status& status, const StatusData& statusData, bool rotateStatusData) {
    const char* statusSql = R"(
        INSERT INTO Status (
            TimeOfUpdate,
            FileIdLastRead,
            FileOffsetLastRead,
            TotalRecordsRead,
            DurationMs,
            JobBacklogEstimate,
            HitMaxIngestLimit,
            GarbageCollectionRun,
            RecordsLostOnInsertFailure
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);
    )";

    const char* statusDataSql = R"(
        INSERT OR REPLACE INTO StatusData (
            StatusDataId,
            AvgAdsIngestedPerCycle,
            AvgIngestDurationMs,
            MeanIngestHz,
            MeanArrivalHz,
            MeanBacklogEstimate,
            TotalCycles,
            TotalAdsIngested,
            TotalRecordsLost,
            HitMaxIngestLimitRate,
            LastRunLeftBacklog,
            TimeOfLastUpdate
        ) VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )";

    char* errMsg = nullptr;
    if (sqlite3_exec(db_, "BEGIN TRANSACTION;", nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to begin transaction: %s\n", errMsg);
        sqlite3_free(errMsg);
        return false;
    }

    if (rotateStatusData) {
        // Evict any existing previous snapshot, then promote the active row (1) to previous (2).
        const char* evictSql = "DELETE FROM StatusData WHERE StatusDataId = 2;";
        const char* promoteSql = "UPDATE StatusData SET StatusDataId = 2 WHERE StatusDataId = 1;";
        if (sqlite3_exec(db_, evictSql, nullptr, nullptr, &errMsg) != SQLITE_OK) {
            dprintf(D_ERROR, "Failed to evict previous StatusData snapshot: %s\n", errMsg);
            sqlite3_free(errMsg);
            ROLLBACK_AND_RETURN();
        }
        if (sqlite3_exec(db_, promoteSql, nullptr, nullptr, &errMsg) != SQLITE_OK) {
            dprintf(D_ERROR, "Failed to promote StatusData row to previous slot: %s\n", errMsg);
            sqlite3_free(errMsg);
            ROLLBACK_AND_RETURN();
        }
        dprintf(D_STATUS, "StatusData rotated: previous data preserved in row 2, row 1 will hold reset data.\n");
    }

    sqlite3_stmt* stmt = nullptr;
    bool success = false;

    if (sqlite3_prepare_v2(db_, statusSql, -1, &stmt, nullptr) == SQLITE_OK) {
        std::ignore = sqlite3_bind_int64(stmt, 1, status.update_time);
        std::ignore = sqlite3_bind_int64(stmt, 2, status.last_file_id);
        std::ignore = sqlite3_bind_int64(stmt, 3, status.last_file_offset);
        std::ignore = sqlite3_bind_int64(stmt, 4, status.records_processed);
        std::ignore = sqlite3_bind_int64(stmt, 5, status.duration_ms);
        std::ignore = sqlite3_bind_int64(stmt, 6, status.backlog_estimate);
        std::ignore = sqlite3_bind_int(stmt,   7, status.hit_ingest_limit    ? 1 : 0);
        std::ignore = sqlite3_bind_int(stmt,   8, status.ran_garbage_collect ? 1 : 0);
        std::ignore = sqlite3_bind_int64(stmt, 9, status.records_lost);

        if (sqlite3_step(stmt) != SQLITE_DONE) {
            dprintf(D_ERROR, "Failed to insert into Status: %s\n", sqlite3_errmsg(db_));
        } else {
            success = true;
        }
    } else {
        dprintf(D_ERROR, "Failed to prepare Status insert: %s\n", sqlite3_errmsg(db_));
    }
    std::ignore = sqlite3_finalize(stmt);

    if (success) {
        if (sqlite3_prepare_v2(db_, statusDataSql, -1, &stmt, nullptr) == SQLITE_OK) {
            int idx = 1;
            std::ignore = sqlite3_bind_double(stmt, idx++, statusData.AvgAdsIngestedPerCycle);
            std::ignore = sqlite3_bind_double(stmt, idx++, statusData.AvgIngestDurationMs);
            std::ignore = sqlite3_bind_double(stmt, idx++, statusData.MeanIngestHz);
            std::ignore = sqlite3_bind_double(stmt, idx++, statusData.MeanArrivalHz);
            std::ignore = sqlite3_bind_double(stmt, idx++, statusData.MeanBacklogEstimate);
            std::ignore = sqlite3_bind_int64(stmt,  idx++, statusData.TotalCycles);
            std::ignore = sqlite3_bind_int64(stmt,  idx++, statusData.TotalAdsIngested);
            std::ignore = sqlite3_bind_int64(stmt,  idx++, statusData.TotalRecordsLost);
            std::ignore = sqlite3_bind_double(stmt, idx++, statusData.HitMaxIngestLimitRate);
            std::ignore = sqlite3_bind_int(stmt,    idx++, statusData.LastRunLeftBacklog ? 1 : 0);
            std::ignore = sqlite3_bind_int64(stmt,  idx++, statusData.TimeOfLastUpdate);

            if (sqlite3_step(stmt) != SQLITE_DONE) {
                dprintf(D_ERROR, "Failed to insert/update StatusData: %s\n", sqlite3_errmsg(db_));
                success = false;
            }
        } else {
            dprintf(D_ERROR, "Failed to prepare StatusData insert/update: %s\n", sqlite3_errmsg(db_));
            success = false;
        }
        std::ignore = sqlite3_finalize(stmt);
    }

    if (success) {
        pruneStatusTable(config[conf::i::StatusRetentionSeconds]);
        if (sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, &errMsg) != SQLITE_OK) {
            dprintf(D_ERROR, "Failed to commit transaction: %s\n", errMsg);
            sqlite3_free(errMsg);
            return false;
        }
        return true;
    } else {
        ROLLBACK_AND_RETURN();
    }
}

void DBHandler::pruneStatusTable(int64_t retentionSeconds) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, SavedQueries::PRUNE_STATUS_SQL.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "pruneStatusTable: prepare failed: %s\n", sqlite3_errmsg(db_));
        return;
    }
    std::ignore = sqlite3_bind_int64(stmt, 1, retentionSeconds);
    if (sqlite3_step(stmt) != SQLITE_DONE) {
        dprintf(D_ERROR, "pruneStatusTable: delete failed: %s\n", sqlite3_errmsg(db_));
    }
    std::ignore = sqlite3_finalize(stmt);
}

bool DBHandler::checkpointWAL() {
    if ( ! db_) return false;
    int nLog = 0, nCkpt = 0;
    int rc = sqlite3_wal_checkpoint_v2(db_, nullptr, SQLITE_CHECKPOINT_RESTART, &nLog, &nCkpt);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "WAL checkpoint failed: %s\n", sqlite3_errmsg(db_));
        return false;
    }
    dprintf(D_FULLDEBUG, "WAL checkpoint (RESTART) completed: %d/%d frames checkpointed.\n", nCkpt, nLog);
    return true;
}

/**
 * Recovers in-memory state from the database after a daemon restart.
 * Populates archiveFiles (keyed by absolute FileName from the DB) and statusData.
 */
bool DBHandler::maybeRecoverStatusAndFiles(std::map<std::string, ArchiveFile>& archiveFiles,
                                           StatusData& statusData)
{
    const char* checkSql = "SELECT COUNT(*) FROM (SELECT 1 FROM Files LIMIT 1);";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(db_, checkSql, -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to check database emptiness\n");
        return false;
    }
    if (sqlite3_step(stmt) != SQLITE_ROW) {
        dprintf(D_ERROR, "Failed to query database: %s\n", sqlite3_errmsg(db_));
        sqlite3_finalize(stmt);
        return false;
    }
    int count = sqlite3_column_int(stmt, 0);
    std::ignore = sqlite3_finalize(stmt);

    if (count == 0) {
        dprintf(D_FULLDEBUG, "No existing data found; skipping recovery.\n");
        return false;
    }

    char* errMsg = nullptr;
    int rc = sqlite3_exec(db_, "BEGIN;", nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to begin recovery transaction: %s\n", errMsg ? errMsg : "unknown");
        if (errMsg) sqlite3_free(errMsg);
        return false;
    }

    // 1. Recover StatusData
    const char* statusDataSql =
        "SELECT AvgAdsIngestedPerCycle, AvgIngestDurationMs, MeanIngestHz, MeanArrivalHz, "
        "MeanBacklogEstimate, TotalCycles, TotalAdsIngested, TotalRecordsLost, HitMaxIngestLimitRate, "
        "LastRunLeftBacklog, TimeOfLastUpdate FROM StatusData WHERE StatusDataId = 1;";

    sqlite3_stmt* stmtSD = nullptr;
    rc = sqlite3_prepare_v2(db_, statusDataSql, -1, &stmtSD, nullptr);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare StatusData query\n");
        ROLLBACK_AND_RETURN();
    }
    if (sqlite3_step(stmtSD) == SQLITE_ROW) {
        statusData.AvgAdsIngestedPerCycle = sqlite3_column_double(stmtSD, 0);
        statusData.AvgIngestDurationMs    = sqlite3_column_double(stmtSD, 1);
        statusData.MeanIngestHz           = sqlite3_column_double(stmtSD, 2);
        statusData.MeanArrivalHz          = sqlite3_column_double(stmtSD, 3);
        statusData.MeanBacklogEstimate    = sqlite3_column_double(stmtSD, 4);
        statusData.TotalCycles            = sqlite3_column_int64(stmtSD,  5);
        statusData.TotalAdsIngested       = sqlite3_column_int64(stmtSD,  6);
        statusData.TotalRecordsLost       = sqlite3_column_int64(stmtSD,  7);
        statusData.HitMaxIngestLimitRate  = sqlite3_column_double(stmtSD, 8);
        statusData.LastRunLeftBacklog     = sqlite3_column_int(stmtSD,    9) != 0;
        statusData.TimeOfLastUpdate       = sqlite3_column_int64(stmtSD,  10);
    }
    sqlite3_finalize(stmtSD);

    // 2. Cross-check TimeOfLastUpdate against the most recent Status row
    const char* statusSql =
        "SELECT TimeOfUpdate FROM Status ORDER BY TimeOfUpdate DESC LIMIT 1;";
    sqlite3_stmt* stmtS = nullptr;
    rc = sqlite3_prepare_v2(db_, statusSql, -1, &stmtS, nullptr);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare Status query\n");
        ROLLBACK_AND_RETURN();
    }
    if (sqlite3_step(stmtS) == SQLITE_ROW) {
        int64_t timeOfUpdate = sqlite3_column_int64(stmtS, 0);
        if (timeOfUpdate > statusData.TimeOfLastUpdate) {
            statusData.TimeOfLastUpdate = timeOfUpdate;
        }
    }
    std::ignore = sqlite3_finalize(stmtS);

    // 3. Recover Files — every file not yet removed from disk (DateOfDeletion IS NULL).
    //    This is NOT just the active file: a rotated file that hadn't finished being
    //    read yet at shutdown is also still un-deleted and must be recovered here.
    const char* filesSql =
        "SELECT FileId, FileName, FileInode, FileHash, LastOffset, FullyRead, "
        "AvgRecordSize, RecordsRead "
        "FROM Files WHERE DateOfDeletion IS NULL;";

    sqlite3_stmt* stmtF = nullptr;
    rc = sqlite3_prepare_v2(db_, filesSql, -1, &stmtF, nullptr);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to prepare Files query\n");
        ROLLBACK_AND_RETURN();
    }
    while ((rc = sqlite3_step(stmtF)) == SQLITE_ROW) {
        ArchiveFile file{};
        file.id              = sqlite3_column_int(stmtF, 0);
        file.filename        = reinterpret_cast<const char*>(sqlite3_column_text(stmtF, 1));
        file.inode           = sqlite3_column_int64(stmtF, 2);
        file.hash            = reinterpret_cast<const char*>(sqlite3_column_text(stmtF, 3));
        file.last_offset     = sqlite3_column_int64(stmtF, 4);
        file.fully_read      = sqlite3_column_int(stmtF, 5) != 0;
        file.avg_record_size = sqlite3_column_double(stmtF, 6);
        file.records_read    = sqlite3_column_int64(stmtF, 7);
        file.size            = -1;
        file.last_modified   = 0;

        // The Files table doesn't persist rotation_time in ArchiveFile's string form
        // (DateOfRotation is a derived Unix timestamp used only for reporting), so
        // rebuild it from the filename suffix — the same source makeArchiveFile() uses
        // for freshly discovered files. Leaving this empty for a rotated file would make
        // update() treat it as the still-active file: it would never be marked
        // FullyRead on reaching EOF, and if later removed from disk it would be
        // misrenamed to "<name>.REMOVED" with DateOfRotation cleared.
        auto rotTime = extractRotationTime(fs::path(file.filename).filename().string());
        if (rotTime) {
            file.rotation_time = *rotTime;
        }

        archiveFiles[file.filename] = std::move(file);
    }
    std::ignore = sqlite3_finalize(stmtF);

    rc = sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        dprintf(D_ERROR, "Failed to commit recovery transaction: %s\n", errMsg ? errMsg : "unknown");
        if (errMsg) sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    }

    return true;
}


// -------------------------
// Garbage Collection
// -------------------------

// Runs a single "SELECT COUNT(*) FROM <table>"-shaped query and returns the scalar
// result, or -1 if the query couldn't be prepared/stepped.
static int queryRowCount(sqlite3* db, const char* countSql) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, countSql, -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "queryRowCount: prepare failed for '%s': %s\n", countSql, sqlite3_errmsg(db));
        return -1;
    }
    int result = -1;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        result = sqlite3_column_int(stmt, 0);
    } else {
        dprintf(D_ERROR, "queryRowCount: step failed for '%s': %s\n", countSql, sqlite3_errmsg(db));
    }
    sqlite3_finalize(stmt);
    return result;
}

int64_t DBHandler::getDatabaseSizeBytes() {
    if ( ! db_) return -1;

    auto pragmaValue = [this](const char* sql) -> int64_t {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
            dprintf(D_ERROR, "getDatabaseSizeBytes: prepare failed for '%s': %s\n", sql, sqlite3_errmsg(db_));
            return -1;
        }
        int64_t value = -1;
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            value = sqlite3_column_int64(stmt, 0);
        } else {
            dprintf(D_ERROR, "getDatabaseSizeBytes: step failed for '%s': %s\n", sql, sqlite3_errmsg(db_));
        }
        std::ignore = sqlite3_finalize(stmt);
        return value;
    };

    int64_t pageCount = pragmaValue("PRAGMA page_count;");
    int64_t pageSize  = pragmaValue("PRAGMA page_size;");
    if (pageCount < 0 || pageSize < 0) {
        return -1;
    }
    return pageCount * pageSize;
}

int DBHandler::countFilesToCollect(int64_t bytesToDelete) {
    if ( ! db_) return -1;

    int64_t dbSize = getDatabaseSizeBytes();
    int totalRecords = queryRowCount(db_, "SELECT COUNT(*) FROM JobRecords;");
    if (dbSize < 0 || totalRecords < 0) {
        return -1;
    }
    // Average database bytes per indexed record (includes index and schema overhead)
    double bytesPerRecord = static_cast<double>(dbSize) / std::max(totalRecords, 1);

    // Same order as GC_QUERY_SQL step 1
    const char* sql =
        "SELECT (SELECT COUNT(*) FROM JobRecords jr WHERE jr.FileId = f.FileId) "
        "FROM Files f WHERE f.DateOfDeletion IS NOT NULL "
        "ORDER BY f.DateOfDeletion ASC, f.FileId ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "countFilesToCollect: prepare failed: %s\n", sqlite3_errmsg(db_));
        return -1;
    }

    int numFiles = 0;
    double bytesFreed = 0.0;
    int rc = SQLITE_OK;
    while (bytesFreed < static_cast<double>(bytesToDelete) && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        bytesFreed += static_cast<double>(sqlite3_column_int64(stmt, 0)) * bytesPerRecord;
        numFiles++;
    }
    if (rc != SQLITE_OK && rc != SQLITE_ROW && rc != SQLITE_DONE) {
        dprintf(D_ERROR, "countFilesToCollect: step failed: %s\n", sqlite3_errmsg(db_));
        numFiles = -1;
    }
    std::ignore = sqlite3_finalize(stmt);

    dprintf(D_FULLDEBUG, "countFilesToCollect: %d file(s) estimated to free %.0f of %lld requested bytes "
            "(%.1f bytes/record over %d record(s)).\n",
            numFiles, bytesFreed, (long long)bytesToDelete, bytesPerRecord, totalRecords);
    return numFiles;
}

// Runs a single-statement SQL with one int64 parameter bound to ?1. Returns the number
// of rows changed, or -1 on failure.
static int execWithInt64(sqlite3* db, const std::string& sql, int64_t value) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "execWithInt64: prepare failed: %s\n", sqlite3_errmsg(db));
        return -1;
    }
    std::ignore = sqlite3_bind_int64(stmt, 1, value);
    int changed = -1;
    if (sqlite3_step(stmt) == SQLITE_DONE) {
        changed = sqlite3_changes(db);
    } else {
        dprintf(D_ERROR, "execWithInt64: step failed: %s\n", sqlite3_errmsg(db));
    }
    std::ignore = sqlite3_finalize(stmt);
    return changed;
}

// Deletes users that have had no indexed jobs for longer than LIBRARIAN_USER_RETENTION_DAYS.
// Must be called inside an open transaction. Returns false on a DB error.
bool DBHandler::pruneExpiredUsers(int64_t now) {
    int retentionDays = config[conf::i::UserRetentionDays];
    if (retentionDays < 0) {
        return true; // Never prune
    }

    int64_t cutoff = now - (static_cast<int64_t>(retentionDays) * 24 * 60 * 60);
    int pruned = execWithInt64(db_, SavedQueries::GC_PRUNE_USERS_SQL, cutoff);
    if (pruned < 0) {
        dprintf(D_ERROR, "Garbage collection: failed to prune expired users\n");
        return false;
    }
    if (pruned > 0) {
        dprintf(D_STATUS, "Garbage collection: removed %d user(s) with no indexed jobs for at least "
                "%d day(s) (LIBRARIAN_USER_RETENTION_DAYS).\n", pruned, retentionDays);
    }
    return true;
}

bool DBHandler::pruneExpiredUsersNow() {
    if ( ! db_) return false;

    char* errMsg = nullptr;
    if (sqlite3_exec(db_, "BEGIN TRANSACTION;", nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "pruneExpiredUsersNow: begin transaction failed: %s\n", errMsg);
        sqlite3_free(errMsg);
        return false;
    }
    if ( ! pruneExpiredUsers(static_cast<int64_t>(time(nullptr)))) {
        ROLLBACK_AND_RETURN();
    }
    if (sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "pruneExpiredUsersNow: commit failed: %s\n", errMsg);
        sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    }
    return true;
}

bool DBHandler::runGarbageCollection(const std::string& gcQuerySQL, int fileLimit) {
    if ( ! db_) return false;

    dprintf(D_STATUS, "runGarbageCollection: starting; requested file limit=%d\n", fileLimit);
    auto gcStart = std::chrono::steady_clock::now();

    char* errMsg = nullptr;
    if (sqlite3_exec(db_, "BEGIN TRANSACTION;", nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "Garbage collection begin transaction failed: %s\n", errMsg);
        sqlite3_free(errMsg);
        return false;
    }

    // Statement 1: pick the oldest `fileLimit` files that are eligible for deletion
    // (DateOfDeletion IS NOT NULL, i.e. already gone from disk -- see markFileDeleted()).
    size_t pos1 = gcQuerySQL.find(';');
    if (pos1 == std::string::npos) {
        dprintf(D_ERROR, "Invalid Garbage Collection SQL — no statement terminator\n");
        ROLLBACK_AND_RETURN();
    }
    std::string step1Sql = gcQuerySQL.substr(0, pos1 + 1);

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, step1Sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        dprintf(D_ERROR, "Garbage collection prepare step1 (select files to delete) failed: %s\n",
                sqlite3_errmsg(db_));
        ROLLBACK_AND_RETURN();
    }
    if (sqlite3_bind_int(stmt, 1, fileLimit) != SQLITE_OK) {
        dprintf(D_ERROR, "Garbage collection bind failed: %s\n", sqlite3_errmsg(db_));
        std::ignore = sqlite3_finalize(stmt);
        ROLLBACK_AND_RETURN();
    }
    if (sqlite3_step(stmt) != SQLITE_DONE) {
        dprintf(D_ERROR, "Garbage collection execute step1 (select files to delete) failed: %s\n",
                sqlite3_errmsg(db_));
        std::ignore = sqlite3_finalize(stmt);
        ROLLBACK_AND_RETURN();
    }
    sqlite3_finalize(stmt);

    int filesMatched = queryRowCount(db_, "SELECT COUNT(*) FROM FilesToDelete;");
    dprintf(D_STATUS, "Garbage collection: %d of %d requested file(s) are eligible for deletion "
            "(i.e. already marked deleted from disk).\n", filesMatched, fileLimit);

    int64_t now = static_cast<int64_t>(time(nullptr));

    if (filesMatched <= 0) {
        // Nothing eligible right now -- drop the temp table we just created so a future
        // run's "CREATE TEMP TABLE IF NOT EXISTS" doesn't silently reuse this stale,
        // empty one instead of recomputing against then-current data.
        int r = sqlite3_exec(db_, "DROP TABLE IF EXISTS FilesToDelete;", nullptr, nullptr, nullptr);
        if (r != SQLITE_OK) {
            dprintf(D_ERROR, "Garbage collection drop temp table failed: %s\n", sqlite3_errmsg(db_));
            ROLLBACK_AND_RETURN();
        }

        // No jobs removed so no users to mark, but previously marked users may have expired
        if ( ! pruneExpiredUsers(now)) {
            ROLLBACK_AND_RETURN();
        }

        if (sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, &errMsg) != SQLITE_OK) {
            dprintf(D_ERROR, "Garbage collection commit (no-op pass) failed: %s\n", errMsg);
            sqlite3_free(errMsg);
            ROLLBACK_AND_RETURN();
        }
        dprintf(D_STATUS, "Garbage collection: no files currently eligible for deletion; "
                "nothing to do this pass.\n");
        return true;
    }

    // Statement 2: how many distinct jobs live in those files (informational only --
    // the cascade delete below recomputes this itself inside the same transaction).
    size_t pos2 = gcQuerySQL.find(';', pos1 + 1);
    if (pos2 == std::string::npos) {
        dprintf(D_ERROR, "Invalid Garbage Collection SQL — missing second statement terminator\n");
        ROLLBACK_AND_RETURN();
    }
    std::string step2Sql = gcQuerySQL.substr(pos1 + 1, pos2 - pos1);
    if (sqlite3_exec(db_, step2Sql.c_str(), nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "Garbage collection execute step2 (collect job ids) failed: %s\n", errMsg);
        sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    }
    int jobsMatched = queryRowCount(db_, "SELECT COUNT(*) FROM JobsToDelete;");
    dprintf(D_STATUS, "Garbage collection: %d job(s) found across the %d file(s) to be deleted.\n",
            jobsMatched, filesMatched);

    // Remaining statements: JobListsToCheck, the cascading DELETEs, and the DROP TABLEs.
    std::string step3Sql = gcQuerySQL.substr(pos2 + 1);
    if (sqlite3_exec(db_, step3Sql.c_str(), nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "Garbage collection execute step3 (cascade delete) failed: %s\n", errMsg);
        sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    }
    // sqlite3_changes() reflects the most recently completed INSERT/UPDATE/DELETE --
    // DDL (the DROP TABLEs at the end of step3Sql) doesn't touch it, so this is the
    // row count from "DELETE FROM Files ...", i.e. files actually removed.
    int filesDeleted = sqlite3_changes(db_);

    // Timestamp users whose last indexed job was just removed, then prune expired users
    int usersMarked = execWithInt64(db_, SavedQueries::GC_MARK_USERS_SQL, now);
    if (usersMarked < 0) {
        dprintf(D_ERROR, "Garbage collection: failed to mark users with no remaining indexed jobs\n");
        ROLLBACK_AND_RETURN();
    }
    if (sqlite3_exec(db_, SavedQueries::GC_DROP_USERS_TO_CHECK_SQL.c_str(), nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "Garbage collection drop UsersToCheck failed: %s\n", errMsg);
        sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    }
    if (usersMarked > 0) {
        dprintf(D_STATUS, "Garbage collection: %d user(s) no longer have any indexed jobs.\n", usersMarked);
    }
    if ( ! pruneExpiredUsers(now)) {
        ROLLBACK_AND_RETURN();
    }

    if (sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "Garbage collection commit failed: %s\n", errMsg);
        sqlite3_free(errMsg);
        ROLLBACK_AND_RETURN();
    }

    // Deleted Jobs rows may still be cached; a stale hit would skip insertUnseenJob()
    // (leaving a dangling JobId and not clearing the owner's DateOfLastJob).
    jobIdCache_.clear();

    // Return the pages just freed by the deletes above to the OS so the file actually
    // shrinks. Requires auto_vacuum=INCREMENTAL (see initialize()); on a database that
    // hasn't been VACUUMed since that pragma was added, this is a harmless no-op.
    // Not fatal on failure -- the row deletions above already committed successfully.
    if (sqlite3_exec(db_, "PRAGMA incremental_vacuum;", nullptr, nullptr, &errMsg) != SQLITE_OK) {
        dprintf(D_ERROR, "Incremental vacuum after garbage collection failed: %s\n",
                errMsg ? errMsg : "Unknown");
        sqlite3_free(errMsg);
    }

    auto gcMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - gcStart).count();
    dprintf(D_STATUS, "Garbage collection successful: deleted %d file(s) (expected %d), "
            "%d associated job(s), in %lld ms.\n",
            filesDeleted, filesMatched, jobsMatched, (long long)gcMs);
    return true;
}
