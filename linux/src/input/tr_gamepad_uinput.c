#include "input/tr_gamepad_uinput.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define TR_UINPUT_PATH "/dev/uinput"

/* Pads are closed from other threads when input is turned off. */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;

/* XInput button bits and the codes the Linux xpad driver gives an Xbox 360 pad. */
static const struct { uint16_t bit, code; } k_buttons[] = {
    { 0x0010, BTN_START }, { 0x0020, BTN_SELECT }, { 0x0040, BTN_THUMBL }, { 0x0080, BTN_THUMBR },
    { 0x0100, BTN_TL }, { 0x0200, BTN_TR }, { 0x0400, BTN_MODE },
    { 0x1000, BTN_A }, { 0x2000, BTN_B }, { 0x4000, BTN_X }, { 0x8000, BTN_Y },
};
#define TR_BUTTONS (sizeof(k_buttons) / sizeof(k_buttons[0]))

static const uint16_t k_axes[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ, ABS_HAT0X, ABS_HAT0Y };

bool tr_gamepad_available(void) {
    return access(TR_UINPUT_PATH, W_OK) == 0;
}

static int32_t stick(const uint8_t *p) {
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

/* The message has up as positive; evdev has down as positive. */
static int32_t flip(int32_t v) {
    return v == -32768 ? 32767 : -v;
}

size_t tr_gamepad_events(const uint8_t *msg, size_t len, struct input_event out[TR_GAMEPAD_EVENTS]) {
    if (len != TR_GAMEPAD_MSG_LEN || msg[0] != 0x24 || msg[1] >= TR_GAMEPAD_COUNT) return 0;
    uint16_t buttons = (uint16_t)(msg[3] | (msg[4] << 8));
    size_t n = 0;
#define PUSH(t, c, v) do { out[n] = (struct input_event){ .type = (t), .code = (c), .value = (v) }; ++n; } while (0)
    for (size_t i = 0; i < TR_BUTTONS; ++i) PUSH(EV_KEY, k_buttons[i].code, (buttons & k_buttons[i].bit) != 0);
    PUSH(EV_ABS, ABS_X, stick(msg + 7));
    PUSH(EV_ABS, ABS_Y, flip(stick(msg + 9)));
    PUSH(EV_ABS, ABS_RX, stick(msg + 11));
    PUSH(EV_ABS, ABS_RY, flip(stick(msg + 13)));
    PUSH(EV_ABS, ABS_Z, msg[5]);
    PUSH(EV_ABS, ABS_RZ, msg[6]);
    PUSH(EV_ABS, ABS_HAT0X, (int)((buttons & 0x0008) != 0) - (int)((buttons & 0x0004) != 0));
    PUSH(EV_ABS, ABS_HAT0Y, (int)((buttons & 0x0002) != 0) - (int)((buttons & 0x0001) != 0));
    PUSH(EV_SYN, SYN_REPORT, 0);
#undef PUSH
    return n;
}

static int create_pad(void) {
    int fd = open(TR_UINPUT_PATH, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    int rc = ioctl(fd, UI_SET_EVBIT, EV_KEY) | ioctl(fd, UI_SET_EVBIT, EV_ABS);
    for (size_t i = 0; i < TR_BUTTONS; ++i) rc |= ioctl(fd, UI_SET_KEYBIT, k_buttons[i].code);
    for (size_t i = 0; i < sizeof(k_axes) / sizeof(k_axes[0]); ++i) {
        struct uinput_abs_setup abs = { .code = k_axes[i] };
        bool hat = k_axes[i] == ABS_HAT0X || k_axes[i] == ABS_HAT0Y;
        bool trigger = k_axes[i] == ABS_Z || k_axes[i] == ABS_RZ;
        abs.absinfo.minimum = hat ? -1 : trigger ? 0 : -32768;
        abs.absinfo.maximum = hat ? 1 : trigger ? 255 : 32767;
        if (!hat && !trigger) {
            abs.absinfo.fuzz = 16;
            abs.absinfo.flat = 128;
        }
        rc |= ioctl(fd, UI_ABS_SETUP, &abs);
    }
    struct uinput_setup setup = { .id = { .bustype = BUS_USB, .vendor = 0x045e, .product = 0x028e, .version = 0x0110 } };
    snprintf(setup.name, sizeof(setup.name), "Microsoft X-Box 360 pad");
    if (rc != 0 || ioctl(fd, UI_DEV_SETUP, &setup) != 0 || ioctl(fd, UI_DEV_CREATE) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Destroying the device releases whatever it holds. */
static void destroy_pad(tr_gamepads_t *pads, int i) {
    if (!pads->fd1[i]) return;
    (void)ioctl(pads->fd1[i] - 1, UI_DEV_DESTROY);
    close(pads->fd1[i] - 1);
    pads->fd1[i] = 0;
}

void tr_gamepads_message(tr_gamepads_t *pads, const uint8_t *msg, size_t len) {
    struct input_event evs[TR_GAMEPAD_EVENTS];
    size_t n = tr_gamepad_events(msg, len, evs);
    if (!n) return;
    int i = msg[1];
    pthread_mutex_lock(&mu);
    if (!(msg[2] & 1u)) {
        destroy_pad(pads, i);
    } else {
        if (!pads->fd1[i]) pads->fd1[i] = create_pad() + 1;
        if (pads->fd1[i] && write(pads->fd1[i] - 1, evs, n * sizeof(evs[0])) < 0 && errno != EAGAIN) {
            destroy_pad(pads, i);
        }
    }
    pthread_mutex_unlock(&mu);
}

void tr_gamepads_close(tr_gamepads_t *pads) {
    pthread_mutex_lock(&mu);
    for (int i = 0; i < TR_GAMEPAD_COUNT; ++i) destroy_pad(pads, i);
    pthread_mutex_unlock(&mu);
}
