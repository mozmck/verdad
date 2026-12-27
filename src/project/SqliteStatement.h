#ifndef VERDAD_PROJECT_SQLITE_STATEMENT_H
#define VERDAD_PROJECT_SQLITE_STATEMENT_H

#include <sqlite3.h>

#include <cstdint>
#include <string>

namespace verdad {

/// A prepared SQLite statement that is finalized when it goes out of scope.
/// Every call is harmless if preparing it failed.
class SqliteStatement {
public:
    SqliteStatement(sqlite3* db, const char* sql) {
        if (db) sqlite3_prepare_v2(db, sql, -1, &statement_, nullptr);
    }
    ~SqliteStatement() { sqlite3_finalize(statement_); }
    SqliteStatement(const SqliteStatement&) = delete;
    SqliteStatement& operator=(const SqliteStatement&) = delete;

    SqliteStatement& bind(const std::string& value) {
        sqlite3_bind_text(statement_, ++bound_, value.data(),
                          static_cast<int>(value.size()), SQLITE_TRANSIENT);
        return *this;
    }

    SqliteStatement& bind(std::int64_t value) {
        sqlite3_bind_int64(statement_, ++bound_, value);
        return *this;
    }

    SqliteStatement& bindNull() {
        sqlite3_bind_null(statement_, ++bound_);
        return *this;
    }

    /// Move to the next row. False at the end or after an error.
    bool row() { return step() == SQLITE_ROW; }

    /// Run a statement that returns no rows.
    bool run() { return step() == SQLITE_DONE; }

    /// Whether the last step ended without an error.
    bool finished() const { return result_ == SQLITE_DONE; }

    std::string text(int column) const {
        const unsigned char* value = sqlite3_column_text(statement_, column);
        return value ? std::string(reinterpret_cast<const char*>(value),
                                   static_cast<std::size_t>(
                                       sqlite3_column_bytes(statement_, column)))
                     : std::string();
    }

    std::int64_t integer(int column) const {
        return sqlite3_column_int64(statement_, column);
    }

private:
    int step() {
        result_ = statement_ ? sqlite3_step(statement_) : SQLITE_ERROR;
        return result_;
    }

    sqlite3_stmt* statement_ = nullptr;
    int bound_ = 0;
    int result_ = SQLITE_OK;
};

} // namespace verdad

#endif // VERDAD_PROJECT_SQLITE_STATEMENT_H
