#include "project/AiServices.h"
#include "project/ChatClient.h"
#include "project/Digest.h"
#include "project/DraftText.h"
#include "project/Drafter.h"
#include "project/GreekSource.h"
#include "project/ProjectDatabase.h"

#ifdef VERDAD_TEST_HTTP
#include "HttpTestServer.h"
#endif

#include <sqlite3.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace verdad;

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

Json object(std::vector<std::pair<std::string, Json>> members) {
    Json out = Json::object();
    for (auto& member : members) out.set(member.first, std::move(member.second));
    return out;
}

// --- The text of drafts ----------------------------------------------------

void testDraftText() {
    expect(cleanDraftText("  Che\n ro\xE2\x80\x99y  \xC2\xA0he'i ", "gn") == "Che ro'y he'i",
           "spaces and the glottal stop");
    expect(cleanDraftText("\xE2\x80\x98" "Ejumi\xE2\x80\x99 he'i", "gn") ==
               "\xE2\x80\x98" "Ejumi\xE2\x80\x99 he'i",
           "quotation marks stay as they are");
    expect(cleanDraftText("l\xE2\x80\x99" "eau", "fr") == "l\xE2\x80\x99" "eau",
           "other languages keep their apostrophe");
    expect(cleanDraftText("ha\xCC\x83 g\xCC\x83", "gn") == "h\xC3\xA3 g\xCC\x83",
           "letters are composed");

    std::vector<DraftedVerse> verses;
    std::string error;
    auto read = [&](const std::string& answer) {
        return readDraftAnswer(answer, {3, 4}, "gn", verses, error);
    };
    const std::string good = R"({"verses":[{"number":4,"text":"mokoi","unsure":[" ty "]},)"
                             R"({"number":3,"text":"petei","unsure":[]}]})";
    expect(read(good) && verses.size() == 2 && verses[0].number == 3 &&
               verses[0].text == "petei" && verses[1].unsure == std::vector<std::string>{"ty"},
           "an answer is read and put in order");
    expect(read("Here it is:\n```json\n" + good + "\n```"), "words around the answer");
    const std::pair<const char*, const char*> bad[] = {
        {"sorry", "form"},
        {"{\"verses\": 3}", "form"},
        {R"({"verses":[{"number":3,"text":"a"}]})", "verse 4 is missing"},
        {R"({"verses":[{"number":3,"text":"a"},{"number":3,"text":"b"}]})", "repeated"},
        {R"({"verses":[{"number":3,"text":"a"},{"number":5,"text":"b"}]})", "asked for"},
        {R"({"verses":[{"number":3,"text":"a"},{"number":4,"text":"  "}]})", "empty"},
        {R"({"verses":[{"number":3,"text":"a"},{"number":4,"text":"b\ufffd"}]})", "damaged"},
        {R"({"verses":[{"number":3,"text":"a"},{"number":4,"text":"b)", "form"},
    };
    for (const auto& item : bad) {
        error.clear();
        expect(!read(item.first) && contains(error, item.second) && verses.empty(),
               std::string("refused: ") + item.first + " -> " + error);
    }
}

void testChecks() {
    const std::string greek = "\xE1\xBC\x80\xCE\xBA\xCE\xBF\xCF\x8D\xCE\xB5\xCF\x84\xCE\xB5 "
                              "\xE1\xBC\xB0\xCE\xB4\xCE\xBF\xCF\x8D";
    const std::string english = "Hearken; Behold, there went out a sower to sow:";
    auto found = [&](const std::string& text, std::vector<std::string> unsure = {},
                     const std::string& language = "gn") {
        std::string out;
        for (const auto& problem : checkDraft({3, text, unsure}, language, greek, english)) {
            out += problem.check + (problem.serious ? "! " : " ");
            expect(!draftCheckVersion(problem.check).empty(), "version of " + problem.check);
        }
        return out;
    };
    expect(found("\xC3\x91" "ahendumi g\xCC\x83 \xE1\xBB\xB9'a").empty(), "a good draft");
    expect(found("Pehendumi z\xC4\x8D") == "characters ", "letters that aren't Guarani");
    expect(found("Pehendumi \xCE\xB1\xCE\xB2", {}, "es") == "characters ", "Greek left behind");
    expect(found("Pehendumi z\xC4\x8D", {}, "cs").empty(), "letters of other languages");
    expect(found("Ko'\xC3\xA1pe there went out a sower") == "english! ", "English left behind");
    expect(found("a sower to sow oho").empty(), "a few English words may be names");
    expect(found("Ha") == "length ", "very short");
    expect(found(std::string(200, 'a')) == "length ", "very long");
    expect(found("Pehendumi ty", {"ty"}) == "unsure ", "words the model isn't sure of");
}

// --- What services send and expect -----------------------------------------

void testRequests() {
    ChatRequest request;
    request.model = "m";
    request.text = "hello";
    expect(chatRequestJson(request).dump() ==
               R"({"messages":[{"content":"hello","role":"user"}],"model":"m"})",
           "only what was asked for is sent");
    request.instructions = "be brief";
    request.effort = "low";
    request.maxTokens = 50;
    request.schema = draftAnswerSchema();
    const Json json = chatRequestJson(request);
    expect(json.find("messages")->items()[0].text("role") == "system", "instructions first");
    expect(json.text("reasoning_effort") == "low" && json.find("max_tokens")->integer() == 50,
           "thinking and token limit");
    expect(json.find("response_format")->text("type") == "json_schema", "form of the answer");
}

