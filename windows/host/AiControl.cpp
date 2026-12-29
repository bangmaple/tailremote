#include "AiControl.h"
#include "WinFs.h"
#include <windows.h>
#include <ctime>
#include <vector>

namespace tv {
namespace {
constexpr uint64_t kStepMs = 5000, kYieldMs = 3000, kAskMs = 120000;
constexpr size_t kLogBytes = 1024 * 1024, kLogRows = 200;

std::string readFile(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::string out;
    char buf[65536];
    DWORD n = 0;
    while (out.size() <= kLogBytes * 2 && ReadFile(file, buf, sizeof(buf), &n, nullptr) && n) out.append(buf, n);
    CloseHandle(file);
    return out;
}
} // namespace

AiControl::AiControl(Clock clock) : clock_(clock ? std::move(clock) : Clock([] { return uint64_t(GetTickCount64()); })) {}

bool AiControl::validMode(std::string_view mode) { return mode == "off" || mode == "ask" || mode == "on"; }

// Controls, line separators and the marks that reorder or hide text.
static bool isHidden(wchar_t c) {
    return c < 0x20 || (c >= 0x7f && c <= 0x9f) || c == 0xAD || c == 0x061C || c == 0x180E ||
           (c >= 0x200B && c <= 0x200F && c != 0x200D) || (c >= 0x2028 && c <= 0x202E) ||
           (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF || (c >= 0xFFF9 && c <= 0xFFFB);
}

bool AiControl::cleanText(std::string_view in, size_t max, bool strip, std::string& out) {
    out.clear();
    if (in.empty() || in.size() > max * 4 + 1024) return false;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in.data(), int(in.size()), nullptr, 0);
    if (n <= 0) return false;
    std::wstring wide(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in.data(), int(in.size()), wide.data(), n);
    std::wstring kept;
    size_t points = 0;
    for (wchar_t c : wide) {
        if (isHidden(c)) {
            if (!strip) return false;
            continue;
        }
        kept.push_back(c);
        if (c < 0xDC00 || c > 0xDFFF) ++points;
    }
    if (!points || points > max) return false;
    int bytes = WideCharToMultiByte(CP_UTF8, 0, kept.data(), int(kept.size()), nullptr, 0, nullptr, nullptr);
    out.resize(size_t(bytes));
    WideCharToMultiByte(CP_UTF8, 0, kept.data(), int(kept.size()), out.data(), bytes, nullptr, nullptr);
    return true;
}

bool AiControl::isPlainMove(const uint8_t* data, size_t len, bool buttonHeld) {
    if (!data || !len || buttonHeld) return false;
    return data[0] == 0x01 || (data[0] == 0x09 && len == 20 && (data[1] & 0x03u) == 0);
}

bool AiControl::isIdlePad(const uint8_t* data, size_t len) {
    if (!data || len != 15 || data[0] != 0x24 || data[3] || data[4] || data[5] || data[6]) return false;
    for (size_t at = 7; at < 15; at += 2) {
        const int axis = static_cast<int16_t>(data[at] | (data[at + 1] << 8));
        if (axis > 8000 || axis < -8000) return false; // XInput's usual stick dead zone
    }
    return true;
}

void AiControl::setLogPath(std::wstring path) {
    std::lock_guard lock(mutex_);
    logPath_ = std::move(path);
}

std::string AiControl::mode() const {
    std::lock_guard lock(mutex_);
    return mode_;
}

bool AiControl::setMode(std::string_view mode) {
    if (!validMode(mode)) return false;
    std::lock_guard lock(mutex_);
    if (mode_ != mode) {
        paused_ = false;
        // Nobody has allowed a session that started while the mode was On.
        if (mode == "ask" && run_) {
            run_->allowed = false;
            run_->stepUntil = 0;
        }
    }
    mode_ = mode;
    if (mode_ == "off") endLocked();
    return true;
}

void AiControl::start(const std::string& id, const std::string& name, const std::string& address) {
    std::lock_guard lock(mutex_);
    endLocked();
    if (mode_ == "off") return;
    run_ = Running{};
    run_->id = id;
    run_->name = name;
    run_->address = address;
    run_->started = clock_();
    run_->allowed = mode_ == "on";
    logLocked("start");
}

std::string AiControl::sessionId() const {
    std::lock_guard lock(mutex_);
    return run_ ? run_->id : std::string();
}

void AiControl::end() {
    std::lock_guard lock(mutex_);
    endLocked();
}

void AiControl::endLocked() {
    if (!run_) return;
    logLocked("end");
    run_.reset();
    ask_.reset();
}

void AiControl::stop() {
    std::lock_guard lock(mutex_);
    if (run_) logLocked("stop");
    endLocked();
    mode_ = "off";
    paused_ = false;
}

bool AiControl::allow(const std::string& id, bool yes) {
    std::lock_guard lock(mutex_);
    expireAskLocked();
    if (!run_) return false;
    if (ask_ && ask_->id == id && ask_->answer == "pending") {
        ask_->answer = yes ? "allow" : "deny";
        logLocked(yes ? "allow" : "deny", ask_->text);
        return true;
    }
    if (run_->id != id) return false;
    if (yes) {
        if (!run_->allowed) {
            logLocked("allow");
            paused_ = false;
        }
        run_->allowed = true;
        return true;
    }
    if (run_->allowed) return false;
    logLocked("deny");
    endLocked();
    return true;
}

bool AiControl::pause(bool paused) {
    std::lock_guard lock(mutex_);
    if (!run_) return false;
    if (paused_ != paused) logLocked(paused ? "pause" : "resume");
    paused_ = paused;
    if (paused) run_->stepUntil = 0;
    return true;
}

const char* AiControl::stateLocked() const {
    if (!run_->allowed) return "waiting";
    if (paused_) return "paused";
    if (clock_() < run_->yieldUntil) return "yielding";
    return "active";
}

bool AiControl::allowsInput(const std::string& id) const {
    std::lock_guard lock(mutex_);
    return run_ && run_->id == id && std::string_view(stateLocked()) == "active" && clock_() < run_->stepUntil;
}

bool AiControl::holdsVideo(const std::string& id) const {
    std::lock_guard lock(mutex_);
    return !run_ || run_->id != id || !run_->allowed;
}

bool AiControl::stepOpen() const {
    std::lock_guard lock(mutex_);
    return run_ && std::string_view(stateLocked()) == "active" && clock_() < run_->stepUntil;
}

bool AiControl::personActivity() {
    std::lock_guard lock(mutex_);
    if (!run_) return false;
    run_->yieldUntil = clock_() + kYieldMs;
    run_->stepUntil = 0;
    return true;
}

std::optional<std::string> AiControl::step(const std::string& id, const std::string& text,
                                           std::optional<double> x, std::optional<double> y) {
    std::lock_guard lock(mutex_);
    if (!run_ || run_->id != id) return std::nullopt;
    expireAskLocked();
    std::string state = stateLocked();
    if (state != "active") return state;
    // No input while a person is asked: the AI could press Allow itself in a viewer on this screen.
    if (ask_ && ask_->answer == "pending") return "waiting";
    // Long typing renews its step often: one line in the log is enough.
    const bool renewed = !x && !y && clock_() < run_->stepUntil && run_->text == text;
    run_->text = text;
    run_->x = x;
    run_->y = y;
    run_->stepAt = clock_();
    run_->stepUntil = run_->stepAt + kStepMs;
    if (!renewed) logLocked("step", text);
    return state;
}

void AiControl::expireAskLocked() {
    if (!ask_ || ask_->answer != "pending" || clock_() - ask_->at < kAskMs) return;
    ask_->answer = "deny";
    logLocked("deny", ask_->text);
}

int AiControl::ask(const std::string& id, const std::string& text, const std::string& askId) {
    std::lock_guard lock(mutex_);
    expireAskLocked();
    if (!run_ || run_->id != id) return 404;
    if (!run_->allowed) return 403;
    if (ask_ && ask_->answer == "pending") return 409;
    run_->stepUntil = 0;
    ask_ = Question{askId, id, text, "pending", clock_()};
    logLocked("ask", text);
    return 200;
}

std::string AiControl::askSession(const std::string& askId) const {
    std::lock_guard lock(mutex_);
    return ask_ && ask_->id == askId ? ask_->session : std::string();
}

std::string AiControl::answer(const std::string& askId) {
    std::lock_guard lock(mutex_);
    expireAskLocked();
    return ask_ && ask_->id == askId ? ask_->answer : std::string();
}

void AiControl::write(MutJsonVal out, bool withLog) {
    std::lock_guard lock(mutex_);
    expireAskLocked();
    const uint64_t now = clock_();
    out.set("mode", mode_);
    if (run_) {
        auto s = out.addObj("session");
        s.set("id", run_->id).set("name", run_->name).set("address", run_->address)
         .set("seconds", uint64_t((now - run_->started) / 1000))
         .set("state", stateLocked()).set("text", run_->text);
        if (run_->x) s.set("x", *run_->x); else s.setNull("x");
        if (run_->y) s.set("y", *run_->y); else s.setNull("y");
        s.set("stepSeconds", uint64_t(run_->stepAt ? (now - run_->stepAt) / 1000 : 0));
    } else {
        out.setNull("session");
    }
    if (ask_ && ask_->answer == "pending") {
        out.addObj("ask").set("id", ask_->id).set("text", ask_->text)
           .set("seconds", uint64_t((now - ask_->at) / 1000));
    } else {
        out.setNull("ask");
    }
    if (withLog) writeLogLocked(out.addArr("log"));
}

// The directory is the settings directory, whose ACL every new file inherits.
void AiControl::logLocked(const char* event, const std::string& text) {
    if (logPath_.empty() || !run_) return;
    auto doc = MutJsonDoc::object();
    doc.root().set("time", int64_t(std::time(nullptr))).set("name", run_->name)
              .set("address", run_->address).set("event", event).set("text", text);
    const std::string line = doc.dump() + "\n";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(logPath_.c_str(), GetFileExInfoStandard, &info)) {
        if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return;
        if (info.nFileSizeHigh || info.nFileSizeLow + line.size() > kLogBytes)
            MoveFileExW(logPath_.c_str(), (logPath_ + L".1").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    HANDLE file = CreateFileW(logPath_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line.data(), DWORD(line.size()), &written, nullptr);
    CloseHandle(file);
}

void AiControl::writeLogLocked(MutJsonVal array) const {
    if (logPath_.empty()) return;
    const std::string current = readFile(logPath_);
    size_t count = 0;
    for (char c : current) count += c == '\n';
    const std::string all = count < kLogRows ? readFile(logPath_ + L".1") + current : current;
    std::vector<std::string_view> lines;
    std::string_view rest(all);
    while (!rest.empty()) {
        const auto nl = rest.find('\n');
        if (nl == rest.npos) break;
        if (nl) lines.push_back(rest.substr(0, nl));
        rest.remove_prefix(nl + 1);
    }
    for (size_t i = lines.size() > kLogRows ? lines.size() - kLogRows : 0; i < lines.size(); ++i) {
        auto row = JsonDoc::parse(std::string(lines[i]));
        if (!row || !row.root().isObject()) continue;
        const auto r = row.root();
        array.pushObj().set("time", int64_t(r.i64("time"))).set("name", r.str("name"))
             .set("address", r.str("address")).set("event", r.str("event")).set("text", r.str("text"));
    }
}
} // namespace tv
