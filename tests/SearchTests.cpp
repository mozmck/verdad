#include "import/ImportedModuleManager.h"
#include "search/SearchIndexer.h"
#include "search/SemanticSearch.h"
#include "search/SmartSearch.h"
#include "search/TopicSearch.h"

#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::set<std::string> titles(const std::vector<verdad::SearchResult>& results) {
    std::set<std::string> found;
    for (const auto& result : results) found.insert(result.title);
    return found;
}

void expect(const std::vector<verdad::SearchResult>& results,
            const std::set<std::string>& wanted, const std::string& label) {
    const auto found = titles(results);
    if (found == wanted) return;
    std::string message = label + ": unexpected results:";
    for (const auto& title : found) message += " [" + title + "]";
    throw std::runtime_error(message);
}

class FailingQueryEncoder final : public verdad::SemanticEncoder {
public:
    bool available() const override { return true; }
    std::string modelId() const override { return "verdad-test-encoder"; }
    std::string modelRevision() const override { return "1"; }
    int dimensions() const override { return 32; }
    bool encodeQuery(const std::string&,
                     std::vector<std::int8_t>&,
                     std::string& errorOut) override {
        errorOut = "fixture worker exited";
        return false;
    }
    bool encodePassages(const std::vector<std::string>&,
                        std::vector<std::vector<std::int8_t>>&,
                        std::string& errorOut) override {
        errorOut = "fixture worker exited";
        return false;
    }
};

void runFoldingChecks() {
    using verdad::smart_search::allowsPartialMatch;
    using verdad::smart_search::foldSearchText;
    const std::vector<std::pair<std::string, std::string>> cases{
        {"λόγος", "λογοσ"},
        {"λο\u0301γος", "λογοσ"},
        {"ΛΌΓΟΣ", "λογοσ"},
        {"Ἐν ἀρχῇ ἦν ὁ λόγος", "εν αρχη ην ο λογοσ"},
        {"Γαΐῳ τῷ ᾧ ᾼ ῥῆμα", "γαιω τω ω α ρημα"},
        {"ἀλλʼ ἐγώ", "αλλ εγω"},
        {"ἀλλ᾽ἐγώ", "αλλ εγω"},
        {"⸀λόγος· ⸂καὶ⸃", "λογοσ και "},
        {"בְּרֵאשִׁ֖ית", "בראשית"},
        {"\uFB2A\uFB4B\uFB31", "שוב"},
        {"עַל־פְּנֵ֣י", "על פני"},
        {"אֱלֹהִ֤ים ׀ לָאוֹר֙", "אלהימ לאור"},
        {"יְרוּשָׁלִַ\u034Fם׃", "ירושלמ "},
        // Latin is left to the tokenizer, even beside Greek and Hebrew.
        {"Café “rail” God’s e\u0301 straße", "Café “rail” God’s e\u0301 straße"},
        {"God’s λόγος — Café", "God’s λογοσ — Café"},
        {"\xCE", "\xCE"},
        {"", ""},
    };
    for (const auto& [source, folded] : cases) {
        const std::string actual = foldSearchText(source);
        require(actual == folded, "fold [" + source + "] gave [" + actual + "]");
        require(foldSearchText(actual) == actual, "folding is stable: " + source);
        const auto mapped = verdad::smart_search::foldSearchTextWithOffsets(source, false);
        require(mapped.text == folded && mapped.sourceOffset(folded.size()) == source.size() &&
                    (mapped.sourceOffsets.empty() ||
                     mapped.sourceOffsets.size() == folded.size() + 1),
                "fold offsets cover the source: " + source);
    }
    require(allowsPartialMatch("rail") && !allowsPartialMatch("fig") &&
                !allowsPartialMatch("holy spirit"),
            "partial words need four Latin characters");
    require(!allowsPartialMatch("ἐν") && !allowsPartialMatch("και") &&
                allowsPartialMatch("λόγος") && allowsPartialMatch("מֶלֶךְ") &&
                !allowsPartialMatch("עַל"),
            "partial words count Greek and Hebrew letters, not bytes");
}

