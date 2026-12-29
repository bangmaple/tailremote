package io.github.bangmaple.tailremote;

import android.view.InputDevice;
import android.view.KeyEvent;

/** What happens to a key while a session is on screen. */
final class Controls {
    private Controls() {}

    enum Route {
        /** Android's own handling. */
        SYSTEM,
        /** To the page only, so Android cannot turn it into Back or a focus move. */
        PAGE,
        /** A mouse button that Android reports as Back. */
        MOUSE_BACK,
        /** A controller's Back button: the page knows it as Select. */
        SELECT
    }

    static boolean isController(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    /** `source` is the event's own source bits. */
    static Route route(int keyCode, int source) {
        if (keyCode == KeyEvent.KEYCODE_BACK) {
            if (isController(source)) return Route.SELECT;
            return (source & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE ? Route.MOUSE_BACK : Route.SYSTEM;
        }
        // Android makes Back out of an Escape that nothing took.
        if (keyCode == KeyEvent.KEYCODE_ESCAPE) return Route.PAGE;
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN
                || keyCode == KeyEvent.KEYCODE_VOLUME_MUTE) return Route.SYSTEM;
        return isController(source) ? Route.PAGE : Route.SYSTEM;
    }
}
