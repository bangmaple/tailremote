package io.github.bangmaple.tailremote;

import static org.junit.Assert.assertEquals;

import org.junit.Test;

public final class SpeechTest {
    @Test
    public void heardTextCannotLeaveItsString() {
        assertEquals("window.tailremoteHeard?.(3,\"a\\\"),alert(1)//\",true,\"\")", Speech.script(3, "a\"),alert(1)//", true, ""));
    }

    @Test
    public void silenceIsNotAFailure() {
        assertEquals("no-speech", Speech.error(7));
        assertEquals("aborted", Speech.error(8));
        assertEquals("not-allowed", Speech.error(9));
    }
}