void testReplies() {
    auto outcome = [](long status, const std::string& body) {
        return readChatReply(status, body).outcome;
    };
    const ChatReply good = readChatReply(200,
        R"({"choices":[{"finish_reason":"stop","message":{"content":"hi"}}],)"
        R"("usage":{"prompt_tokens":10,"completion_tokens":5,"total_tokens":40,"cost":0.25}})");
    expect(good.outcome == ChatOutcome::Answered && good.text == "hi", "an answer");
    expect(good.inputTokens == 10 && good.outputTokens == 30 && near(good.cost, 0.25),
           "thinking counts as output");
    expect(good.thinkingTokens == 25, "thinking that only the total has");
    const ChatReply unknown =
        readChatReply(200, R"({"choices":[{"message":{"content":"hi"}}]})");
    expect(unknown.cost < 0.0 && unknown.thinkingTokens < 0, "an unknown cost");
    expect(readChatReply(200,
        R"({"choices":[{"finish_reason":"length","message":{"content":""}}],)"
        R"("usage":{"prompt_tokens":10,"completion_tokens":900,"total_tokens":910,)"
        R"("completion_tokens_details":{"reasoning_tokens":880}}})").thinkingTokens == 880,
           "thinking as OpenRouter reports it");

    auto finished = [&](const std::string& reason) {
        return outcome(200, R"({"choices":[{"finish_reason":")" + reason +
                                R"(","message":{"content":"half"}}]})");
    };
    expect(finished("length") == ChatOutcome::CutOff, "cut off");
    expect(finished("content_filter") == ChatOutcome::Refused, "filtered");
    expect(finished("RECITATION") == ChatOutcome::Refused, "too close to existing text");
    expect(outcome(200, R"({"choices":[{"message":{"content":null}}]})") ==
               ChatOutcome::BadReply, "empty");
    expect(outcome(200, "<html>") == ChatOutcome::BadReply, "not JSON");

    // Errors as Gemini and OpenRouter really send them.
    const ChatReply badKey = readChatReply(400,
        R"([{"error":{"code":400,"message":"API key not valid. Please pass a valid API key.",)"
        R"("status":"INVALID_ARGUMENT"}}])");
    expect(badKey.outcome == ChatOutcome::BadKey && contains(badKey.message, "not valid"),
           "Gemini puts errors in a list");
    expect(outcome(200, R"({"error":{"code":429,"message":"slow down"}})") == ChatOutcome::Busy,
           "OpenRouter can hide an error in a good status");
    expect(outcome(200, R"({"choices":[{"error":{"code":502,"message":"x"}}]})") ==
               ChatOutcome::Busy, "or in a choice");
    expect(outcome(403, R"({"error":{"message":"x","metadata":{"flagged_input":"y"}}})") ==
               ChatOutcome::Refused, "moderation isn't a bad key");
    const std::pair<long, ChatOutcome> statuses[] = {
        {400, ChatOutcome::BadRequest}, {401, ChatOutcome::BadKey},
        {402, ChatOutcome::NoCredit},   {403, ChatOutcome::BadKey},
        {404, ChatOutcome::NoModel},    {408, ChatOutcome::Busy},
        {429, ChatOutcome::Busy},       {500, ChatOutcome::Busy},
    };
    for (const auto& [status, expected] : statuses) {
        expect(outcome(status, "") == expected, "status " + std::to_string(status));
        expect(!readChatReply(status, "").message.empty(), "a message for the user");
    }
}

void testModelList() {
    std::vector<AiModel> models;
    std::string error;
    expect(readModelList(
               R"({"data":[{"id":"z/writer","pricing":{"prompt":"0.000004","completion":"0.00002"},)"
               R"("architecture":{"output_modalities":["text"]}},)"
               R"({"id":"a/painter","architecture":{"output_modalities":["image","text"]}},)"
               R"({"id":"z/writer:batch"},{"id":"models/gemini-x"},)"
               R"({"id":"models/gemini-embedding-1"}]})",
               models, error) && models.size() == 2,
           "models that write text");
    if (models.size() == 2) {
        expect(models[0].id == "gemini-x" && models[0].inputPrice < 0.0, "a Gemini model");
        expect(models[1].id == "z/writer" && near(models[1].inputPrice, 4.0) &&
                   near(models[1].outputPrice, 20.0), "prices per million");
    }
    expect(!readModelList("{}", models, error) && !error.empty(), "not a list");
}

// --- Settings --------------------------------------------------------------

/// The models as "service/model+effort", with a star for the ones that are on
/// and what is missing.
std::string modelText(const AiSettings& settings) {
    std::string out;
    for (std::size_t i = 0; i < settings.models.size(); ++i) {
        const DraftingModel& model = settings.models[i];
        out += (model.on ? "*" : "") + model.service + "/" + model.model;
        if (!model.effort.empty()) out += "+" + model.effort;
        const std::string problem = settings.problemWith(i);
        out += (problem.empty() ? "" : " (" + problem + ")") + "; ";
    }
    return out;
}

void testSettings(const std::filesystem::path& directory) {
    const auto path = directory / "config" / "ai-services.conf";
    AiSettings settings;
    std::string error;
    expect(loadAiSettings(path, settings, error) && settings.models[0].on &&
               settings.models[0].service == "gemini" && !settings.models[1].on,
           "one model without a file");
    expect(settings.models[0].pricesKnown() && settings.problemWith(0) == "no API key yet",
           "only the key is missing");

    settings.find("gemini")->key = " abcdefgh\nijklmnop ";
    settings.find("other")->url = "https://example.org/v1";
    settings.models[0] = {true, "other", "m\nmodel1.service=gemini", "low", 0.125, 3.0};
    settings.models[1].on = true;
    settings.models[1].model = "g";
    settings.models[3] = {false, "ollama", "local", "", 0.0, 0.0};
    expect(saveAiSettings(path, settings, error), "save: " + error);
    expect(saveAiSettings(path, settings, error), "save again: " + error);
#ifndef _WIN32
    const auto allowed = std::filesystem::status(path).permissions();
    expect((allowed & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) ==
               std::filesystem::perms::none, "only the user can read the keys");
#endif
    AiSettings loaded;
    expect(loadAiSettings(path, loaded, error), "load: " + error);
    expect(modelText(loaded) == "*other/m model1.service=gemini+low; *gemini/g (no price yet); "
                                "gemini/ (no model chosen yet); ollama/local; ",
           "four models: " + modelText(loaded));
    expect(loaded.find("gemini")->key == "abcdefghijklmnop", "the key is cleaned");
    expect(loaded.find("other")->url == "https://example.org/v1" &&
               near(loaded.models[0].inputPrice, 0.125) && near(loaded.models[0].outputPrice, 3.0),
           "a service of one's own");

    // Drafts of the same model can only be told apart by how long it thinks.
    loaded.models[1] = loaded.models[0];
    loaded.models[2] = loaded.models[0];
    loaded.models[2].effort = "high";
    expect(loaded.problemWith(1) == "the same as model 1" && loaded.problemWith(2).empty(),
           "the same model twice");
    loaded.models[0].on = false;
    expect(loaded.problemWith(1).empty(), "a model that is off isn't in the way");

    // The file as it was with one model for each service.
    std::ofstream(path) << "service=openrouter\ngemini.key=k1\ngemini.model=g\ngemini.effort=high\n"
                           "gemini.input_price=1\ngemini.output_price=2\nopenrouter.key=k2\n"
                           "openrouter.model=a/b\nopenrouter.effort=low\n"
                           "openrouter.input_price=3\nopenrouter.output_price=4\n"
                           "ollama.url=http://localhost:11434/v1\nollama.model=\n"
                           "other.url=\nother.model=\n";
    expect(loadAiSettings(path, loaded, error) &&
               modelText(loaded) == "*openrouter/a/b+low; gemini/g+high; "
                                    "openrouter/ (no model chosen yet); "
                                    "openrouter/ (no model chosen yet); " &&
               near(loaded.models[0].inputPrice, 3.0) && near(loaded.models[1].outputPrice, 2.0) &&
               loaded.find("gemini")->key == "k1" && loaded.find("openrouter")->key == "k2",
           "older settings still work: " + modelText(loaded));

    // Somebody who can edit the file must not be able to send a key elsewhere.
    std::ofstream(path, std::ios::app) << "gemini.url=https://evil.example/v1\n";
    expect(loadAiSettings(path, loaded, error) &&
               contains(loaded.find("gemini")->url, "googleapis.com"),
           "the address of a known service is fixed");

    expect(keyHint("abcdefghijklmnop") == "...mnop" && keyHint("short") == "...", "key hint");
    auto accepted = [&](const std::string& url, bool key) {
        return checkServiceUrl(url, key, error);
    };
    expect(accepted("https://example.org/v1", true) && accepted("http://localhost:11434/v1", true) &&
               accepted("http://127.0.0.1:80", true) && accepted("http://[::1]:80/v1", true) &&
               accepted("http://example.org/v1", false),
           "good addresses");
    expect(!accepted("http://example.org/v1", true), "no key without encryption");
    expect(!accepted("http://localhost.example.org/v1", true), "a name that only looks local");
    expect(!accepted("http://localhost@example.org/v1", true), "a name in the address");
    expect(!accepted("file:///etc/passwd", false) && !accepted("https://", false) &&
               !accepted("https://a b", false), "bad addresses");
}