void runOriginalLanguageChecks(const std::filesystem::path& dir) {
    std::filesystem::create_directories(dir);
    const auto source = dir / "originals.md";
    {
        std::ofstream out(source);
        out << "# G1\nἘν ἀρχῇ ἦν ὁ λόγος, καὶ ὁ λόγος ἦν πρὸς τὸν θεόν\n"
               "# G2\nεν αρχη ην ο λογος\n"
               "# G3\nΛΌΓΟΣ\n"
               "# G4\n⸀λο\u0301γος· πιστός\n"
               "# G5\nἀλλʼ ἐν λόγῳ\n"
               "# H1\nבְּרֵאשִׁ֖ית בָּרָ֣א אֱלֹהִ֑ים\n"
               "# H2\nבראשית ברא\n"
               "# H3\nעַל־פְּנֵ֣י תְה֑וֹם\n"
               "# H4\nאֱלֹהִ֤ים ׀ לָאוֹר֙ י֔וֹם\n"
               "# H5\nמְלָכִֽים׃\n"
               "# H6\nמֶ֥לֶךְ יְרוּשָׁלִַ\u034Fם׃\n"
               "# L1\nThe word λόγος in the café\n";
    }
    verdad::ImportedModuleManager imports;
    require(imports.load((dir / "imports.db").string(), (dir / "imports").string()),
            "open original-language module store");
    auto imported = imports.importPaths({source.string()}, {});
    require(imported.importedCount() == 1, "import original-language fixture");
    const auto module = imported.files.front().moduleName;

    // A Bible as catalogued when semantic indexes were stamped with schema 9.
    verdad::ModuleInfo bible;
    bible.name = "OLD";
    bible.type = "Biblical Texts";
    bible.version = "1.0";
    bible.language = "en";
    const std::string oldSignature =
        "OLD\nbible\nold\nBiblical Texts\n1.0\nen\n\n\n\n\n\n\n00\nsearch_schema=9";
    verdad::SemanticSearchService semantic((dir / "semantic").string());
    semantic.setEncoder(std::make_shared<verdad::DeterministicSemanticEncoder>(32));
    std::string error;
    require(semantic.buildIndex("en", "OLD", oldSignature, {{"Genesis 1:1", "faith"}},
                                {}, nullptr, error),
            "build schema 9 semantic index: " + error);

    verdad::SearchIndexer indexer((dir / "search.db").string(), &imports);
    require(indexer.indexBackendAvailable(), "open original-language FTS backend");
    indexer.setSemanticSearchService(&semantic);
    auto modules = imports.modules();
    modules.push_back(bible);
    indexer.synchronizeModules(modules);
    require(semantic.indexReady("en", "OLD"),
            "a new FTS schema must not discard semantic indexes");
    indexer.setSemanticSearchService(nullptr);

    verdad::SearchIndexer::SearchRequest request;
    request.moduleName = module;
    const std::set<std::string> logos{"G1", "G2", "G3", "G4", "L1"};
    for (const std::string query : {"λογος", "λόγος", "ΛΟΓΟΣ", "λο\u0301γος", "λόγος·"}) {
        expect(indexer.searchWordDirect(request, query), logos, "direct " + query);
        expect(indexer.searchWordDirect(request, query, true), logos,
               "direct phrase " + query);
    }
    for (const std::string query : {"בראשית", "בְּרֵאשִׁ֖ית"}) {
        expect(indexer.searchWordDirect(request, query), {"H1", "H2"}, "direct " + query);
    }

    indexer.queueModuleIndex(module);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!indexer.isModuleIndexed(module) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(indexer.isModuleIndexed(module),
            "index original-language fixture: " + indexer.moduleIndexError(module));

    using Options = verdad::SearchIndexer::SmartSearchOptions;
    const std::vector<std::pair<std::string, Options>> levels{
        {"Spelling", Options(true, false, false, false)},
        {"Synonyms", Options(true, true, true, false)},
        {"Smart", Options(true, true, true, true)},
    };
    // Every search mode, with the snippet markup each one produces.
    auto expectAll = [&](const std::string& query, const std::set<std::string>& wanted) {
        expect(indexer.searchWord(request, query), wanted, "indexed " + query);
        expect(indexer.searchWord(request, query, true), wanted, "phrase " + query);
        for (const auto& [name, options] : levels) {
            // Greek and Hebrew modules have no synonym language.
            expect(indexer.searchSmart(request, query, "", 0, true, options), wanted,
                   name + " " + query);
        }
    };
    auto snippetFor = [&](const std::vector<verdad::SearchResult>& results,
                          const std::string& title) {
        for (const auto& result : results) {
            if (result.title == title) return result.text;
        }
        return std::string();
    };
    auto expectHit = [&](const std::string& query, const std::string& title,
                         const std::string& hit) {
        const std::string wanted = "<span class=\"searchhit\">" + hit + "</span>";
        std::vector<std::vector<verdad::SearchResult>> searches{
            indexer.searchWord(request, query), indexer.searchWord(request, query, true)};
        for (const auto& level : levels) {
            searches.push_back(
                indexer.searchSmart(request, query, "", 0, true, level.second));
        }
        for (const auto& results : searches) {
            const std::string snippet = snippetFor(results, title);
            require(snippet.find(wanted) != std::string::npos,
                    "highlight [" + query + "] in " + title + ": " + snippet);
        }
    };

    for (const std::string query : {"λογος", "λόγος", "ΛΟΓΟΣ", "λο\u0301γος", "λόγος·"}) {
        expectAll(query, logos);
        expectHit(query, "G1", "λόγος");
        expectHit(query, "G4", "λο\u0301γος");
        expectHit(query, "L1", "λόγος");
    }
    expectAll("λογω", {"G5"});
    expectAll("αλλ", {"G5"});
    expectHit("αλλ", "G5", "ἀλλ");
    expectAll("εν αρχη", {"G1", "G2"});
    expectHit("ἐν", "G5", "ἐν");

    for (const std::string query : {"בראשית", "בְּרֵאשִׁ֖ית", "בְּרֵאשִׁית"}) {
        expectAll(query, {"H1", "H2"});
        expectHit(query, "H1", "בְּרֵאשִׁ֖ית");
    }
    expectAll("פני", {"H3"});
    expectAll("על־פני", {"H3"});
    expectAll("על פני", {"H3"});
    expect(indexer.searchWord(request, "אלהים לאור", true), {"H4"},
           "a phrase continues across a paseq");
    expect(indexer.searchWord(request, "אֱלֹהִים ׀ לָאוֹר"), {"H4"},
           "a pasted paseq is not a required word");
    expectAll("ירושלם", {"H6"});
    expectHit("ירושלם", "H6", "יְרוּשָׁלִַ\u034Fם");
    expect(indexer.searchWord(request, "מלך"), {"H6"}, "Hebrew whole word");
    expect(indexer.searchWord(request, "מלך*"), {"H5", "H6"},
           "a final letter still starts longer words");
    expect(indexer.searchWord(request, "λογ*"), {"G1", "G2", "G3", "G4", "G5", "L1"},
           "Greek prefix ignores accents");
    expect(indexer.searchSmart(request, "αρχη -λόγος", "", 0, true, levels.back().second), {},
           "an excluded Greek word ignores accents");
    expect(indexer.searchWord(request, "cafe"), {"L1"}, "Latin accents still ignored");
}

