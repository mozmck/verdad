#ifndef VERDAD_PROJECT_GREEK_SOURCE_H
#define VERDAD_PROJECT_GREEK_SOURCE_H

#include <filesystem>
#include <string>
#include <vector>

struct sqlite3;

namespace verdad {

/// Read-only access to a source text made by tools/import_greek_source_text.py.
class GreekSource {
public:
    GreekSource() = default;
    ~GreekSource();
    GreekSource(const GreekSource&) = delete;
    GreekSource& operator=(const GreekSource&) = delete;

    bool open(const std::filesystem::path& path, std::string& error);
    void close();
    bool isOpen() const { return db_ != nullptr; }

    /// Short name of the text, such as "TR1894".
    const std::string& textId() const { return textId_; }

    /// Changes whenever the text is rebuilt from different source data.
    const std::string& version() const { return version_; }

    /// Text of a verse (BBCCCVVV), or "" when the text doesn't have it.
    std::string verseText(int verse) const;

    /// Short code that changes when the text of the verse changes, such as
    /// "tr1894:1383f072". Empty when the text doesn't have the verse.
    std::string fingerprint(int verse) const;

    /// IDs of the verses from first to last, in order.
    std::vector<int> verses(int first, int last) const;

    static std::string makeFingerprint(const std::string& textId,
                                       const std::string& verseText);

private:
    std::string metadata(const std::string& key) const;

    sqlite3* db_ = nullptr;
    std::string textId_;
    std::string version_;
};

} // namespace verdad

#endif // VERDAD_PROJECT_GREEK_SOURCE_H