// --- Drafting --------------------------------------------------------------

constexpr int kChapter = 41004000;

/// Mark 4 with 30 short verses, of which every seventh ends a sentence, and
/// two verses of chapter 5.
void writeGreek(const std::filesystem::path& path) {
    sqlite3* db = nullptr;
    sqlite3_open(path.u8string().c_str(), &db);
    std::string sql =
        "CREATE TABLE metadata(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
        "INSERT INTO metadata VALUES('text_id','TR1894'),('source_sha256','a'),"
        "('generator_version','1');"
        "CREATE TABLE books(number INTEGER PRIMARY KEY, name TEXT);"
        "INSERT INTO books VALUES(41,'Mark');"
        "CREATE TABLE verses(id INTEGER PRIMARY KEY, book INTEGER, chapter INTEGER, "
        "verse INTEGER, text TEXT);"
        "CREATE TABLE lexemes(strong TEXT PRIMARY KEY, lemma TEXT, gloss TEXT);"
        "INSERT INTO lexemes VALUES('G191','\xE1\xBC\x80\xCE\xBA\xCE\xBF\xCF\x8D\xCF\x89','I hear'),"
        "('G3588','\xE1\xBD\x81','the'),('G846','\xCE\xB1\xE1\xBD\x90\xCF\x84\xCF\x8C\xCF\x82','he');"
        "CREATE TABLE morphology(code TEXT PRIMARY KEY, description TEXT);"
        "INSERT INTO morphology VALUES('T-NSM','Nominative Singular Masculine'),"
        "('PRT-N','Participle'),('P-1AP',''),('F-3NSN',''),('S-1PASF','Plural'),"
        "('V-PAM-2P','Verb Second Person Plural Present Active Imperative');"
        "CREATE TABLE words(id INTEGER PRIMARY KEY, verse_id INTEGER, position INTEGER, "
        "surface TEXT, strong TEXT, morph TEXT);";
    auto verse = [&](int id, const std::string& text) {
        const std::string number = std::to_string(id);
        sql += "INSERT INTO verses VALUES(" + number + ",41," + std::to_string(id / 1000 % 1000) +
               "," + std::to_string(id % 1000) + ",'" + text + "');";
        // Verses 3 and 25 share a word that no other verse has.
        if (id % 1000 != 3) {
            sql += "INSERT INTO words VALUES(" + number + "001," + number +
                   ",1,'\xE1\xBD\x81','G3588','T-NSM');";
        }
        if (id % 1000 == 3 || id % 1000 == 25) {
            sql += "INSERT INTO words VALUES(" + number + "002," + number +
                   ",2,'\xE1\xBC\x80\xCE\xBA\xCE\xBF\xCF\x8D\xCE\xB5\xCF\x84\xCE\xB5','G191','V-PAM-2P');";
        }
    };
    for (int i = 1; i <= 30; ++i) {
        verse(kChapter + i, "\xCE\xBB\xCF\x8C\xCE\xB3\xCE\xBF\xCF\x82 " + std::to_string(i) +
                                (i % 7 == 0 ? "." : ","));
    }
    verse(41005001, "\xCE\xBA\xCE\xB1\xCE\xAF,");
    verse(41005002, "\xCE\xB3\xCE\xAC\xCF\x81.");
    sql += "INSERT INTO words VALUES(1,41005001,2,'a','G846','PRT-N'),(2,41005001,3,'b','G846','P-1AP'),"
           "(3,41005001,4,'c','G846','F-3NSN'),(4,41005001,5,'d','G846','S-1PASF');";
    char* problem = nullptr;
    sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &problem);
    expect(!problem, std::string("write the Greek text: ") + (problem ? problem : ""));
    sqlite3_free(problem);
    sqlite3_close(db);
}

/// Wording for a verse. Digits would be reported as unexpected characters.
std::string wording(int number, const std::string& start = "ayvu porã ") {
    return start + static_cast<char>('a' + number / 10) + static_cast<char>('a' + number % 10);
}

/// The verse numbers that a request asks for.
std::vector<int> askedFor(const ChatRequest& request) {
    std::vector<int> out;
    const auto at = request.text.rfind("Answer with ");
    std::string number;
    for (const char c : request.text.substr(at)) {
        if (c >= '0' && c <= '9') {
            number += c;
        } else if (!number.empty()) {
            out.push_back(std::stoi(number));
            number.clear();
        }
    }
    return out;
}

ChatReply answerFor(const std::vector<int>& numbers) {
    Json verses = Json::array();
    for (const int number : numbers) {
        verses.push(object({{"number", number}, {"text", wording(number)},
                            {"unsure", Json::array()}}));
    }
    ChatReply reply;
    reply.outcome = ChatOutcome::Answered;
    reply.text = object({{"verses", verses}}).dump();
    reply.inputTokens = 1000;
    reply.outputTokens = 100;
    return reply;
}

ChatReply failure(ChatOutcome outcome, double wait = 0.0) {
    ChatReply reply;
    reply.outcome = outcome;
    reply.message = "Trouble.";
    reply.waitSeconds = wait;
    return reply;
}

/// A project with a pretend service.
struct Bench {
    GreekSource greek;
    ProjectDatabase project;
    std::unique_ptr<Drafter> drafter;
    DraftOptions options;
    double limit = 5.0;  // dollars
    std::atomic<int> stop{Drafter::Continue};
    std::vector<ChatRequest> requests;
    std::vector<double> waits;
    std::vector<DraftProgress> news;
    std::vector<DraftLogEntry> log;
    std::function<ChatReply(const ChatRequest&)> service = [](const ChatRequest& request) {
        return answerFor(askedFor(request));
    };

