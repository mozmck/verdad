#ifndef VERDAD_TESTS_GREEK_TEST_TEXT_H
#define VERDAD_TESTS_GREEK_TEST_TEXT_H

#include <sqlite3.h>

#include <filesystem>
#include <string>
#include <vector>

/// Write a small Greek database with these verses (BBCCCVVV) of Mark, and with
/// more SQL to fill it if there is any. An error message, or "".
inline std::string writeSmallGreek(const std::filesystem::path& path,
                                   const std::vector<int>& verses,
                                   const std::string& version = "a",
                                   const std::string& more = "") {
    std::string sql =
        "CREATE TABLE metadata(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
        "INSERT INTO metadata VALUES('text_id','TR1894'),('source_sha256','" + version +
        "'),('generator_version','1');"
        "CREATE TABLE books(number INTEGER PRIMARY KEY, name TEXT);"
        "INSERT INTO books VALUES(41,'Mark');"
        "CREATE TABLE verses(id INTEGER PRIMARY KEY, book INTEGER, chapter INTEGER, "
        "verse INTEGER, text TEXT);"
        "CREATE TABLE lexemes(strong TEXT PRIMARY KEY, lemma TEXT, gloss TEXT);"
        "CREATE TABLE morphology(code TEXT PRIMARY KEY, description TEXT);"
        "CREATE TABLE words(id INTEGER PRIMARY KEY, verse_id INTEGER, position INTEGER, "
        "surface TEXT, strong TEXT, morph TEXT);";
    for (const int id : verses) {
        sql += "INSERT INTO verses VALUES(" + std::to_string(id) + ",41," +
               std::to_string(id / 1000 % 1000) + "," + std::to_string(id % 1000) + ",'text " +
               version + " " + std::to_string(id) + "');";
    }
    sql += more;
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    sqlite3* db = nullptr;
    sqlite3_open(path.u8string().c_str(), &db);
    char* problem = nullptr;
    sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &problem);
    const std::string error = problem ? problem : "";
    sqlite3_free(problem);
    sqlite3_close(db);
    return error;
}

#endif // VERDAD_TESTS_GREEK_TEST_TEXT_H
