#include "host/tr_host_ai.h"
#include "host/tr_host_permissions.h"
#include "input/tr_gamepad_uinput.h"
#include "tr_settings.h"

#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int releases;
void tr_input_release_all(tr_input_t *in) { (void)in; releases++; }

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
    assert(chmod(path, 0600) == 0);
}

static void test_text(void) {
    char out[64];
    assert(tr_ai_text("Bot \xc3\xa9", 8, true, out, sizeof(out)) && !strcmp(out, "Bot \xc3\xa9"));
    assert(!tr_ai_text("a\nb", 8, true, out, sizeof(out)));
    assert(tr_ai_text("a\nb\x1b\xe2\x80\xae" "c", 8, false, out, sizeof(out)) && !strcmp(out, "abc"));
    assert(tr_ai_text("a\xd8\x9c" "b", 8, false, out, sizeof(out)) && !strcmp(out, "ab"));
    assert(!tr_ai_text("", 8, false, out, sizeof(out)));
    assert(!tr_ai_text("\x07", 8, false, out, sizeof(out)));
    assert(!tr_ai_text("123456789", 8, false, out, sizeof(out)));
    assert(!tr_ai_text("\xc0\xaf", 8, false, out, sizeof(out))); /* overlong */
    assert(!tr_ai_text("\xed\xa0\x80", 8, false, out, sizeof(out))); /* surrogate */
    assert(!tr_ai_text("\xc3", 8, false, out, sizeof(out)));
}

static void test_session(const char *settings, const char *dir) {
    tr_input_t *in = (tr_input_t *)&releases;
    tr_ai_load();
    assert(tr_ai_mode() == TR_AI_OFF);
    write_file(settings, "{\"aiControl\":\"always\"}");
    tr_ai_load();
    assert(tr_ai_mode() == TR_AI_OFF);
    assert(tr_ai_set_mode(TR_AI_ASK));
    tr_ai_load();
    assert(tr_ai_mode() == TR_AI_ASK);

    tr_ai_start("s1", "bot", "100.64.0.1", in);
    assert(tr_ai_state() == TR_AI_WAITING && tr_ai_waiting("s1"));
    assert(tr_ai_step("no", NULL, NULL) == TR_AI_WAITING && !tr_ai_input_begin("s1"));
    assert(tr_ai_decide("s1", true) == 1 && !tr_ai_waiting("s1"));
    assert(tr_ai_decide("s1", true) == 0);

    /* Input needs an open step. */
    assert(!tr_ai_input_begin("s1"));
    assert(tr_ai_step("go", NULL, NULL) == TR_AI_ACTIVE && tr_ai_step_open());
    assert(!tr_ai_input_begin("s2"));
    assert(tr_ai_input_begin("s1"));
    tr_ai_input_end();

    /* A person takes over: held keys go, the step closes, and it does not reopen by itself. */
    tr_ai_person_input();
    assert(releases == 1 && tr_ai_state() == TR_AI_YIELDING && !tr_ai_step_open());
    assert(!tr_ai_input_begin("s1") && tr_ai_step("no", NULL, NULL) == TR_AI_YIELDING);
    tr_ai_advance_clock(3000);
    assert(tr_ai_state() == TR_AI_ACTIVE && !tr_ai_input_begin("s1"));

    assert(tr_ai_step("go", NULL, NULL) == TR_AI_ACTIVE);
    assert(tr_ai_input_begin("s1"));
    tr_ai_input_end();
    assert(tr_ai_pause(true) && releases == 2 && !tr_ai_input_begin("s1"));
    /* Connecting again does not shake off the pause; allowing the new session does. */
    tr_ai_end("s1");
    tr_ai_start("s1", "bot", "100.64.0.1", in);
    assert(tr_ai_decide("s1", true) == 1 && tr_ai_state() == TR_AI_ACTIVE && tr_ai_pause(true));
    assert(tr_ai_set_mode(TR_AI_ASK) && tr_ai_state() == TR_AI_PAUSED);
    tr_ai_end("s1");
    assert(tr_ai_set_mode(TR_AI_ON));
    tr_ai_start("s1", "bot", "100.64.0.1", in);
    assert(tr_ai_state() == TR_AI_ACTIVE && tr_ai_pause(true));
    tr_ai_end("s1");
    tr_ai_start("s1", "bot", "100.64.0.1", in);
    assert(tr_ai_state() == TR_AI_PAUSED && tr_ai_pause(false));
    /* Tightening On to Ask first: a person has to allow the running session. */
    assert(tr_ai_step("go", NULL, NULL) == TR_AI_ACTIVE);
    assert(tr_ai_set_mode(TR_AI_ASK) && tr_ai_waiting("s1") && !tr_ai_input_begin("s1"));
    char early[33];
    assert(!tr_ai_ask("Sure?", early, sizeof(early)));
    assert(tr_ai_decide("s1", true) == 1);

    /* A step that runs out releases what is held, without any further message. */
    assert(tr_ai_step("go", NULL, NULL) == TR_AI_ACTIVE);
    assert(tr_ai_input_begin("s1"));
    tr_ai_input_end();
    tr_ai_advance_clock(5000);
    assert(!tr_ai_input_begin("s1"));
    assert(tr_ai_step("go", NULL, NULL) == TR_AI_ACTIVE); /* wakes the step thread */
    tr_ai_advance_clock(5000);
    for (int i = 0; i < 700 && releases < 3; ++i) usleep(10000);
    assert(releases == 3);

    /* While a question is open nothing can be pressed, so the AI cannot answer it on this screen. */
    char id[33], other[33];
    assert(tr_ai_step("go", NULL, NULL) == TR_AI_ACTIVE);
    assert(tr_ai_ask("Click?", id, sizeof(id)) && !tr_ai_input_begin("s1"));
    assert(tr_ai_step("go", NULL, NULL) == TR_AI_WAITING && tr_ai_state() == TR_AI_ACTIVE);
    assert(tr_ai_decide(id, true) == 1 && tr_ai_step("go", NULL, NULL) == TR_AI_ACTIVE);
    assert(tr_ai_ask("Sure?", id, sizeof(id)) && !tr_ai_ask("Again?", other, sizeof(other)));
    assert(!strcmp(tr_ai_answer(id), "pending") && !tr_ai_answer("nope"));
    tr_ai_advance_clock(120000);
    assert(!strcmp(tr_ai_answer(id), "deny"));
    assert(tr_ai_decide(id, true) == 0);
    assert(tr_ai_ask("Now?", id, sizeof(id)) && tr_ai_decide(id, true) == 1);
    assert(!strcmp(tr_ai_answer(id), "allow"));

    /* Another session's end changes nothing. */
    tr_ai_end("s2");
    assert(tr_ai_is_owner("s1", "100.64.0.1") && !tr_ai_is_owner("s1", "100.64.0.2"));
    assert(tr_ai_stop() && tr_ai_mode() == TR_AI_OFF);
    tr_ai_end("s1");
    assert(!tr_ai_is_owner("s1", "100.64.0.1") && tr_ai_waiting("s1"));

    /* The log is private, and rotates at 1 MiB. */
    char log[512];
    snprintf(log, sizeof(log), "%s/ai-log.jsonl", dir);
    struct stat st;
    assert(stat(log, &st) == 0 && (st.st_mode & 0777) == 0600);
    assert(truncate(log, 1 << 20) == 0);
    tr_ai_start("s3", "bot", "100.64.0.1", NULL);
    assert(stat(log, &st) == 0 && st.st_size < 1024);
    snprintf(log, sizeof(log), "%s/ai-log.jsonl.1", dir);
    assert(stat(log, &st) == 0 && st.st_size >= 1 << 20);
    tr_ai_end("s3");

    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_ai_write(&jb, true);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    tr_jv_t *root = tr_json_parse(json, len);
    const tr_jv_t *rows = tr_jv_get(root, "log");
    assert(tr_jv_len(rows) >= 2 && tr_jv_len(rows) <= 200);
    assert(!strcmp(tr_jv_str(tr_jv_get(tr_jv_at(rows, tr_jv_len(rows) - 1), "event"), ""), "end"));
    tr_json_free(root);
    free(json);
}

