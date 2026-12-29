#include "AiControl.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace tv;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

static std::string view(AiControl& ai, bool log = false) {
    auto doc = MutJsonDoc::object();
    ai.write(doc.root(), log);
    return doc.dump();
}
static bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

static void testText() {
    std::string out;
    CHECK(AiControl::cleanText("Claude", 64, false, out) && out == "Claude");
    CHECK(!AiControl::cleanText("", 64, false, out));
    CHECK(!AiControl::cleanText("a\nb", 64, false, out));
    CHECK(AiControl::cleanText("a\nb\x7f", 64, true, out) && out == "ab");
    CHECK(!AiControl::cleanText("\xff\xfe", 64, true, out));
    CHECK(AiControl::cleanText(std::string(64, 'a'), 64, false, out));
    CHECK(!AiControl::cleanText(std::string(65, 'a'), 64, false, out));
    CHECK(AiControl::cleanText("\xF0\x9F\x98\x80", 1, false, out) && out.size() == 4);
}

static void testPlainMove() {
    const uint8_t move[10] = {0x01}, down[11] = {0x02};
    uint8_t pen[20] = {0x09, 0};
    CHECK(AiControl::isPlainMove(move, sizeof(move), false));
    CHECK(!AiControl::isPlainMove(move, sizeof(move), true));
    CHECK(!AiControl::isPlainMove(down, sizeof(down), false));
    CHECK(AiControl::isPlainMove(pen, sizeof(pen), false));
    pen[1] = 1;
    CHECK(!AiControl::isPlainMove(pen, sizeof(pen), false));
}

static void testStates() {
    uint64_t now = 1000;
    AiControl ai([&] { return now; });
    CHECK(ai.mode() == "off" && !ai.setMode("yes"));
    ai.start("s", "Claude", "a");
    CHECK(ai.sessionId().empty());

    CHECK(ai.setMode("ask"));
    ai.start("s", "Claude", "a");
    CHECK(ai.holdsVideo("s") && !ai.allowsInput("s"));
    CHECK(*ai.step("s", "one", {}, {}) == "waiting" && !ai.stepOpen());
    CHECK(has(view(ai), "\"state\":\"waiting\""));
    CHECK(!ai.allow("other", true) && ai.allow("s", true));
    CHECK(!ai.holdsVideo("s") && !ai.allowsInput("s"));
    CHECK(!ai.allow("s", false));

    CHECK(*ai.step("s", "two", 0.5, {}) == "active" && ai.allowsInput("s") && ai.stepOpen());
    CHECK(!ai.step("other", "x", {}, {}));
    now += 4999;
    CHECK(ai.allowsInput("s"));
    now += 1;
    CHECK(!ai.allowsInput("s"));

    ai.step("s", "three", {}, {});
    CHECK(ai.personActivity() && !ai.allowsInput("s") && !ai.stepOpen());
    CHECK(*ai.step("s", "four", {}, {}) == "yielding" && !ai.holdsVideo("s"));
    now += 3000;
    CHECK(!ai.allowsInput("s")); // the old step does not come back
    CHECK(*ai.step("s", "five", {}, {}) == "active");

    CHECK(ai.pause(true) && !ai.allowsInput("s"));
    CHECK(*ai.step("s", "six", {}, {}) == "paused");
    CHECK(ai.pause(false) && !ai.allowsInput("s"));

    // Connecting again does not shake off a pause; a change of mode does.
    ai.setMode("on");
    ai.pause(true);
    ai.end();
    ai.start("s", "Claude", "a");
    CHECK(*ai.step("s", "again", {}, {}) == "paused");
    ai.setMode("on");
    CHECK(*ai.step("s", "again", {}, {}) == "paused");
    CHECK(ai.pause(false) && *ai.step("s", "again", {}, {}) == "active");
    ai.setMode("ask"); // nobody has allowed this session yet
    CHECK(!ai.allowsInput("s") && ai.holdsVideo("s") && *ai.step("s", "again", {}, {}) == "waiting");
    CHECK(ai.ask("s", "Sure?", "q0") == 403);
    CHECK(ai.allow("s", true) && *ai.step("s", "again", {}, {}) == "active");

    ai.stop();
    CHECK(ai.mode() == "off" && ai.sessionId().empty() && !ai.pause(true));
    CHECK(has(view(ai), "\"session\":null"));

    ai.setMode("on");
    ai.start("t", "Claude", "a");
    CHECK(!ai.holdsVideo("t") && *ai.step("t", "go", {}, {}) == "active");
    ai.setMode("off");
    CHECK(ai.sessionId().empty() && !ai.allowsInput("t"));

    ai.setMode("ask");
    ai.start("u", "Claude", "a");
    CHECK(ai.allow("u", false) && ai.sessionId().empty());
}

static void testQuestions() {
    uint64_t now = 0;
    AiControl ai([&] { return now; });
    ai.setMode("on");
    CHECK(ai.ask("s", "?", "q1") == 404);
    ai.start("s", "Claude", "a");
    CHECK(*ai.step("s", "go", {}, {}) == "active" && ai.allowsInput("s"));
    CHECK(ai.ask("s", "Delete?", "q1") == 200);
    // While a question is open nothing can be pressed, so the AI cannot answer it on this screen.
    CHECK(!ai.allowsInput("s") && *ai.step("s", "go", {}, {}) == "waiting");
    CHECK(ai.ask("s", "Again?", "q2") == 409);
    CHECK(ai.answer("q1") == "pending" && ai.askSession("q1") == "s" && ai.answer("zz").empty());
    CHECK(has(view(ai), "\"text\":\"Delete?\""));
    CHECK(ai.allow("q1", true) && ai.answer("q1") == "allow" && !ai.allow("q1", false));
    CHECK(ai.ask("s", "Again?", "q2") == 200);
    now += 119999;
    CHECK(ai.answer("q2") == "pending");
    now += 1;
    CHECK(ai.answer("q2") == "deny" && !ai.allow("q2", true));
}

static void testLog() {
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    const std::wstring path = std::wstring(dir) + L"tr-ai-test-" + std::to_wstring(GetCurrentProcessId()) + L".jsonl";
    const std::wstring old = path + L".1";
    AiControl ai;
    ai.setLogPath(path);
    ai.setMode("on");
    ai.start("s", "Claude", "addr");
    ai.step("s", "open the menu", {}, {});
    std::string out = view(ai, true);
    CHECK(has(out, "\"event\":\"start\"") && has(out, "\"text\":\"open the menu\""));
    CHECK(!has(view(ai), "\"log\""));
    const std::string long_text(200, 'x');
    for (int i = 0; i < 6000; ++i) ai.step("s", long_text.substr(0, 190) + std::to_string(i), {}, {});
    WIN32_FILE_ATTRIBUTE_DATA info{};
    CHECK(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) && info.nFileSizeLow <= 1024 * 1024);
    CHECK(GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES);
    out = view(ai, true);
    size_t rows = 0;
    for (size_t at = out.find("\"time\""); at != std::string::npos; at = out.find("\"time\"", at + 1)) ++rows;
    CHECK(rows == 200);
    DeleteFileW(path.c_str());
    DeleteFileW(old.c_str());
}

int main() {
    testText();
    testPlainMove();
    testStates();
    testQuestions();
    testLog();
    std::puts("ai control ok");
    return 0;
}