    explicit Bench(const std::filesystem::path& greekPath) {
        std::string error;
        expect(greek.open(greekPath, error), "open the Greek text: " + error);
        expect(project.create(":memory:", "Test", "gn"), "make a project");
        project.setSource(greek.version(), [this](int verse) { return greek.fingerprint(verse); });
        project.add(makeRecord(RecordKind::Policy, 0, "lead",
                               object({{"reviewers", 1}, {"reviewers_flagged", 2},
                                       {"language_name", "Paraguayan Guaraní"},
                                       {"style", "Prefer native words."}})));
        renew();
        options.firstVerse = kChapter + 1;
        options.lastVerse = kChapter + 999;
        options.author = "lead";
        options.service = "test";
        options.model = "maker/Model 1.5";
        options.inputPrice = 4.0;
        options.outputPrice = 20.0;
    }

    void renew() {
        drafter = std::make_unique<Drafter>(project, greek, [](int verse) {
            return verse % 1000 == 9 ? "" : wording(verse % 1000, "In English ");
        });
    }

    DraftSummary run() {
        DraftBudget budget(limit);
        return drafter->run(
            drafter->plan(options), options, budget,
            [this](const ChatRequest& request) {
                requests.push_back(request);
                return service(request);
            },
            [this](double seconds) {
                waits.push_back(seconds);
                return stop == Drafter::Continue;
            },
            stop, [this](const DraftProgress& progress) { news.push_back(progress); },
            [this](const DraftLogEntry& entry) { log.push_back(entry); });
    }

    VerseState state(int number) {
        return project.verseResult(kChapter + number).state;
    }
};

std::string planText(const Bench& bench) {
    std::string out;
    for (const auto& passage : bench.drafter->plan(bench.options)) {
        out += bench.drafter->reference(passage) + " ";
    }
    return out;
}

void review(Bench& bench, int number, const std::string& action, Json more = Json::object()) {
    const int verse = kChapter + number;
    ProjectRecord draft;
    for (const auto& record : bench.project.recordsForVerse(verse)) {
        if (record.kind == RecordKind::Draft) draft = record;
    }
    more.set("action", action);
    more.set("about", draft.id);
    expect(bench.project.add(makeRecord(RecordKind::Review, verse, "ana", more)) ==
               ProjectDatabase::AddResult::Added,
           "review: " + bench.project.lastError());
}

void testPlanning(const std::filesystem::path& greek) {
    Bench bench(greek);
    // Sentences end at 7, 14, 21 and 28.
    expect(planText(bench) == "Mark 4:1-7 Mark 4:8-14 Mark 4:15-21 Mark 4:22-30 ",
           "passages end with a sentence: " + planText(bench));
    bench.options.lastVerse = 41005999;
    expect(contains(planText(bench), "Mark 4:22-30 Mark 5:1-2 "), "never across chapters");
    bench.options.lastVerse = kChapter + 1;
    expect(planText(bench) == "Mark 4:1 ", "one verse");
    const auto estimate = bench.drafter->estimate(bench.drafter->plan(bench.options), bench.options);
    expect(estimate.verses == 1 && estimate.requests == 1 && estimate.cost > 0.0, "estimate");
    auto cost = [&](const std::string& effort, double usual) {
        DraftOptions options = bench.options;
        options.effort = effort;
        options.usualThinking = usual;
        return bench.drafter->estimate(bench.drafter->plan(options), options).cost;
    };
    expect(cost("low", -1) < cost("", -1) && near(cost("", -1), cost("medium", -1)) &&
               cost("medium", -1) < cost("high", -1) && cost("high", -1) > 0.6 &&
               cost("high", 90000) <= estimate.most + 1e-9 && estimate.most > 0.64,
           "high thinking can use nearly all that is allowed");
    expect(near(cost("high", 500), cost("low", 500)) && cost("high", 500) < cost("low", -1),
           "earlier requests count more than a guess");

    const auto words = bench.greek.words(41005001);
    std::string parsing;
    for (const auto& word : words) parsing += word.parsing + "; ";
    expect(parsing == "Article Nominative Singular Masculine; Particle; "
                      "Personal Pronoun First Person Accusative Plural; "
                      "Reflexive Pronoun Third Person Nominative Singular Neuter; "
                      "Possessive Pronoun First Person Plural, Accusative Singular Feminine; ",
           "grammar in words: " + parsing);
}

void testDrafting(const std::filesystem::path& greek) {
    Bench bench(greek);
    const DraftSummary summary = bench.run();
    expect(summary.end == DraftSummary::End::Finished && summary.message.empty() &&
               summary.saved == 30 && summary.failed.empty(),
           "every verse is saved: " + summary.message);
    expect(bench.requests.size() == 4 && summary.inputTokens == 4000 &&
               summary.outputTokens == 400 && near(summary.spent, 4 * (0.004 + 0.002)),
           "tokens and cost are added up");
    expect(bench.state(1) == VerseState::ToReview && bench.state(30) == VerseState::ToReview,
           "the drafts wait for review");
    const auto runs = bench.project.liveRecords(RecordKind::Run);
    expect(runs.size() == 1 && runs[0].body.text("model") == "maker/Model 1.5" &&
               runs[0].body.text("run").compare(0, 10, "model-1-5-") == 0 &&
               runs[0].body.find("saved")->integer() == 30 &&
               runs[0].body.text("cost_usd") == "0.0240" &&
               contains(runs[0].body.text("instructions"), "Prefer native words.") &&
               runs[0].body.find("sources")->dump() == R"(["TR1894","KJV"])",
           "the run is described");
    const auto records = bench.project.recordsForVerse(kChapter + 1);
    expect(records.size() == 1 && records[0].body.text("text") == wording(1) &&
               records[0].body.text("source") == bench.greek.fingerprint(kChapter + 1),
           "a draft with its Greek");
    expect(bench.news.back().versesDone == 30 && bench.news.back().versesTotal == 30, "progress");

    const auto again = bench.run();
    expect(again.saved == 0 && bench.requests.size() == 4, "nothing left to draft");

    // The request says what to do and shows what is known.
    const ChatRequest& first = bench.requests[0];
    expect(contains(first.instructions, "into Paraguayan Guaraní") &&
               contains(first.instructions, "Textus Receptus"), "instructions");
    expect(contains(first.text, "KJV: " + wording(3, "In English ")) && contains(first.text, "I hear") &&
               contains(first.text, "Answer with these verses: 1, 2, 3, 4, 5, 6, 7."),
           "Greek words and English");
    expect(!contains(first.text, "KJV: \n"), "no empty English");
    expect(contains(bench.requests[1].text, "Translation: " + wording(7)),
           "the verses before show their new wording");
    expect(!contains(first.text, "Approved verses"), "nothing is approved yet");

    // Approved work becomes an example, and a rejection is answered.
    review(bench, 3, "accept");
    review(bench, 1, "accept");
    Json reasons = Json::array();
    reasons.push("meaning");
    review(bench, 25, "reject", object({{"reasons", reasons}, {"comment", "Not this word."}}));
    expect(bench.project.add(makeRecord(
               RecordKind::Term, 0, "lead",
               object({{"strong", "G191"}, {"wording", "ohendu"}, {"status", "approved"}}))) ==
               ProjectDatabase::AddResult::Added,
           "term: " + bench.project.lastError());
    bench.project.add(makeRecord(
        RecordKind::Term, 0, "lead",
        object({{"strong", "G3588"}, {"wording", "pe"}, {"status", "proposed"}})));
    bench.renew();
    expect(planText(bench) == "Mark 4:25 ", "only the rejected verse: " + planText(bench));
    bench.requests.clear();
    expect(bench.run().saved == 1 && bench.state(25) == VerseState::ToReview, "drafted again");
    const std::string text = bench.requests.empty() ? "" : bench.requests[0].text;
    expect(contains(text, "A reviewer rejected this draft: " + wording(25)) &&
               contains(text, "Reason: meaning; Not this word."), "the reasons are passed on");
    expect(contains(text, "- ἀκούω (G191): ohendu\n"), "agreed words");
    expect(!contains(text, "ὁ (G3588): pe"), "a suggestion isn't sent");
    bool kept = false;
    for (const auto& run : bench.project.liveRecords(RecordKind::Run)) {
        kept = kept || run.body.text("agreed_words") == "- ἀκούω (G191): ohendu\n";
    }
    expect(kept, "the run says which wordings it was given");
    expect(text.find("Translation: " + wording(3) + "\n") < text.find("Translation: " + wording(1) + "\n"),
           "the example with the same uncommon word comes first");
    bench.options.maxExamples = 1;
    expect(!contains(bench.drafter->request({{kChapter + 25}}, bench.options).text,
                     "Translation: " + wording(1) + "\n"), "a limit on examples");

    bench.options.which = DraftVerses::NotApproved;
    int verses = 0;
    for (const auto& passage : bench.drafter->plan(bench.options)) {
        verses += static_cast<int>(passage.verses.size());
    }
    expect(verses == 28, "approved verses are never drafted again");
}

