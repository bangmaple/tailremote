package io.github.bangmaple.tailremote;

import android.graphics.Bitmap;
import android.graphics.ImageDecoder;
import android.text.Html;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Title and picture of a web page, as it offers them for links. */
final class LinkPages {
    static final class Page {
        String title;
        Bitmap picture;
    }

    private static final ExecutorService POOL = Executors.newFixedThreadPool(3);
    private static final Map<String, Page> KNOWN = new HashMap<>();
    private static final Pattern META = Pattern.compile("<meta\\s[^>]{0,2000}>", Pattern.CASE_INSENSITIVE), TITLE = Pattern.compile("<title[^>]{0,200}>([^<]{1,500})", Pattern.CASE_INSENSITIVE);

    private LinkPages() {}

    static void load(String address, Consumer<Page> done) {
        Page known = KNOWN.get(address);
        if (known != null) {
            done.accept(known);
            return;
        }
        POOL.execute(() -> {
            Page page = new Page();
            try {
                URL[] at = {new URL(address)};
                String text = new String(read(at, 300_000, "text/html"), StandardCharsets.UTF_8);
                page.title = title(text);
                String picture = meta(text, "og:image");
                if (picture != null) {
                    URL[] from = {new URL(at[0], picture)};
                    page.picture = PreviewFiles.image(ImageDecoder.createSource(ByteBuffer.wrap(read(from, 5_000_000, "image/"))), 240);
                }
            } catch (IOException | RuntimeException | OutOfMemoryError e) {
                // The address itself is enough.
            }
            AgentsHost.MAIN.post(() -> {
                if (KNOWN.size() > 100) KNOWN.clear();
                KNOWN.put(address, page);
                done.accept(page);
            });
        });
    }

    static String title(String text) {
        String title = meta(text, "og:title");
        if (title != null) return title;
        Matcher found = TITLE.matcher(text);
        return found.find() ? plain(found.group(1)) : null;
    }

    static String meta(String text, String name) {
        Matcher tags = META.matcher(text);
        while (tags.find()) {
            String tag = tags.group();
            if (!tag.contains(name + "\"") && !tag.contains(name + "'")) continue;
            Matcher content = Pattern.compile("content\\s*=\\s*(?:\"([^\"]+)\"|'([^']+)')", Pattern.CASE_INSENSITIVE).matcher(tag);
            if (content.find()) return plain(content.group(1) != null ? content.group(1) : content.group(2));
        }
        return null;
    }

    private static String plain(String text) { return Html.fromHtml(text, Html.FROM_HTML_MODE_LEGACY).toString().trim(); }

    /** `at` holds the address and, afterwards, the one it led to. Only https, also on the way. */
    private static byte[] read(URL[] at, int most, String type) throws IOException {
        for (int i = 0; i < 5; i++) {
            if (!at[0].getProtocol().equals("https")) throw new IOException();
            HttpURLConnection connection = (HttpURLConnection) at[0].openConnection();
            try {
                connection.setConnectTimeout(8000);
                connection.setReadTimeout(8000);
                connection.setInstanceFollowRedirects(false);
                connection.setRequestProperty("Accept", type.equals("image/") ? "image/*" : type);
                int status = connection.getResponseCode();
                if (status >= 300 && status < 400 && connection.getHeaderField("Location") != null) {
                    at[0] = new URL(at[0], connection.getHeaderField("Location"));
                    continue;
                }
                String kind = connection.getContentType();
                if (status != 200 || kind == null || !kind.startsWith(type)) throw new IOException();
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                try (InputStream in = connection.getInputStream()) {
                    byte[] buffer = new byte[1 << 15];
                    for (int n; out.size() < most && (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
                }
                return out.toByteArray();
            } finally {
                connection.disconnect();
            }
        }
        throw new IOException();
    }
}
