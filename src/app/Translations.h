#ifndef VERDAD_TRANSLATIONS_H
#define VERDAD_TRANSLATIONS_H

#include <string>
#include <utility>
#include <vector>

/// The texts of Verdad in the language of the user.
///
/// The English text is written in the source and is also the key. The other
/// languages are in data/lang, one .po file each, such as es.po. A text that a
/// file doesn't have is shown in English. After changing texts, run
/// tools/update_translations.sh; doc/translating-verdad.md tells the rest.
///
/// Never translate what is stored, compared, sent to a server or an AI model, or
/// written to a log. The language is loaded once, before the first window, and
/// doesn't change after that, so every thread may ask for texts.
namespace verdad {

/// The text in the language of the user. The pointer stays valid, so it can be
/// given to the label() of a widget.
const char* tr(const char* text);

/// The same, with values for the names in braces:
/// tr("Delete {name}?", {{"name", tag}}). A whole sentence in one text can be
/// translated; pieces that are put together can't.
using TextValues = std::vector<std::pair<const char*, std::string>>;
std::string tr(const char* text, const TextValues& values);

/// For a text that needs different translations in different places, such as "None"
/// for a color and for a Bible. The context tells translators which one it is.
const char* trc(const char* context, const char* text);

/// For one thing or for several: trn("{n} verse", "{n} verses", count).
std::string trn(const char* one, const char* several, long long count,
                const TextValues& values = {});

/// Marks a text in a constant for translation. Where it is shown, it is given to tr().
constexpr const char* trLater(const char* text) { return text; }

/// The same with a context. Where it is shown, both are given to trc().
constexpr const char* trcLater(const char* /*context*/, const char* text) { return text; }

/// The code of the language in use, such as "es". "en" before one is loaded.
const std::string& uiLanguage();

/// The languages with a file in the folder, and "en", in alphabetical order.
std::vector<std::string> availableLanguages(const std::string& folder);

/// Loads the first of these languages that is available: the one that is wanted if
/// it isn't empty, one of the system's, or English. "es-PY" finds es.po too.
void loadLanguage(const std::string& folder, const std::string& wanted);

/// Reads the text of a .po file and uses it from now on. False, with everything
/// left as it was, if it can't be read.
bool useTranslations(const std::string& language, const std::string& po);

} // namespace verdad

#endif // VERDAD_TRANSLATIONS_H