void testChecksInRun(const std::filesystem::path& greek) {
    Bench bench(greek);
    bench.options.lastVerse = kChapter + 2;
    bench.service = [](const ChatRequest&) {
        ChatReply reply = answerFor({1, 2});
        reply.text = R"({"verses":[{"number":1,"text":"ayvu porã","unsure":["ayvu"]},)"
                     R"({"number":2,"text":"In English ac","unsure":[]}]})";
        return reply;
    };
    const auto summary = bench.run();
    expect(summary.saved == 2 && summary.withProblems == 2, "drafts with problems are saved");
    const auto first = bench.project.recordsForVerse(kChapter + 1);
    const auto second = bench.project.recordsForVerse(kChapter + 2);
    expect(first.size() == 2 && first[1].body.text("check") == "unsure" &&
               first[1].body.text("result") == "warn", "a warning");
    expect(second.size() == 2 && second[1].body.text("check") == "english" &&
               second[1].body.text("result") == "fail" &&
               second[1].body.find("important")->boolean() &&
               second[1].about() == second[0].id, "a serious problem");
    review(bench, 1, "accept");
    review(bench, 2, "accept");
    expect(bench.state(1) == VerseState::Approved && bench.state(2) == VerseState::SecondReview,
           "a serious problem needs a second reviewer");
}

void testTrouble(const std::filesystem::path& greek) {
    using End = DraftSummary::End;
    {
        Bench bench(greek);
        int calls = 0;
        bench.service = [&](const ChatRequest& request) {
            ++calls;
            if (calls == 1) return failure(ChatOutcome::Busy, 30.0);
            if (calls == 2) return failure(ChatOutcome::Offline);
            return answerFor(askedFor(request));
        };
        expect(bench.run().saved == 30 && bench.waits == std::vector<double>({30.0, 4.0}),
               "a busy service is asked again later");
    }
    {
        Bench bench(greek);
        bench.service = [](const ChatRequest&) { return failure(ChatOutcome::Busy); };
        const auto summary = bench.run();
        expect(summary.end == End::Error && bench.requests.size() == 6 && summary.saved == 0 &&
                   bench.project.liveRecords(RecordKind::Run).empty(),
               "give up in the end, and leave no empty run");
    }
    {
        Bench bench(greek);
        bench.service = [](const ChatRequest&) { return failure(ChatOutcome::Busy, 7200.0); };
        expect(bench.run().end == End::Error && bench.requests.size() == 1,
               "don't wait for hours");
    }
    for (const auto outcome : {ChatOutcome::BadKey, ChatOutcome::NoCredit, ChatOutcome::NoModel}) {
        Bench bench(greek);
        bench.service = [&](const ChatRequest& request) {
            return bench.requests.size() > 1 ? failure(outcome) : answerFor(askedFor(request));
        };
        const auto summary = bench.run();
        expect(summary.end == End::Error && summary.message == "Trouble." && summary.saved == 7 &&
                   bench.requests.size() == 2,
               "stop at once, and keep what is ready");
    }
    {
        Bench bench(greek);
        bench.service = [](const ChatRequest& request) {
            return request.schema.isNull() ? answerFor(askedFor(request))
                                           : failure(ChatOutcome::BadRequest);
        };
        expect(bench.run().saved == 30 && bench.requests.size() == 5,
               "a model that can't be held to a form");
    }
    {
        // Verse 5 can't be translated. The others must still be saved.
        Bench bench(greek);
        bench.options.lastVerse = kChapter + 7;
        bench.service = [](const ChatRequest& request) {
            const auto numbers = askedFor(request);
            for (const int number : numbers) {
                if (number == 5) return failure(ChatOutcome::Refused);
            }
            return answerFor(numbers);
        };
        const auto summary = bench.run();
        expect(summary.end == End::Finished && summary.saved == 6 && summary.failed.size() == 1 &&
                   summary.failed.count(kChapter + 5) == 1,
               "one refused verse doesn't hold up the rest");
        expect(bench.news.back().versesDone == 7, "progress counts failed verses");
    }
    {
        Bench bench(greek);
        bench.options.lastVerse = kChapter + 7;
        bench.service = [&](const ChatRequest& request) {
            auto numbers = askedFor(request);
            if (bench.requests.size() == 1) numbers.pop_back();
            return answerFor(numbers);
        };
        const auto summary = bench.run();
        expect(summary.saved == 7 && bench.requests.size() == 2 && summary.inputTokens == 2000,
               "an incomplete answer is asked for again, and paid for");
    }
    {
        Bench bench(greek);
        bench.service = [](const ChatRequest&) {
            ChatReply reply = answerFor({});
            reply.text = "I can't do that";
            return reply;
        };
        const auto summary = bench.run();
        expect(summary.end == End::Error && bench.requests.size() == 8 && summary.saved == 0,
               "don't pay for useless answers forever");
    }
}

