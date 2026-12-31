package io.github.bangmaple.tailremote;

import static org.junit.Assert.assertEquals;

import org.junit.Test;

public final class SpeechTest {
    @Test
    public void silenceIsNotAFailure() {
        assertEquals("no-speech", Speech.error(7));
        assertEquals("aborted", Speech.error(8));
        assertEquals("not-allowed", Speech.error(9));
    }
}
