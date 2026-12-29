#include <winsock2.h>
#include "HostInternal.h"
#include "SettingsStore.h"
#include <cmath>
#include <objbase.h>

namespace tv::host_detail {
namespace {
bool askId(std::string& out) {
    GUID g{};
    if (FAILED(CoCreateGuid(&g))) return false;
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%08lx-%04x-%04x-%02x%02x%02x%02x", g.Data1, g.Data2, g.Data3,
                  g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3]);
    out = buf;
    return true;
}
void replyAi(HostState& state, Res& res, bool log) {
    auto doc = MutJsonDoc::object();
    state.ai.write(doc.root(), log);
    reply(res, doc);
}
void endAiSessions(HostState& state) {
    std::vector<std::shared_ptr<Session>> ended;
    {
        std::lock_guard lock(state.mutex);
        ended = takeAiSessionsLocked(state);
    }
    if (ended.empty()) return;
    for (const auto& s : ended) s->sendMessage("session-replaced");
    Sleep(40); // let the message leave before the transport is destroyed
    for (const auto& s : ended) s->closeSession();
}
bool ownsAiSession(HostState& state, const std::string& id, const std::string& owner) {
    std::lock_guard lock(state.mutex);
    auto it = state.sessions.find(id);
    return it != state.sessions.end() && it->second.ai && it->second.owner == owner;
}
std::optional<double> unitValue(JsonVal v, bool& ok) {
    if (v.isNull()) return std::nullopt;
    const double n = v.isNum() ? v.num() : -1.0;
    if (!(n >= 0.0 && n <= 1.0)) ok = false;
    return n;
}
} // namespace

bool nativeClient(const Req& r, Res& res) {
    if (r.get_header_value("X-TailRemote") == "1") return true;
    replyError(res, "Native client only.", 403);
    return false;
}

std::vector<std::shared_ptr<Session>> takeAiSessionsLocked(HostState& state) {
    std::vector<std::shared_ptr<Session>> out;
    for (auto it = state.sessions.begin(); it != state.sessions.end(); ) {
        if (!it->second.ai) { ++it; continue; }
        out.push_back(std::move(it->second.session));
        it = state.sessions.erase(it);
    }
    return out;
}

void installInputFilter(HostState& state, Session& session, const std::string& id, bool ai) {
    if (ai) {
        session.setInputBlocked(true);
        session.setVideoHeld(true);
        session.setInputFilter([&state, id](const uint8_t* data, size_t len, bool) {
            return !(len && data[0] == 0x24) && state.ai.allowsInput(id); // an AI gets no gamepad
        });
        return;
    }
    session.setInputFilter([&state](const uint8_t* data, size_t len, bool buttonHeld) {
        if (AiControl::isPlainMove(data, len, buttonHeld)) return !state.ai.stepOpen();
        if (AiControl::isIdlePad(data, len)) return true;
        if (state.ai.personActivity()) {
            std::shared_ptr<Session> held;
            {
                std::lock_guard lock(state.aiSessionMutex);
                held = state.aiSession.lock();
            }
            if (held) held->setInputBlocked(true);
        }
        return true;
    });
}

void syncSessions(HostState& state) {
    std::lock_guard serial(state.syncMutex);
    struct Row { std::string id, device; bool ai; std::shared_ptr<Session> session; };
    std::vector<Row> rows;
    std::string current;
    {
        std::lock_guard lock(state.mutex);
        current = state.ai.sessionId();
        for (const auto& [id, active] : state.sessions) rows.push_back({id, deviceKeyLocked(state, active.direct, active.owner), active.ai, active.session});
    }
    bool found = false;
    for (const auto& row : rows) {
        const bool noInput = state.devices.blocked(row.device, "input");
        row.session->setSoundAllowed(!state.devices.blocked(row.device, "sound"));
        if (!row.ai) {
            row.session->setInputBlocked(noInput);
            continue;
        }
        const bool mine = row.id == current;
        found |= mine;
        row.session->setVideoHeld(!mine || state.ai.holdsVideo(row.id));
        row.session->setInputBlocked(noInput || !mine || !state.ai.allowsInput(row.id));
        if (mine) {
            std::lock_guard lock(state.aiSessionMutex);
            state.aiSession = row.session;
        }
    }
    if (!current.empty() && !found) state.ai.end();
}

bool saveAiMode(HostState& state) {
    if (state.test) return true;
    const std::string mode = state.ai.mode();
    return settings::update([&](MutJsonVal root) { root.set("aiControl", mode); });
}