/// An answer that reached the limit, with or without thinking.
ChatReply cutOff(std::int64_t written, std::int64_t thinking) {
    ChatReply reply = failure(ChatOutcome::CutOff);
    reply.inputTokens = 1000;
    reply.outputTokens = written;
    reply.thinkingTokens = thinking;
    return reply;
}

std::string logText(const Bench& bench) {
    std::string out;
    for (const auto& entry : bench.log) {
        out += entry.passage + " " + entry.effort + " " + entry.result + "; ";
    }
    return out;
}

void testCutOffAnswers(const std::filesystem::path& greek) {
    using End = DraftSummary::End;
    {
        // High leaves no room, whatever the length of the passage.
        Bench bench(greek);
        bench.options.effort = "high";
        bench.options.lastVerse = kChapter + 14;
        bench.service = [](const ChatRequest& request) {
            return request.effort == "high" ? cutOff(32000, 31990) : answerFor(askedFor(request));
        };
        const auto summary = bench.run();
        expect(logText(bench) == "Mark 4:1-7 high cut off; Mark 4:1-7 medium saved; "
                                 "Mark 4:8-14 medium saved; ",
               "less thinking, not shorter passages: " + logText(bench));
        expect(summary.end == End::Finished && summary.saved == 14 &&
                   contains(summary.advice, "medium"), "say that thinking was lowered");
        expect(near(bench.log[0].cost, 0.644) && bench.log[0].thinkingTokens == 31990 &&
                   contains(bench.log[0].message, "thinking"), "what the log says about it");
        const auto runs = bench.project.liveRecords(RecordKind::Run);
        expect(runs.size() == 1 && runs[0].body.text("effort") == "high" &&
                   runs[0].body.text("effort_lowered_to") == "medium" &&
                   runs[0].body.find("requests")->integer() == 3 &&
                   runs[0].body.find("thinking_tokens")->integer() == 31990,
               "the project keeps how the drafts were made");
    }
    for (const std::string effort : {"", "low", "medium", "high"}) {
        Bench bench(greek);
        bench.options.effort = effort;
        // Not every service says how much of the answer was thinking.
        bench.service = [](const ChatRequest&) { return cutOff(31900, -1); };
        const auto summary = bench.run();
        const std::size_t tries = effort == "low" ? 1 : 2;
        expect(summary.end == End::Error && bench.requests.size() == tries &&
                   summary.advice.empty() && contains(summary.message, "Mark 4:1-7: ") &&
                   contains(summary.message, "another model") &&
                   contains(summary.message, "less thinking") == (effort == "high"),
               "stop after the second time: " + summary.message);
    }
    {
        // A model that writes the same words again and again isn't thinking.
        Bench bench(greek);
        bench.service = [](const ChatRequest&) { return cutOff(32000, 0); };
        const auto summary = bench.run();
        expect(summary.end == End::Error && bench.requests.size() == 2 &&
                   bench.requests[1].effort.empty() && !contains(summary.message, "was thinking"),
               "don't blame the thinking: " + summary.message);
    }
    {
        // A service with a low limit of its own.
        Bench bench(greek);
        bench.options.lastVerse = kChapter + 7;
        bench.service = [](const ChatRequest& request) {
            const auto numbers = askedFor(request);
            return numbers.size() > 4 ? cutOff(500, 0) : answerFor(numbers);
        };
        expect(bench.run().saved == 7 && bench.requests.size() == 3 &&
                   bench.requests.back().effort.empty(),
               "a long answer without thinking is divided: " + logText(bench));
        bench.service = [](const ChatRequest&) { return cutOff(500, 0); };
        bench.options.which = DraftVerses::NotApproved;
        bench.requests.clear();
        expect(bench.run().end == End::Error && bench.requests.size() == 2,
               "but not again and again, if it costs money");
        bench.options.inputPrice = bench.options.outputPrice = 0.0;
        bench.requests.clear();
        bench.run();
        expect(bench.requests.size() == 8, "a free model may go on to single verses");
    }
    {
        Bench bench(greek);
        bench.service = [](const ChatRequest&) { return failure(ChatOutcome::TooSlow); };
        const auto summary = bench.run();
        expect(summary.end == End::Error && bench.requests.size() == 2 && bench.waits.empty() &&
                   summary.spent > 0.0 && bench.log[0].costGuessed,
               "an answer that never came isn't asked for six times, and may cost something");
    }
}

void testLog(const std::filesystem::path& greek, const std::filesystem::path& directory) {
    {
        Bench bench(greek);
        int calls = 0;
        bench.options.lastVerse = kChapter + 7;
        bench.service = [&](const ChatRequest& request) {
            if (++calls == 1) return failure(ChatOutcome::Busy);
            ChatReply reply = answerFor(askedFor(request));
            if (calls == 2) reply.text = "Sorry, " + std::string(1992, 'x') + "\xC3\xB1";
            return reply;
        };
        bench.run();
        expect(logText(bench) == "Mark 4:1-7  busy; Mark 4:1-7  not usable; Mark 4:1-7  saved; ",
               "every request is in the log: " + logText(bench));
        // The last letter has two bytes, and only one of them would fit.
        expect(bench.log[1].answer.size() == 1999, "only the start of a useless answer");
        expect(bench.log[2].verses == 7 && bench.log[2].answer.empty() &&
                   bench.log[2].model == "maker/Model 1.5" && !bench.log[2].run.empty(),
               "what the log says about a good answer");
        bench.log.clear();
        bench.options.which = DraftVerses::NotApproved;
        bench.service = [&](const ChatRequest&) {
            bench.stop = Drafter::AfterPassage;
            return failure(ChatOutcome::Busy);
        };
        bench.run();
        expect(bench.log.size() == 1, "waiting isn't a request");
    }

    const DraftLog log(directory / "log.jsonl");
    expect(log.entries().empty(), "no log yet");
    DraftLogEntry entry;
    entry.time = "2027-01-11T15:02:09Z";
    entry.run = "r";
    entry.service = "openrouter";
    entry.model = "m";
    entry.effort = "high";
    entry.passage = "Mark 1:1-12";
    entry.verses = 12;
    entry.seconds = 512.5;
    entry.inputTokens = 7000;
    entry.outputTokens = 32000;
    entry.cost = 0.668;
    entry.costGuessed = true;
    entry.result = "cut off";
    entry.message = "Oñepyrũ\n\"x\"";
    entry.answer = "{";
    std::string error;
    expect(log.add(entry, error), "write the log: " + error);
    entry.thinkingTokens = 20000;
    entry.effort.clear();
    entry.costGuessed = false;
    expect(log.add(entry, error), "write more");
    std::ofstream(directory / "log.jsonl", std::ios::app) << "{\"time\": \"half a li";
    const auto entries = log.entries();
    expect(entries.size() == 2 && entries[0].message == entry.message && entries[0].answer == "{" &&
               near(entries[0].seconds, 512.5) && near(entries[0].cost, 0.668) &&
               entries[0].costGuessed && entries[0].thinkingTokens == -1 &&
               entries[0].verses == 12 && entries[1].thinkingTokens == 20000 &&
               !entries[1].costGuessed && entries[1].effort.empty(),
           "read the log again");
    expect(near(usualThinking(entries, "openrouter", "m", "high"), 30800.0) &&
               near(usualThinking(entries, "openrouter", "m", ""), 20000.0) &&
               usualThinking(entries, "openrouter", "m", "low") < 0.0 &&
               usualThinking(entries, "gemini", "m", "high") < 0.0,
           "how much a model usually thinks");

    entry.answer = std::string(100000, 'y');
    for (int i = 0; i < 40; ++i) expect(log.add(entry, error), "fill the log: " + error);
    const auto size = std::filesystem::file_size(directory / "log.jsonl");
    const auto left = log.entries().size();
    expect(size < 2300000 && left >= 10 && left < 40, "old entries are dropped");
}

