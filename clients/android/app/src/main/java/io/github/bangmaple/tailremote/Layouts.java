package io.github.bangmaple.tailremote;

/** Sizes in dp. A window under 480 high is a phone on its side, which keeps the phone's look. */
final class Layouts {
    private Layouts() {}

    static int columns(int listWidth, int windowHeight) {
        return windowHeight >= 480 && listWidth >= 600 ? 2 : 1;
    }

    /** The width a screen may use of the width it has. */
    static int width(int available, int windowHeight, int max) {
        return windowHeight >= 480 ? Math.min(available, max) : available;
    }
}
