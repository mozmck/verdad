#ifndef VERDAD_PROJECT_DRAFT_TEXT_H
#define VERDAD_PROJECT_DRAFT_TEXT_H

#include "project/Json.h"

#include <string>
#include <vector>

namespace verdad {

/// A verse as a model translated it.
struct DraftedVerse {
    int number = 0;  // in its chapter
    std::string text;
    std::vector<std::string> unsure;  // words the model wasn't sure of
};

/// Something about a draft that reviewers should look at.
struct DraftProblem {
    std::string check;  // name of the check that found it
    bool serious = false;
    std::string message;
};

/// The message in the language of the program. In the project it is in English,
/// as the people who work on it may use different languages.
std::string draftProblemText(const std::string& message);

/// The form a model has to answer in, as a JSON schema.
Json draftAnswerSchema();

/// Read a model's answer, which must have exactly the verses asked for.
bool readDraftAnswer(const std::string& answer,
                     const std::vector<int>& numbers,
                     const std::string& language,
                     std::vector<DraftedVerse>& out,
                     std::string& error);

/// Names and versions of the automatic checks, for the record of a run.
Json draftCheckVersions();
std::string draftCheckVersion(const std::string& check);

/// Compare a draft with its verse in Greek and English.
std::vector<DraftProblem> checkDraft(const DraftedVerse& draft,
                                     const std::string& language,
                                     const std::string& greek,
                                     const std::string& english);

/// Put text in the form it is stored in: composed letters, single spaces, and
/// in Guarani (gn) one kind of apostrophe for the glottal stop.
std::string cleanDraftText(const std::string& text, const std::string& language);

} // namespace verdad

#endif // VERDAD_PROJECT_DRAFT_TEXT_H
