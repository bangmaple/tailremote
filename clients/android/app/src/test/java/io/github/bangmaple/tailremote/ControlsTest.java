package io.github.bangmaple.tailremote;

import static org.junit.Assert.assertEquals;

import android.view.InputDevice;
import android.view.KeyEvent;
import org.junit.Test;

public class ControlsTest {
    private static Controls.Route route(int key, int source) {
        return Controls.route(key, source);
    }

    @Test
    public void controllerKeysStayInThePage() {
        int pad = InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_KEYBOARD;
        assertEquals(Controls.Route.PAGE, route(KeyEvent.KEYCODE_BUTTON_B, pad));
        assertEquals(Controls.Route.PAGE, route(KeyEvent.KEYCODE_DPAD_LEFT, pad));
        assertEquals(Controls.Route.SELECT, route(KeyEvent.KEYCODE_BACK, pad));
        assertEquals(Controls.Route.SYSTEM, route(KeyEvent.KEYCODE_VOLUME_UP, pad));
    }

    @Test
    public void keyboardAndMouse() {
        assertEquals(Controls.Route.PAGE, route(KeyEvent.KEYCODE_ESCAPE, InputDevice.SOURCE_KEYBOARD));
        assertEquals(Controls.Route.SYSTEM, route(KeyEvent.KEYCODE_TAB, InputDevice.SOURCE_KEYBOARD));
        assertEquals(Controls.Route.SYSTEM, route(KeyEvent.KEYCODE_BACK, InputDevice.SOURCE_KEYBOARD));
        assertEquals(Controls.Route.MOUSE_BACK, route(KeyEvent.KEYCODE_BACK, InputDevice.SOURCE_MOUSE));
    }

    @Test
    public void widthIsUsedOnlyWhereThereIsRoom() {
        assertEquals(1, Layouts.columns(380, 800));
        assertEquals(1, Layouts.columns(800, 360));
        assertEquals(2, Layouts.columns(928, 752));
        assertEquals(800, Layouts.width(800, 360, 640));
        assertEquals(640, Layouts.width(1280, 752, 640));
    }
}
