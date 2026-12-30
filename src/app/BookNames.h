#ifndef VERDAD_BOOK_NAMES_H
#define VERDAD_BOOK_NAMES_H

#include <string>

/// The names of the books of the Bible in the language of the user.
///
/// Verdad keeps, compares, and sends every reference with the English names of
/// SWORD, such as "I John 2:3", so what is saved works in every language. These
/// functions change the names where a reference is shown, and change them back
/// where one is typed. The names are in the files of data/lang, with the contexts
/// "a book" and "short names of a book"; doc/translating-verdad.md tells more.
namespace verdad {

/// A reference, a list of them, or only a book, with the names in the language of
/// the user: "Matthew 5:3; I John 2" becomes "Mateo 5:3; 1 Juan 2". Everything
/// else in the text stays as it is, and so does a name that has no translation.
std::string referenceText(const std::string& reference);

/// The same with short names, such as "Mt 5:3", where there is little room.
std::string shortReferenceText(const std::string& reference);

/// What somebody typed, with the names that SWORD knows: "Mateo 5:3" becomes
/// "Matthew 5:3". Accents and, in Latin and Greek letters, capitals don't matter, and a
/// short name or the beginning of one is enough. English names stay as they were typed.
std::string englishReference(const std::string& typed);

/// The same for a field that showed a saved reference. If it still shows that one,
/// the reference stays exactly as it was saved.
std::string englishReference(const std::string& typed, const std::string& saved);

/// SWORD's name of the book that has exactly this name or short name in the
/// language of the user, or "".
std::string englishBook(const std::string& name);

/// SWORD's name of a book, however it is written in English: "1 Samuel", "1Sam", and
/// "I Samuel" are all "I Samuel", and "Revelation" is "Revelation of John". The
/// beginning of a name is enough if only one book has it. "" if there is no such book.
/// It is the same in every language, so saved references can be compared with it.
std::string swordBook(const std::string& name);

} // namespace verdad

#endif // VERDAD_BOOK_NAMES_H
