#ifndef VERDAD_HTML_STYLESHEET_H
#define VERDAD_HTML_STYLESHEET_H

#include <litehtml.h>

#include <cstdint>
#include <memory>
#include <string>

namespace verdad {

/// Parses a stylesheet that is shared between pages without a doctype.
///
/// litehtml shows these pages in quirks mode, where it changes class names and
/// ids to lower case. The stylesheet has to be read in the same mode, or names
/// with capitals such as "noteMarker" never match.
inline std::shared_ptr<litehtml::css> parseHtmlStylesheet(const std::string& source,
                                                          std::uint32_t cascadeScope) {
    auto quirksPage = std::make_shared<litehtml::document>(nullptr);
    quirksPage->set_document_mode(litehtml::quirks_mode);

    auto parsed = std::make_shared<litehtml::css>();
    parsed->set_cascade_scope(cascadeScope);
    parsed->parse_css_stylesheet(source, "", quirksPage);
    parsed->sort_selectors();
    return parsed;
}

} // namespace verdad

#endif // VERDAD_HTML_STYLESHEET_H
