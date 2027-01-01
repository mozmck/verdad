#pragma once

#include <rawstr.h>
#include <rawstr4.h>
#include <swld.h>
#include <zstr.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace verdad {

/// The headword at a place in a lexicon, in the capitals of SWORD.
inline std::string headwordAt(const sword::SWLD& lexicon, long place) {
    const std::unique_ptr<char, decltype(&std::free)> headword(
        lexicon.getKeyForEntry(place), &std::free);
    return headword ? headword.get() : "";
}

/// All headwords of a lexicon in its order, each of them once. Going from entry to
/// entry with SWORD can end at a headword that has several: after an entry that is a
/// link, SWORD looks for the headword again and may find an earlier one.
inline std::vector<std::string> headwordsOf(const sword::SWLD& lexicon) {
    std::vector<std::string> headwords;
    std::unordered_set<std::string> seen;
    const long count = lexicon.getEntryCount();
    for (long place = 0; place < count; ++place) {
        std::string headword = headwordAt(lexicon, place);
        if (!headword.empty() && seen.insert(headword).second) {
            headwords.push_back(std::move(headword));
        }
    }
    return headwords;
}

/// Moves the search of SWORD from the entry it found last, which has this headword, to
/// the next one (1) or the one before (-1). SWORD passes over entries without any text.
inline void stepLexiconSearch(const sword::SWLD& lexicon, const std::string& headword,
                              long step) {
    SW_u32 start = 0;
    if (const auto* raw = dynamic_cast<const sword::RawStr*>(&lexicon)) {
        SW_u16 size = 0;
        raw->findOffset(headword.c_str(), &start, &size, step);
    } else if (const auto* raw4 = dynamic_cast<const sword::RawStr4*>(&lexicon)) {
        SW_u32 size = 0;
        raw4->findOffset(headword.c_str(), &start, &size, step);
    } else if (const auto* compressed = dynamic_cast<const sword::zStr*>(&lexicon)) {
        long place = 0;
        compressed->findKeyIndex(headword.c_str(), &place, step);
    }
}

/// Moves a lexicon to each entry of a headword, in the order of the module, and calls
/// `read` there. If the headword isn't in the lexicon, that is the entry next to it.
///
/// Several entries can have the same headword, as "Γάζα" (the city) and "γάζα" (treasure)
/// do in capitals. SWORD begins a search at the entry that it found last, and takes any
/// of them. So `read` may get the text only once: if the entry is a link, the search is
/// at another entry afterwards.
template <typename Read>
void forEachEntry(sword::SWModule& module, const std::string& key, Read read) {
    const auto* lexicon = dynamic_cast<const sword::SWLD*>(&module);
    const long count = lexicon ? lexicon->getEntryCount() : 0;
    if (count <= 0) {
        module.setKey(key.c_str());
        read();
        return;
    }

    lexicon->getEntryForKey("");  // Begin at the first entry, whatever was found last.
    const long found = lexicon->getEntryForKey(key.c_str());
    const std::string headword = headwordAt(*lexicon, found);
    long first = found;
    long last = found;
    while (first > 0 && headwordAt(*lexicon, first - 1) == headword) --first;
    while (last + 1 < count && headwordAt(*lexicon, last + 1) == headword) ++last;
    if (first == last) {
        module.setKey(key.c_str());
        read();
        return;
    }

    for (long place = first; place <= last; ++place) {
        long at = lexicon->getEntryForKey(headword.c_str());
        while (at != place) {
            stepLexiconSearch(*lexicon, headword, at < place ? 1 : -1);
            const long next = lexicon->getEntryForKey(headword.c_str());
            if (std::labs(next - place) >= std::labs(at - place)) break;
            at = next;
        }
        if (at != place) continue;  // An entry without any text
        module.setKey(headword.c_str());
        read();
    }
}

} // namespace verdad
