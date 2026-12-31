package io.github.bangmaple.tailremote;

import java.net.URI;
import java.net.URISyntaxException;
import java.util.Locale;

final class Address {
    private Address() {}

    /** Returns a full http(s) address, or null when the text is not one. */
    static String parse(String text) {
        String value = text.trim();
        if (value.isEmpty()) return null;
        if (!value.contains("://")) value = "https://" + value;
        return origin(value) == null ? null : value;
    }

    static boolean sameOrigin(String a, String b) {
        String origin = origin(a);
        return origin != null && origin.equals(origin(b));
    }

    /** What comes after the origin, such as the link that signs in, or "" when there is nothing. */
    static String rest(String address) {
        URI uri = URI.create(address);
        String path = uri.getRawPath() == null ? "" : uri.getRawPath(), query = uri.getRawQuery();
        if (query == null) return path.equals("/") ? "" : path;
        return (path.isEmpty() ? "/" : path) + "?" + query;
    }

    static String origin(String address) {
        if (address == null) return null;
        try {
            URI uri = new URI(address);
            String scheme = uri.getScheme() == null ? "" : uri.getScheme().toLowerCase(Locale.ROOT);
            if (uri.getHost() == null || uri.getUserInfo() != null) return null;
            if (!scheme.equals("http") && !scheme.equals("https")) return null;
            int port = uri.getPort() != -1 ? uri.getPort() : scheme.equals("https") ? 443 : 80;
            return scheme + "://" + uri.getHost().toLowerCase(Locale.ROOT) + ":" + port;
        } catch (URISyntaxException e) {
            return null;
        }
    }
}