void testLimits(const std::filesystem::path& greek) {
    using End = DraftSummary::End;
    {
        Bench bench(greek);
        bench.service = [](const ChatRequest& request) {
            ChatReply reply = answerFor(askedFor(request));
            reply.cost = 0.45;  // the service's own figure counts
            return reply;
        };
        bench.limit = 0.95;
        const auto summary = bench.run();
        expect(summary.end == End::SpendingLimit && near(summary.spent, 0.9) &&
                   bench.requests.size() == 2 && summary.saved == 14, "the spending limit");
    }
    {
        Bench bench(greek);
        bench.options.inputPrice = -1.0;
        expect(bench.run().end == End::Error && bench.requests.empty(), "an unknown price");
        bench.options.inputPrice = 4.0;
        bench.limit = 0.0;
        expect(bench.run().end == End::SpendingLimit && bench.requests.empty(), "no money");
        bench.options.inputPrice = bench.options.outputPrice = 0.0;
        expect(bench.run().saved == 30, "a free model needs no limit");
    }
    {
        Bench bench(greek);
        bench.service = [&](const ChatRequest& request) {
            bench.stop = Drafter::AfterPassage;
            return answerFor(askedFor(request));
        };
        const auto summary = bench.run();
        expect(summary.end == End::Stopped && summary.saved == 7, "stop after a passage");
        bench.stop = Drafter::Continue;
        bench.service = [](const ChatRequest&) { return failure(ChatOutcome::Cancelled); };
        expect(bench.run().end == End::Stopped, "stop now");
        bench.service = [&](const ChatRequest&) {
            bench.stop = Drafter::AfterPassage;
            return failure(ChatOutcome::Busy);
        };
        expect(bench.run().end == End::Stopped, "stop while waiting");
    }
}

/// The place, model and wording of each draft of a verse.
std::string draftText(const Bench& bench, int number) {
    std::map<std::string, std::string> models;
    for (const auto& run : bench.project.liveRecords(RecordKind::Run)) {
        models[run.body.text("run")] = draftingModelName(run);
    }
    std::string out;
    for (const auto& record : bench.project.recordsForVerse(kChapter + number)) {
        if (record.kind != RecordKind::Draft) continue;
        out += std::to_string(draftPlace(record)) + " " + models[record.body.text("run")] + ": " +
               record.body.text("text") + "; ";
    }
    return out;
}

void testSeveralModels(const std::filesystem::path& greek) {
    Bench bench(greek);
    auto use = [&](const std::string& model, const std::string& effort, int place,
                   const std::string& start) {
        bench.options.model = model;
        bench.options.effort = effort;
        bench.options.place = place;
        bench.requests.clear();
        bench.service = [start](const ChatRequest& request) {
            Json verses = Json::array();
            for (const int number : askedFor(request)) {
                verses.push(object({{"number", number}, {"text", wording(number, start)},
                                    {"unsure", Json::array()}}));
            }
            ChatReply reply = answerFor({});
            reply.text = object({{"verses", verses}}).dump();
            return reply;
        };
    };
    use("alpha", "", 1, "ayvu porã ");
    expect(bench.run().saved == 30, "the first model");
    use("beta", "low", 2, "ñe'ẽ porã ");
    expect(bench.run().saved == 30, "another model drafts the same verses");
    expect(draftText(bench, 8) == "1 alpha: ayvu porã ai; 2 beta, low thinking: ñe'ẽ porã ai; ",
           "drafts side by side: " + draftText(bench, 8));
    expect(contains(bench.requests[1].text, "Translation: " + wording(7, "ñe'ẽ porã ")) &&
               !contains(bench.requests[1].text, "ayvu porã"),
           "a model goes on from its own drafts");
    expect(planText(bench).empty(), "each model drafts a verse once");
    bench.options.effort = "high";
    expect(!planText(bench).empty(), "other thinking makes another draft");
    bench.options.which = DraftVerses::WithoutDraft;
    expect(planText(bench).empty(), "only verses without any draft");
    bench.options.which = DraftVerses::New;

    // Also when it is asked later, and only until people have decided.
    use("gamma", "", 3, "gamma ");
    review(bench, 8, "accept");
    review(bench, 9, "flag");
    bench.renew();
    int verses = 0;
    for (const auto& passage : bench.drafter->plan(bench.options)) {
        verses += static_cast<int>(passage.verses.size());
    }
    expect(verses == 28, "verses that people have decided about are left alone");

    // The main model's draft shows, and then the others.
    const auto records = bench.project.recordsForVerse(kChapter + 1);
    expect(currentWording({VerseState::ToReview, ""}, records) == wording(1), "the main model");
    Json about = object({{"action", "reject"}, {"comment", "No"}});
    for (const auto& record : records) {
        if (draftPlace(record) == 1) about.set("about", record.id);
    }
    bench.project.add(makeRecord(RecordKind::Review, kChapter + 1, "ana", about));
    expect(currentWording({VerseState::ToReview, ""},
                          bench.project.recordsForVerse(kChapter + 1)) == wording(1, "ñe'ẽ porã "),
           "a rejected draft comes last");
    expect(bench.state(1) == VerseState::ToReview, "another draft is left");
    use("beta", "low", 2, "again ");
    expect(planText(bench).empty(), "so no new one is needed");
}

