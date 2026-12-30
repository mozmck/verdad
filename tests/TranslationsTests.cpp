#include "app/Translations.h"
#include "project/DraftText.h"
#include "project/GreekSource.h"
#include "sword/LanguageNames.h"

#include <cstdlib>
#include <iostream>
#include <string>

using namespace verdad;

namespace {
int failures = 0;

void expectSame(const std::string& given, const std::string& wanted, const std::string& what) {
    if (given == wanted) return;
    std::cerr << "FAILED: " << what << ": \"" << given << "\" instead of \"" << wanted << "\"\n";
    ++failures;
}

void expect(bool condition, const std::string& what) {
    if (condition) return;
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
}

constexpr const char* kFile = R"(# A comment
msgid ""
msgstr ""
"Language: es\n"

#: src/ui/One.cpp
msgid "Save"
msgstr "Guardar"

msgid "Delete {name}?"
msgstr "¿Borrar "
"{name}?"
msgctxt "a color"
msgid "None"
msgstr "Ninguno"

msgid "None"
msgstr "Ninguna"

#, fuzzy, c-format
msgid "Changed since"
msgstr "Antiguo"

msgid "Not done"
msgstr ""

msgid "{n} verse in {book}"
msgid_plural "{n} verses in {book}"
msgstr[0] "{n} versículo de {book}"
msgstr[1] "{n} versículos de {book}"

msgid "Say \"yes\"\nor \\ no"
msgstr "Diga «sí»\n\t\"o\" \\ no"

#~ msgid "Old"
#~ msgstr "Viejo"
)";

void testTexts() {
    expectSame(tr("Save"), "Save", "without a language");
    expectSame(trn("{n} verse", "{n} verses", 1), "1 verse", "one in English");
    expectSame(trn("{n} verse", "{n} verses", 0), "0 verses", "none in English");

    expect(useTranslations("es", kFile), "a file is read");
    expectSame(uiLanguage(), "es", "the language in use");
    expectSame(tr("Save"), "Guardar", "a text");
    expectSame(tr("Something else"), "Something else", "a text that the file doesn't have");
    expectSame(tr("Changed since"), "Changed since", "a translation that is unsure");
    expectSame(tr("Not done"), "Not done", "a text without a translation");
    expectSame(tr("Old"), "Old", "a text that isn't used any more");
    expectSame(tr(""), "", "an empty text");
    expectSame(tr("Say \"yes\"\nor \\ no"), "Diga «sí»\n\t\"o\" \\ no", "marks and line breaks");

    // Something in braces that is put in isn't replaced again.
    expectSame(tr("Delete {name}?", {{"name", "{name} {n}"}}), "¿Borrar {name} {n}?", "a value");
    expectSame(tr("{a}{b} {c}", {{"b", "2"}, {"a", "1"}}), "12 {c}", "several values");
    expectSame(trc("a color", "None"), "Ninguno", "a text with a context");
    expectSame(trc("a Bible", "None"), "None", "a context that the file doesn't have");
    expectSame(tr("None"), "Ninguna", "the same text without a context");

    const auto verses = [](int count) {
        return trn("{n} verse in {book}", "{n} verses in {book}", count, {{"book", "Juan"}});
    };
    expectSame(verses(1), "1 versículo de Juan", "one");
    expectSame(verses(0), "0 versículos de Juan", "none");
    expectSame(verses(21), "21 versículos de Juan", "many");

    for (const char* bad : {"", "msgid \"Save\"\nmsgstr \"Guardar", "msgid Save\nmsgstr \"x\"\n",
                            "<html></html>", "\"Save\"\n"}) {
        expect(!useTranslations("xx", bad), std::string("a damaged file: ") + bad);
    }
    expectSame(tr("Save"), "Guardar", "after damaged files");
}

void setLanguage(const char* value) {
#ifdef _WIN32
    (void)value;
#else
    for (const char* name : {"LC_ALL", "LC_MESSAGES"}) unsetenv(name);
    setenv("LANG", value, 1);
#endif
}

void testLanguages(const std::string& folder) {
    const auto languages = availableLanguages(folder);
    expect(languages.size() >= 2 && languages[0] == "en" && languages[1] == "es",
           "the languages in the folder");
    expect(availableLanguages(folder + "/missing").size() == 1, "a folder that is missing");

    loadLanguage(folder, "es");
    expectSame(uiLanguage(), "es", "the language that was chosen");
    expectSame(tr("Cancel"), "Cancelar", "Verdad's own file");
    expectSame(languageOwnName("es"), "Español", "the name in the language itself");
    loadLanguage(folder, "en");
    expectSame(uiLanguage(), "en", "English was chosen");
    expectSame(tr("Cancel"), "Cancel", "English again");
    loadLanguage(folder, "xx");
    expectSame(uiLanguage(), "en", "a language without a file");
    loadLanguage(folder, "../lang/es");
    expectSame(uiLanguage(), "en", "something that isn't a language");
#if !defined(_WIN32) && !defined(__APPLE__)
    for (const char* spanish : {"es_PY.UTF-8", "es", "es_ES@euro"}) {
        setLanguage(spanish);
        loadLanguage(folder, "");
        expectSame(uiLanguage(), "es", std::string("a system with ") + spanish);
    }
    for (const char* english : {"en_US.UTF-8", "C", "", "tlh_XX.UTF-8"}) {
        setLanguage(english);
        loadLanguage(folder, "");
        expectSame(uiLanguage(), "en", std::string("a system with ") + english);
    }
#endif
}

void testStoredTexts(const std::string& folder) {
    // What is stored stays in English, also when Verdad is in Spanish.
    loadLanguage(folder, "es");
    DraftedVerse verse;
    verse.text = "abc def \xD0\xB6";
    const auto problems = checkDraft(verse, "gn", "", "");
    expect(!problems.empty() && problems[0].message.rfind("Unexpected characters: ", 0) == 0,
           "a message of a check is stored in English");
    expectSame(draftProblemText("Unexpected characters: \xD0\xB6"),
               "Caracteres inesperados: \xD0\xB6", "it is shown in Spanish");
    expectSame(draftProblemText("Part of the text is still in English"),
               "Una parte del texto todavía está en inglés", "a message without a value");
    expectSame(draftProblemText("From a newer version"), "From a newer version",
               "a message that isn't known");

    GreekWord word;
    word.parsing = "Verb First Person Singular Perfect Middle or Passive Deponent Indicative";
    expectSame(word.parsingText(),
               "Verbo Primera persona Singular Perfecto Voz media o pasiva deponente Indicativo",
               "the parsing of a word");
    word.parsing = "Possessive Pronoun First Person Plural, V-XYZ Orphan";
    expectSame(word.parsingText(), "Pronombre posesivo Primera persona Plural, V-XYZ Orphan",
               "a parsing with something else in it");
    loadLanguage(folder, "en");
    expectSame(word.parsingText(), word.parsing, "the parsing in English");
}

} // namespace

int main(int, char** argv) {
    const std::string folder = argv[1];
    testTexts();
    testLanguages(folder);
    testStoredTexts(folder);
    if (failures == 0) std::cout << "All translation tests passed\n";
    return failures ? 1 : 0;
}
