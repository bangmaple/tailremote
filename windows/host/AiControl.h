#pragma once
#include "Json.h"
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace tv {

// AI control state and its log. No network, no sessions: routes and the data channel ask it.
// Thread safe; never calls back into the host.
class AiControl {
public:
    using Clock = std::function<uint64_t()>; // milliseconds, monotonic
    explicit AiControl(Clock clock = {});

    static bool validMode(std::string_view mode);
    // 1..max code points of valid UTF-8. `strip` removes control characters, otherwise they are refused.
    static bool cleanText(std::string_view in, size_t max, bool strip, std::string& out);
    // True for pointer movement with nothing pressed: not a person "doing" something.
    static bool isPlainMove(const uint8_t* data, size_t len, bool buttonHeld);

    // True for a gamepad frame with nothing pressed: viewers repeat it while a pad is only connected.
    static bool isIdlePad(const uint8_t* data, size_t len);

    void setLogPath(std::wstring path);
    std::string mode() const;
    bool setMode(std::string_view mode); // "off" also ends the session

    void start(const std::string& id, const std::string& name, const std::string& address);
    std::string sessionId() const;
    void end();
    void stop(); // ends the session and sets mode off
    bool allow(const std::string& id, bool yes); // session id or question id; false if unknown
    bool pause(bool paused);                     // false without a session

    bool allowsInput(const std::string& id) const;
    bool holdsVideo(const std::string& id) const;
    bool stepOpen() const;
    // Closes the open step and starts yielding. True when the AI may be holding input.
    bool personActivity();

    // Returns the state, or nullopt when `id` is not the AI session.
    std::optional<std::string> step(const std::string& id, const std::string& text,
                                    std::optional<double> x, std::optional<double> y);
    int ask(const std::string& id, const std::string& text, const std::string& askId); // 200, 404 or 409
    // Session that asked `askId`, or empty.
    std::string askSession(const std::string& askId) const;
    std::string answer(const std::string& askId); // "pending", "allow", "deny" or empty

    void write(MutJsonVal out, bool withLog);

private:
    struct Running {
        std::string id, name, address, text;
        std::optional<double> x, y;
        uint64_t started = 0, stepAt = 0, stepUntil = 0, yieldUntil = 0;
        bool allowed = false;
    };
    struct Question {
        std::string id, session, text, answer;
        uint64_t at = 0;
    };
    const char* stateLocked() const;
    void expireAskLocked();
    void endLocked();
    void logLocked(const char* event, const std::string& text = {});
    void writeLogLocked(MutJsonVal array) const;

    Clock clock_;
    mutable std::mutex mutex_;
    std::string mode_ = "off";
    bool paused_ = false; // outlives the session, or an AI could shake off a pause by connecting again
    std::wstring logPath_;
    std::optional<Running> run_;
    std::optional<Question> ask_;
};
} // namespace tv