void registerAiRoutes(http::Server& srv, bool isDirect, HostState& state) {
    auto ownerOf = [isDirect](const Req& r) { return isDirect ? directPeerIP(r) : peerIP(r); };
    srv.Get("/api/ai", [&state](const Req& r, Res& res) {
        if (!nativeClient(r, res)) return;
        syncSessions(state);
        replyAi(state, res, r.has_param("log") && r.get_param_value("log") == "1");
    });
    srv.Post("/api/ai", [&state, isDirect](const Req& r, Res& res) {
        if (!nativeClient(r, res)) return;
        auto doc = parseBody(r.body);
        if (!doc || !doc.root().isObject()) return replyError(res, "Invalid JSON body", 400);
        const auto body = doc.root();
        if (body["mode"].isString()) {
            const auto mode = body.str("mode");
            if (!AiControl::validMode(mode)) return replyError(res, "Unknown mode", 400);
            if (isDirect && mode != "off") return replyError(res, "Tailnet access required.", 403);
            const auto before = state.ai.mode();
            state.ai.setMode(mode);
            const bool saved = saveAiMode(state);
            if (!saved && mode != "off") state.ai.setMode(before); // off takes effect even when it cannot be saved
            if (state.ai.mode() == "off") endAiSessions(state);
            if (!saved) return replyError(res, "Could not save the settings.", 500);
        } else {
            const auto action = body.str("do");
            if (action == "allow" || action == "deny") {
                if (!state.ai.allow(body.str("id"), action == "allow")) return replyError(res, "Not found", 404);
                if (state.ai.sessionId().empty()) endAiSessions(state);
            } else if (action == "pause" || action == "resume") {
                if (!state.ai.pause(action == "pause")) return replyError(res, "Not found", 404);
            } else if (action == "stop") {
                state.ai.stop();
                const bool saved = saveAiMode(state);
                endAiSessions(state);
                if (!saved) return replyError(res, "Could not save the settings.", 500);
            } else {
                return replyError(res, "Unknown action", 400);
            }
        }
        syncSessions(state);
        replyAi(state, res, false);
    });
    srv.Post("/api/ai/step", [&state, ownerOf](const Req& r, Res& res) {
        if (!nativeClient(r, res)) return;
        auto doc = parseBody(r.body);
        if (!doc || !doc.root().isObject()) return replyError(res, "Invalid JSON body", 400);
        const auto body = doc.root();
        std::string text;
        bool ok = body["text"].isString() && AiControl::cleanText(body.str("text"), 200, true, text);
        const auto x = unitValue(body["x"], ok);
        const auto y = unitValue(body["y"], ok);
        if (!ok) return replyError(res, "Invalid step", 400);
        const auto id = body.str("session");
        if (!ownsAiSession(state, id, ownerOf(r))) return replyError(res, "Session closed", 404);
        const auto result = state.ai.step(id, text, x, y);
        if (!result) return replyError(res, "Session closed", 404);
        syncSessions(state);
        auto out = MutJsonDoc::object();
        out.root().set("state", *result);
        reply(res, out);
    });
    srv.Post("/api/ai/ask", [&state, ownerOf](const Req& r, Res& res) {
        if (!nativeClient(r, res)) return;
        auto doc = parseBody(r.body);
        if (!doc || !doc.root().isObject()) return replyError(res, "Invalid JSON body", 400);
        const auto body = doc.root();
        std::string text, id;
        if (!body["text"].isString() || !AiControl::cleanText(body.str("text"), 300, true, text))
            return replyError(res, "Invalid question", 400);
        const auto session = body.str("session");
        if (!ownsAiSession(state, session, ownerOf(r))) return replyError(res, "Session closed", 404);
        if (!askId(id)) return replyError(res, "Could not create the question", 500);
        const int status = state.ai.ask(session, text, id);
        if (status == 403) return replyError(res, "A person has not allowed this session yet.", 403);
        if (status == 409) return replyError(res, "A question is already open.", 409);
        if (status != 200) return replyError(res, "Session closed", 404);
        syncSessions(state); // lets go of what the AI holds
        auto out = MutJsonDoc::object();
        out.root().set("id", id);
        reply(res, out);
    });
    srv.Get("/api/ai/ask", [&state, ownerOf](const Req& r, Res& res) {
        if (!nativeClient(r, res)) return;
        const auto id = r.has_param("id") ? r.get_param_value("id") : std::string();
        const auto session = state.ai.askSession(id);
        if (session.empty() || !ownsAiSession(state, session, ownerOf(r))) return replyError(res, "Not found", 404);
        auto out = MutJsonDoc::object();
        out.root().set("answer", state.ai.answer(id));
        reply(res, out);
    });
}
} // namespace tv::host_detail
