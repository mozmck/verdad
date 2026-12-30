#include "sword/ModuleSourceList.h"

#include "app/Translations.h"
#include "sword/ModuleSourceConfig.h"
#include "sword/TransferErrors.h"

#include <swconfig.h>

#include <algorithm>
#include <cctype>
#include <system_error>
#include <utility>

namespace verdad {
namespace {

namespace fs = std::filesystem;

std::string trimmed(const std::string& text) {
    size_t start = 0;
    size_t end = text.size();
    while (start < end && std::isspace(static_cast<unsigned char>(text[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(start, end - start);
}

std::string changedCase(std::string text, int (*change)(int)) {
    for (char& c : text) c = static_cast<char>(change(static_cast<unsigned char>(c)));
    return text;
}

bool sameName(const std::string& a, const std::string& b) {
    return changedCase(a, std::tolower) == changedCase(b, std::tolower);
}

bool hasModuleList(const fs::path& folder) {
    std::error_code problem;
    return fs::is_directory(folder / "mods.d", problem) ||
           fs::is_regular_file(folder / "mods.conf", problem);
}

ModuleSource fromSword(const sword::InstallSource& from) {
    ModuleSource source;
    source.name = from.caption.c_str();
    source.type = from.type.c_str();
    source.host = from.source.c_str();
    source.path = from.directory.c_str();
    source.user = from.u.c_str();
    source.password = from.p.c_str();
    source.uid = from.uid.c_str();
    source.packagePreference = from.packagePreference;
    for (const sword::InstallSource* next = from.chainedSource; next;
         next = next->chainedSource) {
        source.fallbacks.push_back({next->type.c_str(), next->source.c_str(),
                                    next->directory.c_str(), next->u.c_str(),
                                    next->p.c_str(), next->uid.c_str()});
    }
    return source;
}

} // namespace

std::string ModuleSource::address() const {
    if (local) return path.empty() ? host : path;
    if (host.empty()) return "";
    const std::string scheme = type.empty() ? "https" : changedCase(type, std::tolower);
    return scheme + "://" + host + (path.empty() || path[0] == '/' ? "" : "/") + path;
}

bool ModuleSource::insecure() const {
    return !local && !type.empty() && isInsecureRemoteSourceType(type);
}

std::string parseSourceAddress(const std::string& address, ModuleSource& source) {
    std::string text = trimmed(address);
    if (text.empty()) return tr("Enter the address of the source.");

    std::string scheme = "https";
    const size_t colon = text.find("://");
    if (colon != std::string::npos) {
        scheme = changedCase(text.substr(0, colon), std::tolower);
        text.erase(0, colon + 3);
    }
    if (scheme != "https" && scheme != "http" && scheme != "ftp") {
        return tr("The address must start with https://, http:// or ftp://.");
    }
    const size_t slash = text.find('/');
    const std::string host = trimmed(text.substr(0, slash));
    if (host.empty() || host.find('.') == std::string::npos) {
        return tr("The address needs the name of a server, such as crosswire.org.");
    }
    std::string path = slash == std::string::npos ? "/" : text.substr(slash);
    while (path.size() > 1 && path.back() == '/') path.pop_back();

    source.local = false;
    source.type = changedCase(scheme, std::toupper);
    source.host = host;
    source.path = path;
    return "";
}

fs::path findModuleFolder(const fs::path& chosen) {
    if (chosen.empty()) return {};
    if (hasModuleList(chosen)) return chosen;
    if (chosen.filename() == "mods.d" || chosen.filename() == "modules") {
        return hasModuleList(chosen.parent_path()) ? chosen.parent_path() : fs::path();
    }
    // Such as the folder that a zip file was unpacked to.
    fs::path found;
    std::error_code problem;
    for (fs::directory_iterator it(chosen, fs::directory_options::skip_permission_denied, problem),
         end;
         !problem && it != end; it.increment(problem)) {
        std::error_code ignored;
        if (!it->is_directory(ignored) || !hasModuleList(it->path())) continue;
        if (!found.empty()) return {};
        found = it->path();
    }
    return found;
}

ModuleSourceList::ModuleSourceList(std::string folder, const std::string& masterListPath)
    : folder_(std::move(folder)) {
    std::error_code ignored;
    fs::create_directories(folder_, ignored);
    manager_ = std::make_unique<VerdadInstallMgr>(folder_.c_str());
    manager_->setMasterRepoListPath(masterListPath);
    manager_->setFTPPassive(true);
    // Verdad gives its own warning before it uses the network.
    manager_->setUserDisclaimerConfirmed(true);
    load();
}

ModuleSourceList::~ModuleSourceList() = default;

const ModuleSource* ModuleSourceList::find(const std::string& name) const {
    for (const ModuleSource& source : sources_) {
        if (source.name == name) return &source;
    }
    return nullptr;
}

sword::InstallSource* ModuleSourceList::remote(const std::string& name) {
    const auto found = manager_->sources.find(name.c_str());
    return found == manager_->sources.end() ? nullptr : found->second;
}

void ModuleSourceList::setStatusReporter(sword::StatusReporter* reporter) {
    manager_->setStatusReporter(reporter);
}

void ModuleSourceList::load() {
    const long timeout = manager_->getTimeoutMillis();
    manager_->readInstallConf();
    manager_->setTimeoutMillis(timeout);
    manager_->enforceSecureInstallConfig();

    sources_.clear();
    for (const auto& entry : manager_->sources) {
        if (!entry.second) continue;
        sources_.push_back(fromSword(*entry.second));
        sources_.back().folder = fs::path(folder_) / sources_.back().uid;
    }

    // SWORD leaves the local ones to the program.
    if (manager_->installConf) {
        const auto& entries = manager_->installConf->getSection("Sources");
        const auto range = entries.equal_range("DIRSource");
        for (auto it = range.first; it != range.second; ++it) {
            ModuleSource source = fromSword(sword::InstallSource("DIR", it->second.c_str()));
            source.local = true;
            if (source.path.empty()) source.path = source.host;
            if (source.host.empty()) source.host = source.path;
            source.folder = source.path;
            sources_.push_back(std::move(source));
        }
    }
    std::sort(sources_.begin(), sources_.end(),
              [](const ModuleSource& a, const ModuleSource& b) {
                  return changedCase(a.name, std::tolower) < changedCase(b.name, std::tolower);
              });
}

void ModuleSourceList::save() {
    manager_->clearSources();
    for (const ModuleSource& row : sources_) {
        if (row.local) continue;
        auto* head = new sword::InstallSource(row.type.empty() ? "HTTPS" : row.type.c_str());
        head->caption = row.name.c_str();
        head->source = row.host.c_str();
        head->directory = row.path.c_str();
        head->u = row.user.c_str();
        head->p = row.password.c_str();
        head->uid = row.uid.c_str();
        head->packagePreference =
            row.packagePreference ||
            ((row.type == "HTTP" || row.type == "HTTPS") && !row.fallbacks.empty());
        sword::InstallSource* tail = head;
        for (const ModuleSource::Fallback& fallback : row.fallbacks) {
            if (fallback.type.empty() || fallback.host.empty()) continue;
            auto* next = new sword::InstallSource(fallback.type.c_str());
            next->caption = row.name.c_str();
            next->source = fallback.host.c_str();
            next->directory = fallback.path.c_str();
            next->u = fallback.user.c_str();
            next->p = fallback.password.c_str();
            next->uid = fallback.uid.c_str();
            next->packagePreference = false;
            tail->chainedSource = next;
            tail = next;
        }
        manager_->sources[head->caption] = head;
    }
    if (manager_->installConf) {
        auto& entries = manager_->installConf->getSection("Sources");
        entries.erase("DIRSource");
        for (const ModuleSource& row : sources_) {
            if (!row.local) continue;
            sword::InstallSource local("DIR");
            local.caption = row.name.c_str();
            local.source = row.host.c_str();
            local.directory = row.path.c_str();
            local.u = row.user.c_str();
            local.p = row.password.c_str();
            local.uid = row.uid.c_str();
            entries.insert({sword::SWBuf("DIRSource"), local.getConfEnt()});
        }
    }
    saveInstallConfPreservingLocalSources(*manager_);
    load();
}

std::string ModuleSourceList::checkName(const std::string& name,
                                        const std::string& except) const {
    if (name.empty()) return tr("Enter a name for the source.");
    // It is what divides the fields in InstallMgr.conf.
    if (name.find('|') != std::string::npos) return tr("The name can't have a | in it.");
    for (const ModuleSource& source : sources_) {
        if (source.name != except && sameName(source.name, name)) {
            return tr("There is a source with this name already.");
        }
    }
    return "";
}

std::string ModuleSourceList::freeUid(const std::string& start) const {
    for (int number = 1;; ++number) {
        const std::string uid = number == 1 ? start : start + "-" + std::to_string(number);
        const bool taken = std::any_of(
            sources_.begin(), sources_.end(), [&](const ModuleSource& source) {
                return source.uid == uid ||
                       std::any_of(source.fallbacks.begin(), source.fallbacks.end(),
                                   [&](const ModuleSource::Fallback& fallback) {
                                       return fallback.uid == uid;
                                   });
            });
        if (!taken) return uid;
    }
}

std::string ModuleSourceList::addRemote(const std::string& name, const std::string& address) {
    ModuleSource source;
    source.name = trimmed(name);
    std::string problem = checkName(source.name, "");
    if (problem.empty()) problem = parseSourceAddress(address, source);
    if (!problem.empty()) return problem;
    source.uid = freeUid("manual-source");
    sources_.push_back(std::move(source));
    save();
    return "";
}

std::string ModuleSourceList::addLocal(const std::string& folder, std::string& added) {
    const std::string path = trimmed(folder);
    if (path.empty()) return tr("Choose a folder.");
    if (path.find('|') != std::string::npos) {
        return tr("SWORD can't use a folder with a | in its name.");
    }
    for (const ModuleSource& source : sources_) {
        std::error_code problem;
        if (source.local && (source.path == path || fs::equivalent(source.path, path, problem))) {
            return tr("This folder is a source already: {name}", {{"name", source.name}});
        }
    }
    std::string base = fs::path(path).filename().u8string();
    if (base.empty()) base = tr("Local modules");
    ModuleSource source;
    source.name = base;
    for (int number = 2; !checkName(source.name, "").empty(); ++number) {
        source.name = base + " " + std::to_string(number);
    }
    source.type = "DIR";
    source.host = path;
    source.path = path;
    source.uid = freeUid("local-source");
    source.local = true;
    added = source.name;
    sources_.push_back(std::move(source));
    save();
    return "";
}

std::string ModuleSourceList::change(const std::string& oldName, const std::string& name,
                                     const std::string& address) {
    const auto row = std::find_if(sources_.begin(), sources_.end(),
                                  [&](const ModuleSource& source) { return source.name == oldName; });
    if (row == sources_.end()) return tr("The source is gone.");
    ModuleSource changed = *row;
    changed.name = trimmed(name);
    std::string problem = checkName(changed.name, oldName);
    if (!problem.empty()) return problem;
    if (changed.local) {
        const std::string path = trimmed(address);
        if (path.empty()) return tr("Choose a folder.");
        if (path.find('|') != std::string::npos) {
            return tr("SWORD can't use a folder with a | in its name.");
        }
        changed.host = path;
        changed.path = path;
    } else if (trimmed(address) != changed.address()) {
        problem = parseSourceAddress(address, changed);
        if (!problem.empty()) return problem;
        // These belong to the old address.
        changed.fallbacks.clear();
        changed.packagePreference = false;
    }
    *row = std::move(changed);
    save();
    return "";
}

void ModuleSourceList::remove(const std::string& name) {
    sources_.erase(std::remove_if(sources_.begin(), sources_.end(),
                                  [&](const ModuleSource& source) { return source.name == name; }),
                   sources_.end());
    save();
}

std::string ModuleSourceList::addStandardSources() {
    manager_->resetLastTransferState();
    const int result = manager_->refreshRemoteSourceConfiguration();
    const std::string problem =
        result == 0 ? std::string()
                    : describeRefreshFailure("", result, *manager_);
    load();
    return problem;
}

long ModuleSourceList::timeoutMillis() const {
    return manager_->getTimeoutMillis();
}

void ModuleSourceList::setTimeoutMillis(long millis) {
    manager_->setTimeoutMillis(millis);
    if (manager_->installConf) {
        (*manager_->installConf)["General"]["TimeoutMillis"] = std::to_string(millis).c_str();
        saveInstallConfPreservingLocalSources(*manager_);
        load();
    }
}

} // namespace verdad