void run(const std::filesystem::path& dir) {
#ifdef VERDAD_FAKE_SEMANTIC_WORKER_PATH
    const auto workerPack = dir / "worker-protocol-pack";
    std::filesystem::create_directories(workerPack / "bin");
    std::filesystem::create_directories(workerPack / "model");
    std::filesystem::copy_file(
        VERDAD_FAKE_SEMANTIC_WORKER_PATH,
        workerPack / "bin" / "verdad-fake-semantic-worker");
    {
        std::ofstream(workerPack / "model" / "model.onnx") << "m";
        std::ofstream(workerPack / "model" / "tokenizer.json") << "t";
    }
    verdad::SemanticPackManifest workerManifest;
    workerManifest.formatVersion = 1;
    workerManifest.modelId = "intfloat/multilingual-e5-small";
    workerManifest.modelRevision = "worker-fixture-v1";
    workerManifest.dimensions = 384;
    workerManifest.workerPath = "bin/verdad-fake-semantic-worker";
    workerManifest.modelPath = "model/model.onnx";
    workerManifest.tokenizerPath = "model/tokenizer.json";
    verdad::WorkerSemanticEncoder processEncoder(workerPack.string(), workerManifest);
    require(processEncoder.available(),
            "start framed semantic worker: " + processEncoder.startupError());
    std::vector<std::int8_t> processQuery;
    std::string processError;
    require(processEncoder.encodeQuery("query: mercy", processQuery, processError) &&
                processQuery.size() == 384,
            "encode query through worker process: " + processError);
    std::vector<std::vector<std::int8_t>> processPassages;
    require(processEncoder.encodePassages(
                {"passage: mercy and truth", "passage: rain"},
                processPassages, processError) && processPassages.size() == 2 &&
                processPassages.front().size() == 384,
            "batch passages through worker process: " + processError);

    const auto productionRoot = dir / "production-semantic";
    std::filesystem::create_directories(productionRoot / "pack");
    std::filesystem::copy(
        VERDAD_FAKE_SEMANTIC_PACK_PATH,
        productionRoot / "pack" / "active",
        std::filesystem::copy_options::recursive);
    verdad::SemanticSearchService productionSemantic(productionRoot.string());
    productionSemantic.setEnabled(true);
    require(productionSemantic.state() == verdad::SemanticPackState::Ready &&
                productionSemantic.available(),
            "verified installed pack automatically activates its worker: " +
                productionSemantic.statusMessage());
    std::string productionError;
    require(productionSemantic.buildIndex(
                "en", "PACKTEST", "pack-fixture-v1",
                {{"Genesis 1:1", "faith hope promise"},
                 {"Genesis 1:2", "rain water clouds"}},
                {}, nullptr, productionError),
            "installed worker builds an index: " + productionError);
    const auto productionHits = productionSemantic.search(
        "en", "PACKTEST", "faith hope", 1);
    require(!productionHits.empty() &&
                productionHits.front().reference == "Genesis 1:1",
            "installed worker index participates in semantic retrieval");
#endif

    verdad::SemanticSearchService semantic((dir / "semantic").string());
    require(semantic.state() == verdad::SemanticPackState::NotInstalled,
            "semantic search starts as an optional, absent pack");
    semantic.setEncoder(std::make_shared<verdad::DeterministicSemanticEncoder>(32));
    semantic.setEnabled(true);
    const std::vector<verdad::SemanticPassage> semanticPassages{
        {"Genesis 1:1", "faith hope promise"},
        {"Genesis 1:2", "rain water clouds"},
        {"Genesis 1:3", "forgive enemies mercy"}
    };
    std::atomic<bool> semanticCancel{false};
    std::string semanticError;
    require(semantic.buildIndex("en", "TEST", "fixture-v1", semanticPassages,
                                {}, &semanticCancel, semanticError),
            "build deterministic semantic index: " + semanticError);
    const auto semanticHits = semantic.search("en", "TEST", "faith hope", 2);
    require(!semanticHits.empty() && semanticHits.front().reference == "Genesis 1:1",
            "exact vector scan ranks the related deterministic passage first");
    semantic.setReferenceModules({{"en", "TEST"}});
    require(!semantic.search("en", "ANOTHER", "faith hope", 2).empty(),
            "semantic hits from the selected reference Bible map by Scripture reference");
    semantic.setModuleSignatures({{"TEST", "fixture-v2"}});
    require(semantic.search("en", "ANOTHER", "faith hope", 2).empty(),
            "a changed reference-module signature invalidates only that semantic index");
    semantic.setModuleSignatures({{"TEST", "fixture-v1"}});
    require(!semantic.search("en", "ANOTHER", "faith hope", 2).empty(),
            "a matching reference-module signature accepts the generated index");
    int restartCount = 0;
    semantic.setEncoder(std::make_shared<verdad::RestartingSemanticEncoder>(
        std::make_shared<FailingQueryEncoder>(),
        [&]() {
            ++restartCount;
            return std::make_shared<verdad::DeterministicSemanticEncoder>(32);
        }));
    require(!semantic.search("en", "ANOTHER", "faith hope", 2).empty() &&
                restartCount == 1,
            "semantic worker failure is restarted once and the query is retried");
    int failedRestartCount = 0;
    auto disabledWorker = std::make_shared<verdad::RestartingSemanticEncoder>(
        std::make_shared<FailingQueryEncoder>(),
        [&]() {
            ++failedRestartCount;
            return std::make_shared<FailingQueryEncoder>();
        });
    semantic.setEncoder(disabledWorker);
    require(semantic.search("en", "ANOTHER", "faith hope", 2).empty() &&
                failedRestartCount == 1 && !disabledWorker->available(),
            "a twice-failed semantic worker is disabled without affecting lexical search");
    require(semantic.search("en", "ANOTHER", "faith hope", 2).empty() &&
                failedRestartCount == 1,
            "a disabled semantic worker is not repeatedly restarted");
    require(semantic.indexBytes() > 0 && semantic.indexBytes() < 25ULL * 1024ULL * 1024ULL,
            "semantic index stays separate and below the size ceiling");

    const auto packSource = dir / "semantic-pack-source";
    std::filesystem::create_directories(packSource / "bin");
    std::filesystem::create_directories(packSource / "model");
    {
        std::ofstream worker(packSource / "bin" / "verdad-semantic-worker",
                             std::ios::binary);
        worker << "abc";
        std::ofstream(packSource / "model" / "model.onnx", std::ios::binary) << "m";
        std::ofstream(packSource / "model" / "tokenizer.json", std::ios::binary) << "t";
        std::ofstream manifest(packSource / "manifest.conf");
        manifest << "format_version=1\n"
                    "model_id=intfloat/multilingual-e5-small\n"
                    "model_revision=test-revision\n"
                    "dimensions=384\n"
                    "worker=bin/verdad-semantic-worker\n"
                    "model=model/model.onnx\n"
                    "tokenizer=model/tokenizer.json\n"
                    "expected_download_bytes=3\n"
                    "file=bin/verdad-semantic-worker|3|"
                    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n"
                    "file=model/model.onnx|1|"
                    "62c66a7a5dd70c3146618063c344e531e6d4b59e379808443ce962b3abd63c5a\n"
                    "file=model/tokenizer.json|1|"
                    "e3b98a4da31a127d4bde6e43033f66ba274cab0eb7eb1c70ec41402bf6273dd8\n";
    }
    verdad::SemanticPackManager packManager((dir / "pack-manager").string());
    std::string packError;
    require(packManager.installFromDirectory(packSource.string(), packError),
            "install verified semantic pack: " + packError);
    require(packManager.state() == verdad::SemanticPackState::Ready &&
                packManager.installedBytes() > 3,
            "verified semantic pack activates atomically");
    {
        std::ofstream worker(packSource / "bin" / "verdad-semantic-worker",
                             std::ios::binary | std::ios::trunc);
        worker << "abd";
    }
    packError.clear();
    require(!packManager.installFromDirectory(packSource.string(), packError) &&
                packManager.state() == verdad::SemanticPackState::Ready,
            "corrupt semantic pack is rejected without disturbing the active pack");
    {
        std::ofstream worker(std::filesystem::path(packManager.activePackDirectory()) /
                                 "bin" / "verdad-semantic-worker",
                             std::ios::binary | std::ios::trunc);
        worker << "abd";
    }
    packManager.refresh();
    require(packManager.state() == verdad::SemanticPackState::Error,
            "an installed pack is reverified and corruption is reported");
    require(packManager.remove(packError) &&
                packManager.state() == verdad::SemanticPackState::NotInstalled,
            "semantic pack removal preserves lexical availability");

    verdad::SemanticSearchService cancelledSemantic((dir / "cancelled-semantic").string());
    cancelledSemantic.setEncoder(
        std::make_shared<verdad::DeterministicSemanticEncoder>(32));
    semanticCancel.store(true);
    semanticError.clear();
    require(!cancelledSemantic.buildIndex("en", "TEST", "fixture-v1",
                                          semanticPassages, {}, &semanticCancel,
                                          semanticError) &&
                semanticError.find("cancelled") != std::string::npos,
            "semantic index build cancellation is reported without activation");

    verdad::SemanticSearchService resumedSemantic((dir / "resumed-semantic").string());
    resumedSemantic.setEncoder(std::make_shared<verdad::DeterministicSemanticEncoder>(32));
    const std::vector<verdad::SemanticPassage> resumePassages{
        {"Genesis 1:1", "light"},
        {"Genesis 1:2", "waters"},
        {"Exodus 1:1", "names"}
    };
    semanticError.clear();
    require(!resumedSemantic.buildIndex(
                "en", "TEST", "fixture-v1", resumePassages,
                [](size_t completed, size_t) { return completed < 2; },
                nullptr, semanticError),
            "semantic build can be cancelled at a book checkpoint");
    require(resumedSemantic.indexCheckpointAvailable("en", "TEST") &&
                !resumedSemantic.indexReady("en", "TEST"),
            "a checkpoint is reported as incomplete rather than ready");
    size_t resumedAt = 0;
    bool firstProgress = true;
    semanticError.clear();
    require(resumedSemantic.buildIndex(
                "en", "TEST", "fixture-v1", resumePassages,
                [&](size_t completed, size_t) {
                    if (firstProgress) {
                        resumedAt = completed;
                        firstProgress = false;
                    }
                    return true;
                }, nullptr, semanticError) && resumedAt == 2,
            "semantic index generation resumes from the last completed book: " +
                semanticError);
    require(resumedSemantic.indexReady("en", "TEST") &&
                !resumedSemantic.indexCheckpointAvailable("en", "TEST"),
            "only the completed active vector file is reported as ready");

    verdad::TopicSearchProvider topics((dir / "topic_index.db").string());
    std::vector<verdad::TopicDocument> topicDocuments;
    topicDocuments.push_back(verdad::TopicSearchProvider::documentFromSwordEntry(
        "CARE", "Trust and care", R"(<ref osisRef="Phil.4.6" />)"));
    topicDocuments.push_back(verdad::TopicSearchProvider::documentFromSwordEntry(
        "ANXIETY", "See CARE", R"(<ref target="Nave:CARE">CARE</ref>)"));
    topicDocuments.push_back(verdad::TopicSearchProvider::documentFromSwordEntry(
        "FORGIVENESS", "Forgiving enemies",
        R"(<ref osisRef="Matt.5.44" /><ref osisRef="Luke.23.34" />)"));
    topicDocuments.push_back(verdad::TopicSearchProvider::documentFromSwordEntry(
        " Forgiveness ", "Duplicate normalized title",
        R"(<ref osisRef="Mark.11.25" />)"));
    std::string topicError;
    require(topics.rebuild("nave-fixture-v1", topicDocuments, topicError),
            "build topic index: " + topicError);
    require(topics.readyForSignature("nave-fixture-v1"),
            "topic index signature is recorded");
    const auto anxietyHits = topics.search("anxiety");
    require(!anxietyHits.empty() && anxietyHits.front().reference == "Philippians 4:6" &&
                !anxietyHits.front().exactTopic,
            "Nave redirect resolves to the target topic without an exact-topic boost");
    const auto forgivenessHits = topics.search("forgiveness");
    require(forgivenessHits.size() == 3 && forgivenessHits.front().exactTopic,
            "exact Nave topic merges duplicate normalized titles and references");
    require(!topics.search("enemies").empty() && topics.search("enemies", 0, false).empty(),
            "title-only topic lookup ignores description matches");
    require(topics.databaseBytes() > 0 && topics.databaseBytes() < 15ULL * 1024ULL * 1024ULL,
            "topic index stays separate and below the size ceiling");

    const auto source = dir / "fixture.md";
    {
        std::ofstream out(source);
        out << "# A\nrail\n# B\nrailing accusation\n# C\nrailer\n"
               "# D\nrain\n# E\nfail\n# F\nruler\n# G\nreviler\n"
               "# H\nreviled\n# I\nfrail\n# J\nfaith\n# K\nfaithful\n"
               "# L\nholy spirit\n# M\nholy ghost\n# N\nevil spirit\n"
               "# O\nfig\n# P\nolive\n# Q\nsword\n# R\narmor\n"
               "# S\narmour\n# T\ncafé\n# U\nrailers\n# V\nrailings\n";
    }
    verdad::ImportedModuleManager imports;
    require(imports.load((dir / "imports.db").string(), (dir / "imports").string()),
            "open imported module store");
    auto imported = imports.importPaths({source.string()}, {});
    require(imported.importedCount() == 1, "import Markdown fixture");
    const auto module = imported.files.front().moduleName;
    verdad::SearchIndexer indexer((dir / "search.db").string(), &imports);
    require(indexer.indexBackendAvailable(), "open FTS search backend");
    indexer.synchronizeModules(imports.modules());
    verdad::SearchIndexer::SearchRequest request;
    request.moduleName = module;

    const std::set<std::string> prefixes{"A", "B", "C", "U", "V"};
    expect(indexer.searchWordDirect(request, "rail*"), prefixes, "direct prefix");
    expect(indexer.searchWordDirect(request, "rail* accusation"), {"B"}, "direct AND");
    expect(indexer.searchWordDirect(request, "rail"), {"A"}, "direct whole word");

    indexer.queueModuleIndex(module);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!indexer.isModuleIndexed(module) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(indexer.isModuleIndexed(module), "index fixture: " + indexer.moduleIndexError(module));

    verdad::SemanticSearchService backgroundSemantic(
        (dir / "background-semantic").string());
    backgroundSemantic.setEncoder(
        std::make_shared<verdad::DeterministicSemanticEncoder>(32));
    indexer.setSemanticSearchService(&backgroundSemantic);
    const auto queueStarted = std::chrono::steady_clock::now();
    require(indexer.queueSemanticIndex("en", module),
            "queue semantic indexing on the persistent background worker");
    require(std::chrono::steady_clock::now() - queueStarted <
                std::chrono::milliseconds(250),
            "queueing semantic indexing must not perform the build synchronously");
    auto semanticStatus = indexer.semanticIndexStatus("en", module);
    const auto semanticDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (semanticStatus.state !=
               verdad::SearchIndexer::SemanticIndexBuildState::Error &&
           std::chrono::steady_clock::now() < semanticDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        semanticStatus = indexer.semanticIndexStatus("en", module);
    }
    require(semanticStatus.state ==
                verdad::SearchIndexer::SemanticIndexBuildState::Error &&
                semanticStatus.error.find("Bible") != std::string::npos &&
                !indexer.hasSemanticIndexWork(),
            "background semantic failures expose a durable error state");
    indexer.clearSemanticIndexBuildStatus();
    require(indexer.semanticIndexStatus("en", module).state ==
                verdad::SearchIndexer::SemanticIndexBuildState::NotBuilt,
            "clearing a removed pack also clears transient semantic errors");
    indexer.setSemanticSearchService(nullptr);

    expect(indexer.searchWord(request, "rail*"), prefixes, "indexed prefix");
    expect(indexer.searchWord(request, "RAIL*,"), prefixes, "case and punctuation");
    expect(indexer.searchWord(request, "rail* accusation"), {"B"}, "indexed AND");
    expect(indexer.searchWord(request, "rail"), {"A"}, "indexed whole word");
    expect(indexer.searchWord(request, "holy spirit", true), {"L"}, "exact phrase");
    expect(indexer.searchWord(request, "*"), {}, "bare wildcard");
    expect(indexer.searchWord(request, "cafe*"), {"T"}, "accent insensitive prefix");

    expect(indexer.searchSmart(request, "rail"), {"A", "B", "C", "H", "U", "V"},
           "known rail excludes rain, fail, ruler, and frail");
    expect(indexer.searchSmart(request, "railer"), {"C", "G", "U"},
           "rare railer retains synonyms without ruler");
    expect(indexer.searchSmart(request, "rail*"), prefixes, "explicit prefix skips expansions");
    expect(indexer.searchSmart(request, "railer accusation"), {}, "no correction when AND is empty");
    expect(indexer.searchSmart(request, "holy spirit"), {"L", "M"}, "synonym phrase");
    expect(indexer.searchSmart(request, "\"holy spirit\""), {"L"},
           "quoted phrase is not broadened by synonyms or prefixes");
    expect(indexer.searchSmart(request, "faith -faithful"), {"J"},
           "unary negation excludes matching results");
    expect(indexer.searchSmart(request, "fig"), {"O"}, "fig is not olive");
    expect(indexer.searchSmart(request, "armor"), {"R", "S"}, "armor is not sword");
    expect(indexer.searchSmart(request, "faiht"), {"J"}, "unknown transposed word");
    expect(indexer.searchSmart(request, "what does the Bible say about faith?"),
           {"J", "K"}, "natural-language wrapper terms are soft");
    expect(indexer.searchSmart(request, "rail accusation"), {"B"},
           "a synonym group with a prefix still requires every word");

    // Each assistance level must add something the one below it lacks.
    const verdad::SearchIndexer::SmartSearchOptions spellingLevel(true, false, false, false);
    const verdad::SearchIndexer::SmartSearchOptions synonymsLevel(true, true, true, false);
    expect(indexer.searchSmart(request, "holy spirit", "en", 0, false, spellingLevel), {"L"},
           "Spelling level adds no synonyms");
    expect(indexer.searchSmart(request, "holy spirit", "en", 0, false, synonymsLevel),
           {"L", "M"}, "Synonyms level adds synonyms");
    expect(indexer.searchSmart(request, "rail", "en", 0, false, spellingLevel), {"A"},
           "Spelling level adds no partial words");
    expect(indexer.searchSmart(request, "what does the Bible say about faith?", "en", 0,
                               false, synonymsLevel),
           {}, "only Smart treats question wording as optional");

    verdad::SearchIndexer::SmartSearchOptions exact;
    exact.spellingCorrection = false;
    exact.includeSynonyms = false;
    exact.partialWordMatching = false;
    exact.fuzzyExpansion = true;
    expect(indexer.searchSmart(request, "faiht", "en", 0, true, exact), {},
           "fuzzy must not bypass disabled spelling");
    expect(indexer.searchSmart(request, "rail*", "en", 0, true, exact), prefixes,
           "explicit prefix works without assistance");
    exact.spellingCorrection = true;
    expect(indexer.searchSmart(request, "railer", "en", 0, true, exact), {"C"},
           "spelling-only protects rare valid words");

    expect(indexer.searchRegex(request, R"(\brail\w*)"), prefixes, "regex prefix");
    expect(indexer.searchRegexDirect(request, R"(\brail\w*)"), prefixes, "direct regex prefix");
    expect(indexer.searchRegex(request, "rail*"), {"A", "B", "C", "D", "I", "U", "V"},
           "regex repetition and substring semantics");
    expect(indexer.searchRegex(request, "rail"), {"A", "B", "C", "I", "U", "V"},
           "unanchored regex includes word interiors");
    auto snippets = indexer.searchWord(request, "rail*");
    for (const auto& result : snippets) {
        require(result.text.find("searchhit") != std::string::npos,
                "prefix snippet missing highlight: " + result.title);
        if (result.title == "C") {
            require(result.text.find(">railer</span>") != std::string::npos,
                    "prefix highlights the complete word");
        }
    }
    auto smartSnippets = indexer.searchSmart(request, "railer");
    for (const auto& result : smartSnippets) {
        require(result.text.find("searchhit") != std::string::npos,
                "smart snippet missing original/synonym highlight: " + result.title);
    }

    sqlite3* fixtureDb = nullptr;
    require(sqlite3_open((dir / "search.db").string().c_str(), &fixtureDb) == SQLITE_OK &&
                fixtureDb,
            "open fixture database for Bible-only fallback setup");
    require(sqlite3_exec(fixtureDb,
                         "UPDATE library_entries SET resource_type='bible'",
                         nullptr, nullptr, nullptr) == SQLITE_OK,
            "mark fixture rows as Bible candidates");
    sqlite3_close(fixtureDb);

    verdad::SemanticSearchService fallbackSemantic((dir / "fallback-semantic").string());
    fallbackSemantic.setEncoder(
        std::make_shared<verdad::DeterministicSemanticEncoder>(32));
    fallbackSemantic.setEnabled(true);
    semanticError.clear();
    require(fallbackSemantic.buildIndex(
                "en", module, "fallback-v1", {{"Genesis 1:1", "faith"}},
                {}, nullptr, semanticError),
            "prepare semantic worker-failure fallback fixture: " + semanticError);
    fallbackSemantic.setEncoder(std::make_shared<verdad::RestartingSemanticEncoder>(
        std::make_shared<FailingQueryEncoder>(),
        []() { return std::make_shared<FailingQueryEncoder>(); }));
    indexer.setSemanticSearchService(&fallbackSemantic);
    auto bibleRequest = request;
    bibleRequest.resourceTypes = {"bible"};
    expect(indexer.searchSmart(bibleRequest, "faith", "en", 0, false), {"J", "K"},
           "semantic worker failure falls back to enhanced lexical results");
    indexer.setSemanticSearchService(nullptr);

    using verdad::smart_search::RetrievalSource;
    std::vector<verdad::smart_search::WeightedRankList> rankedLists{
        {RetrievalSource::OriginalTerms, 2.5, {"exact", "shared"}},
        {RetrievalSource::AutomaticPrefix, 0.6, {"prefix", "shared"}}
    };
    const auto fused = verdad::smart_search::fuseRankedResults(rankedLists);
    require(fused.size() == 3 && fused[0] == "shared" && fused[1] == "exact" &&
                fused[2] == "prefix",
            "weighted RRF must favor corroboration and original terms");
    const std::vector<verdad::smart_search::WeightedRankList> tiedLists{
        {RetrievalSource::OriginalTerms, 1.0, {"lexical"}, 1},
        {RetrievalSource::Semantic, 1.0, {"semantic"}, 0}
    };
    const auto tied = verdad::smart_search::fuseRankedResults(tiedLists);
    require(tied.size() == 2 && tied.front() == "lexical",
            "equal RRF scores prefer original-term coverage before semantic rank");
    const std::vector<verdad::smart_search::WeightedRankList> canonicalLists{
        {RetrievalSource::NaveExpandedTopic, 1.0, {"later"}},
        {RetrievalSource::NaveExpandedTopic, 1.0, {"earlier"}}
    };
    const auto canonical = verdad::smart_search::fuseRankedResults(
        canonicalLists, 0, 60.0, {{"later", 10}, {"earlier", 2}});
    require(canonical.size() == 2 && canonical.front() == "earlier",
            "equal non-lexical RRF scores use canonical Scripture order");
    std::vector<verdad::smart_search::WeightedRankList> tieredLists{
        {RetrievalSource::OriginalTerms, 1.0, {"strict-a", "strict-b"}, 0, 2},
        {RetrievalSource::RelaxedTerms, 5.0, {"relaxed"}, 0, 3},
        {RetrievalSource::Semantic, 5.0, {"semantic-only", "strict-b"}, 0, 1, true}
    };
    const auto tiered = verdad::smart_search::fuseRankedResults(tieredLists);
    require(tiered == std::vector<std::string>{"strict-b", "strict-a", "relaxed"},
            "boost lists reorder within a tier but never add results or lift tiers");
    tieredLists.push_back(
        {RetrievalSource::NaveExactTopic, 0.01, {"strict-a", "topic-only"}, 0, 2, true, true});
    const auto promoted = verdad::smart_search::fuseRankedResults(tieredLists);
    require(promoted == std::vector<std::string>{"strict-a", "strict-b", "relaxed"},
            "named-topic members sort first within their tier");

    const auto synonymsPlan = verdad::smart_search::buildSmartQueryPlan(
        "what does the Bible say about faith?", "en", {},
        {true, true, true, false});
    require(synonymsPlan.softTerms.empty() && synonymsPlan.coreTerms.size() == 7,
            "below Smart every typed word is required");
    const auto relaxedPlan = verdad::smart_search::buildSmartQueryPlan(
        "do not worry about tomorrow", "en");
    require(relaxedPlan.coreTerms.size() == 3 && relaxedPlan.relaxedSources.size() == 3 &&
                relaxedPlan.phrase == "not worry about tomorrow",
            "Smart plans one relaxed query per droppable core term");

    const auto queryPlan = verdad::smart_search::buildSmartQueryPlan(
        "what does the Bible say about faith?", "en");
    require(queryPlan.coreTerms.size() == 1 && queryPlan.coreTerms.front() == "faith",
            "Smart query planner must isolate the core concept");
    const auto protectedPlan = verdad::smart_search::buildSmartQueryPlan(
        "\"holy spirit\" -evil", "en");
    require(protectedPlan.quotedTerms == std::vector<std::string>{"holy spirit"} &&
                protectedPlan.excludedTerms == std::vector<std::string>{"evil"},
            "Smart query planner preserves quoted phrases and exclusions");
}

} // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path() /
        ("verdad-search-tests-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        std::filesystem::create_directories(dir);
        runFoldingChecks();
        runOriginalLanguageChecks(dir / "original-languages");
        run(dir);
        std::filesystem::remove_all(dir);
        std::cout << "Search regression checks passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        std::filesystem::remove_all(dir);
        return 1;
    }
}