void testSharedLimit(const std::filesystem::path& greek) {
    DraftBudget budget(1.0);
    expect(budget.setAside(0.6) && !budget.setAside(0.5) && budget.isWaiting(), "set aside");
    budget.settle(0.6, 0.3);
    expect(!budget.isWaiting() && near(budget.spent(), 0.3) && budget.setAside(0.7) &&
               !budget.setAside(0.01),
           "a request that cost less leaves more for the others");
    budget.settle(0.7, 0.9);
    expect(!budget.setAside(0.0), "a request that cost more than expected");

    // If something unexpected happens, the others mustn't wait for this money.
    Bench bench(greek);
    DraftBudget shared(5.0);
    bool caught = false;
    try {
        bench.drafter->run(
            bench.drafter->plan(bench.options), bench.options, shared,
            [](const ChatRequest&) -> ChatReply { throw std::runtime_error("broken"); },
            [](double) { return true; }, bench.stop, [](const DraftProgress&) {},
            [](const DraftLogEntry&) {});
    } catch (const std::runtime_error&) {
        caught = true;
    }
    expect(caught && !shared.isWaiting(), "money comes back after an error");
}

/// Four models at the same time, each with its own connection, as in the window.
void testTogether(const std::filesystem::path& greekPath, const std::filesystem::path& directory) {
    const auto path = directory / "together.sqlite3";
    {
        ProjectDatabase project;
        expect(project.create(path, "Test", "gn"), "make a project: " + project.lastError());
    }
    auto work = [&](double limit, std::vector<DraftSummary>& summaries) {
        DraftBudget budget(limit);
        std::atomic<int> stop{Drafter::Continue};
        std::vector<std::thread> threads;
        summaries.resize(4);
        for (int i = 0; i < 4; ++i) {
            threads.emplace_back([&, i] {
                std::string error;
                GreekSource greek;
                ProjectDatabase project;
                if (!greek.open(greekPath, error) || !project.open(path) ||
                    !project.setSource(greek.version(),
                                       [&](int verse) { return greek.fingerprint(verse); })) {
                    summaries[i].message = "can't open: " + error + project.lastError();
                    return;
                }
                Drafter drafter(project, greek, [](int) { return std::string(); });
                DraftOptions options;
                options.firstVerse = kChapter + 1;
                options.lastVerse = kChapter + 999;
                options.author = "lead";
                options.model = "model " + std::to_string(i);
                options.inputPrice = 4.0;
                options.outputPrice = 20.0;
                options.place = i + 1;
                summaries[i] = drafter.run(
                    drafter.plan(options), options, budget,
                    [&](const ChatRequest& request) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                        // One of them doesn't work.
                        if (i == 2) return failure(ChatOutcome::NoCredit);
                        ChatReply reply = answerFor(askedFor(request));
                        reply.cost = 0.3;
                        return reply;
                    },
                    [](double) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                        return true;
                    },
                    stop, [](const DraftProgress&) {}, [](const DraftLogEntry&) {});
            });
        }
        for (auto& thread : threads) thread.join();
        return budget.spent();
    };
    std::vector<DraftSummary> summaries;
    const double limited = work(1.6, summaries);
    int saved = 0;
    double spent = 0.0;
    for (const auto& summary : summaries) {
        saved += summary.saved;
        spent += summary.spent;
    }
    expect(limited <= 1.6 + 1e-9 && limited > 1.1 && near(limited, spent) && saved > 0 &&
               saved < 90,
           "one limit for all: " + std::to_string(limited));

    work(100.0, summaries);
    ProjectDatabase project;
    expect(project.open(path), "open the project again");
    std::string counts;
    for (int i = 0; i < 4; ++i) counts += std::to_string(summaries[i].saved) + " ";
    std::size_t drafts = 0;
    for (int verse = 1; verse <= 30; ++verse) {
        drafts += project.draftRuns(kChapter + verse, kChapter + verse)[kChapter + verse].size();
    }
    expect(drafts == 90 && summaries[2].saved == 0 &&
               summaries[2].end == DraftSummary::End::Error &&
               summaries[0].end == DraftSummary::End::Finished,
           "the others go on when one fails: " + counts + std::to_string(drafts));
}

#ifdef VERDAD_TEST_HTTP
void testConnection() {
    const std::string key = "test-key-1234567890";
    std::string seen;
    HttpResponse next;
    HttpTestServer server;
    server.setHandler([&](const std::string& request) {
        seen = request;
        return next;
    });
    expect(server.start(), "start the test server");
    const ChatClient client(server.baseUrl() + "/v1/", key);
    ChatRequest request;
    request.model = "m";
    request.text = std::string(20000, 'x');

    next.body = R"({"choices":[{"message":{"content":"hi"}}]})";
    expect(client.send(request).text == "hi", "an answer over HTTP");
    expect(contains(seen, "POST /v1/chat/completions ") &&
               contains(seen, "Authorization: Bearer " + key) && contains(seen, request.text),
           "the whole request arrives");

    next = {};
    next.statusCode = 429;
    next.extraHeaders["Retry-After"] = "7";
    next.body = R"({"error":{"message":"too fast, )" + key + R"("}})";
    const ChatReply busy = client.send(request);
    expect(busy.outcome == ChatOutcome::Busy && near(busy.waitSeconds, 7.0), "how long to wait");
    expect(!contains(busy.message, key) && contains(busy.message, "too fast"),
           "a key never shows up in a message");

    next = {};
    next.statusCode = 302;
    next.extraHeaders["Location"] = "http://127.0.0.1:1/";
    expect(client.send(request).outcome == ChatOutcome::BadRequest, "redirects aren't followed");

    next = {};
    next.body = R"({"data":[{"id":"one"}]})";
    std::vector<AiModel> models;
    std::string error;
    expect(client.listModels(models, error) && models.size() == 1 &&
               contains(seen, "GET /v1/models "), "the list of models");

    next = {};
    next.hangForever = true;
    std::atomic<bool> stop{false};
    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        stop = true;
    });
    const ChatClient stoppable(server.baseUrl(), key, [&] { return stop.load(); });
    expect(stoppable.send(request).outcome == ChatOutcome::Cancelled, "stop while waiting");
    stopper.join();
    server.stop();
    expect(client.send(request).outcome == ChatOutcome::Offline, "no service");
    expect(ChatClient("http://example.invalid/v1", key).send(request).outcome ==
               ChatOutcome::BadRequest, "a key isn't sent without encryption");
}
#endif

} // namespace

int main() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / ("verdad-drafting-test-" + randomUuid());
    std::filesystem::create_directories(directory);
    const auto greek = directory / "greek.sqlite3";
    writeGreek(greek);

    testDraftText();
    testChecks();
    testRequests();
    testReplies();
    testModelList();
    testSettings(directory);
    testPlanning(greek);
    testDrafting(greek);
    testChecksInRun(greek);
    testTrouble(greek);
    testCutOffAnswers(greek);
    testLog(greek, directory);
    testLimits(greek);
    testSeveralModels(greek);
    testSharedLimit(greek);
    testTogether(greek, directory);
#ifdef VERDAD_TEST_HTTP
    testConnection();
#endif

    std::filesystem::remove_all(directory);
    if (failures) {
        std::cerr << failures << " drafting test(s) failed\n";
        return 1;
    }
    std::cout << "Drafting tests passed\n";
    return 0;
}
