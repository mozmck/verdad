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
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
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
    expect(readChatReply(200, R"({"choices":[{"message":{"content":"hi"}}]})").cost < 0.0,
           "an unknown cost");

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

void testSettings(const std::filesystem::path& directory) {
    const auto path = directory / "config" / "ai-services.conf";
    AiSettings settings;
    std::string error;
    expect(loadAiSettings(path, settings, error) && settings.current == "gemini",
           "defaults without a file");
    expect(settings.currentService().pricesKnown(), "the price of the default model");

    settings.current = "other";
    settings.find("gemini")->key = " abcdefgh\nijklmnop ";
    settings.find("other")->url = "https://example.org/v1";
    settings.find("other")->model = "m\nservice=gemini";
    settings.find("other")->inputPrice = 0.125;
    settings.find("other")->outputPrice = 3.0;
    settings.find("gemini")->inputPrice = -1.0;
    expect(saveAiSettings(path, settings, error), "save: " + error);
    expect(saveAiSettings(path, settings, error), "save again: " + error);
#ifndef _WIN32
    const auto allowed = std::filesystem::status(path).permissions();
    expect((allowed & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) ==
               std::filesystem::perms::none, "only the user can read the keys");
#endif
    AiSettings loaded;
    expect(loadAiSettings(path, loaded, error) && loaded.current == "other", "load");
    expect(loaded.find("gemini")->key == "abcdefghijklmnop", "the key is cleaned");
    expect(loaded.find("other")->url == "https://example.org/v1" &&
               near(loaded.find("other")->inputPrice, 0.125) &&
               loaded.find("other")->model == "m service=gemini",
           "a service of one's own");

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
    std::atomic<int> stop{Drafter::Continue};
    std::vector<ChatRequest> requests;
    std::vector<double> waits;
    std::vector<DraftProgress> news;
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
        options.spendingLimit = 5.0;
    }

    void renew() {
        drafter = std::make_unique<Drafter>(project, greek, [](int verse) {
            return verse % 1000 == 9 ? "" : wording(verse % 1000, "In English ");
        });
    }

    DraftSummary run() {
        return drafter->run(
            options,
            [this](const ChatRequest& request) {
                requests.push_back(request);
                return service(request);
            },
            [this](double seconds) {
                waits.push_back(seconds);
                return stop == Drafter::Continue;
            },
            stop, [this](const DraftProgress& progress) { news.push_back(progress); });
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

    bench.options.redraft = true;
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

void testLimits(const std::filesystem::path& greek) {
    using End = DraftSummary::End;
    {
        Bench bench(greek);
        bench.service = [](const ChatRequest& request) {
            ChatReply reply = answerFor(askedFor(request));
            reply.cost = 0.45;  // the service's own figure counts
            return reply;
        };
        bench.options.spendingLimit = 0.95;
        const auto summary = bench.run();
        expect(summary.end == End::SpendingLimit && near(summary.spent, 0.9) &&
                   bench.requests.size() == 2 && summary.saved == 14, "the spending limit");
    }
    {
        Bench bench(greek);
        bench.options.inputPrice = -1.0;
        expect(bench.run().end == End::Error && bench.requests.empty(), "an unknown price");
        bench.options.inputPrice = 4.0;
        bench.options.spendingLimit = 0.0;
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
    testLimits(greek);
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
