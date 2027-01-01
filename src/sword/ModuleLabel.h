#ifndef VERDAD_MODULE_LABEL_H
#define VERDAD_MODULE_LABEL_H

#include "sword/SwordManager.h"

#include <cctype>
#include <string>

namespace verdad {
namespace module_choice {

inline std::string trimCopy(const std::string& text) {
    size_t start = 0;
    while (start < text.size() &&
           std::isspace(static_cast<unsigned char>(text[start]))) {
        ++start;
    }

    size_t end = text.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }

    return text.substr(start, end - start);
}

inline bool equalsIgnoreCaseAscii(const std::string& lhs,
                                  const std::string& rhs) {
    if (lhs.size() != rhs.size()) return false;
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
            std::tolower(static_cast<unsigned char>(rhs[i]))) {
            return false;
        }
    }
    return true;
}

/// What the lists show for a module: "KJV: King James Version".
inline std::string formatLabel(const ModuleInfo& module) {
    std::string description = trimCopy(module.description);
    if (description.empty() ||
        equalsIgnoreCaseAscii(description, module.name)) {
        return module.name;
    }

    return module.name + ": " + description;
}

} // namespace module_choice
} // namespace verdad

#endif // VERDAD_MODULE_LABEL_H