static void test_devices(const char *dir) {
    char path[512], address[32];
    snprintf(path, sizeof(path), "%s/devices.json", dir);
    tr_devices_load();
    assert(tr_devices_off("direct") == 0 && !tr_devices_set("direct", TR_OFF_INPUT));
    tr_devices_seen("direct", "Direct Network");
    assert(tr_devices_set("direct", TR_OFF_INPUT));
    for (int i = 0; i < 70; ++i) {
        snprintf(address, sizeof(address), "100.64.1.%d", i);
        tr_devices_seen(address, "n");
    }
    /* At most 64, and a restricted device is not the one forgotten. */
    tr_devices_load();
    assert(tr_devices_off("direct") == TR_OFF_INPUT);
    assert(!tr_devices_set("100.64.1.0", 0) && tr_devices_set("100.64.1.69", TR_OFF_SOUND));
    write_file(path, "{\"devices\":[{\"address\":\"direct\",\"off\":[\"what\"]}]}");
    tr_devices_load();
    assert(tr_devices_off("direct") == 63u && tr_devices_off("100.64.9.9") == 63u);
}

static int32_t value_of(const struct input_event *e, size_t n, uint16_t type, uint16_t code) {
    for (size_t i = 0; i < n; ++i) {
        if (e[i].type == type && e[i].code == code) return e[i].value;
    }
    assert(!"missing event");
    return 0;
}

static void test_gamepad(void) {
    /* A and d-pad up, full left trigger, left stick fully up and left. */
    uint8_t msg[15] = { 0x24, 1, 1, 0x01, 0x10, 255, 0, 0x00, 0x80, 0xff, 0x7f, 0, 0, 0x00, 0x80 };
    struct input_event e[TR_GAMEPAD_EVENTS];
    size_t n = tr_gamepad_events(msg, sizeof(msg), e);
    assert(n > 0);
    assert(value_of(e, n, EV_KEY, BTN_A) == 1 && value_of(e, n, EV_KEY, BTN_B) == 0);
    assert(value_of(e, n, EV_ABS, ABS_HAT0Y) == -1 && value_of(e, n, EV_ABS, ABS_HAT0X) == 0);
    assert(value_of(e, n, EV_ABS, ABS_Z) == 255);
    assert(value_of(e, n, EV_ABS, ABS_X) == -32768 && value_of(e, n, EV_ABS, ABS_Y) == -32767);
    assert(value_of(e, n, EV_ABS, ABS_RY) == 32767);
    assert(tr_gamepad_events(msg, 14, e) == 0);
    msg[1] = 4;
    assert(tr_gamepad_events(msg, sizeof(msg), e) == 0);
}

int main(void) {
    char dir[] = "/tmp/tr-host-ai-XXXXXX";
    assert(mkdtemp(dir));
    char settings[256];
    snprintf(settings, sizeof(settings), "%s/settings.json", dir);
    setenv("TAILREMOTE_SETTINGS_PATH", settings, 1);
    test_text();
    test_session(settings, dir);
    test_devices(dir);
    test_gamepad();
    char cmd[300];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    assert(system(cmd) == 0);
    puts("host ai ok");
    return 0;
}
