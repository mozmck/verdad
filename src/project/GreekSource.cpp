#include "project/GreekSource.h"

#include "project/Digest.h"
#include "project/SqliteStatement.h"
#include "project/UnicodeText.h"

#include <algorithm>

namespace verdad {

GreekSource::~GreekSource() {
    close();
}

void GreekSource::close() {
    if (db_) sqlite3_close(db_);
    db_ = nullptr;
    textId_.clear();
    version_.clear();
}

bool GreekSource::open(const std::filesystem::path& path, std::string& error) {
    close();
    if (sqlite3_open_v2(path.u8string().c_str(), &db_, SQLITE_OPEN_READONLY, nullptr) !=
        SQLITE_OK) {
        error = "The Greek text could not be opened: " +
                std::string(db_ ? sqlite3_errmsg(db_) : "out of memory");
        close();
        return false;
    }
    textId_ = metadata("text_id");
    // The importer's own version matters too, since it can change the text.
    version_ = metadata("source_sha256") + "/" + metadata("generator_version");
    SqliteStatement check(db_, "SELECT id, text FROM verses LIMIT 1");
    if (textId_.empty() || !check.row()) {
        error = "This file isn't a Greek text made for Verdad.";
        close();
        return false;
    }
    return true;
}

std::string GreekSource::metadata(const std::string& key) const {
    SqliteStatement query(db_, "SELECT value FROM metadata WHERE key = ?");
    query.bind(key);
    return query.row() ? query.text(0) : std::string();
}

std::string GreekSource::verseText(int verse) const {
    SqliteStatement query(db_, "SELECT text FROM verses WHERE id = ?");
    query.bind(std::int64_t{verse});
    return query.row() ? query.text(0) : std::string();
}

std::string GreekSource::fingerprint(int verse) const {
    const std::string text = verseText(verse);
    return text.empty() ? std::string() : makeFingerprint(textId_, text);
}

std::vector<int> GreekSource::verses(int first, int last) const {
    std::vector<int> out;
    SqliteStatement query(db_, "SELECT id FROM verses WHERE id BETWEEN ? AND ? ORDER BY id");
    query.bind(std::int64_t{first}).bind(std::int64_t{last});
    while (query.row()) out.push_back(static_cast<int>(query.integer(0)));
    return out;
}

std::string GreekSource::makeFingerprint(const std::string& textId,
                                         const std::string& verseText) {
    std::string name = textId;
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : static_cast<char>(c);
    });
    return name + ":" + sha1Hex(normalizeNfc(verseText)).substr(0, 8);
}

} // namespace verdad
