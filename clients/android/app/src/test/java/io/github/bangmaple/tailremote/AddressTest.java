package io.github.bangmaple.tailremote;

import static org.junit.Assert.*;

import org.junit.Test;

public class AddressTest {
    @Test public void parses() {
        assertEquals("https://pc.example.ts.net", Address.parse(" pc.example.ts.net "));
        assertEquals("http://10.0.2.2:8080/?token=a", Address.parse("http://10.0.2.2:8080/?token=a"));
        for (String bad : new String[] {"", "javascript://x", "file:///etc/hosts", "a b", "https://user@evil.example"})
            assertNull(bad, Address.parse(bad));
    }

    @Test public void findsTheLinkThatSignsIn() {
        for (String plain : new String[] {"https://pc.example", "https://pc.example/", "http://10.0.0.2:8080"}) assertEquals("", Address.rest(plain));
        assertEquals("/?token=a%2Fb", Address.rest("https://pc.example?token=a%2Fb"));
        assertEquals("/?token=a", Address.rest("https://pc.example/?token=a"));
        assertEquals("/t/abc", Address.rest("http://10.0.0.2:8080/t/abc"));
    }

    @Test public void comparesOrigins() {
        assertTrue(Address.sameOrigin("https://PC.example/", "https://pc.example:443/api"));
        assertFalse(Address.sameOrigin("https://pc.example/", "http://pc.example/"));
        assertFalse(Address.sameOrigin("http://pc.example:1/", "http://pc.example:2/"));
        assertFalse(Address.sameOrigin("https://pc.example/", "https://pc.example.evil.example/"));
        assertFalse(Address.sameOrigin(null, null));
    }
}
