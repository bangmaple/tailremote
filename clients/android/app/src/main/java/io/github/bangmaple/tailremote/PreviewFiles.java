package io.github.bangmaple.tailremote;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.graphics.Bitmap;
import android.graphics.ImageDecoder;
import android.graphics.pdf.PdfRenderer;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.webkit.MimeTypeMap;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.UUID;
import java.util.function.Consumer;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.xmlpull.v1.XmlPullParser;
import org.xmlpull.v1.XmlPullParserException;

/** Copies of the shown files, for as long as the app runs. As a provider it lends one of them to the app that opens it. */
public final class PreviewFiles extends ContentProvider {
    /** Something to look at: a file by its path, or a picture that a tool gave the agent, as "place number". */
    static final class Item {
        final String path, picture;

        Item(String path, String picture) {
            this.path = path;
            this.picture = picture;
        }

        String name(Pieces pieces) { return picture != null ? pieces.words(R.string.agents_picture) : path.substring(path.lastIndexOf('/') + 1); }
        boolean isImage() { return picture != null || AgentRules.isImage(path); }
    }

    /** No file and not missing: too large to load unasked, or the connection failed. */
    static final class Shown {
        File file;
        Bitmap picture;
        String text;
        boolean missing;
    }

    private static final long LIMIT = 25_000_000, MOST = 200_000_000;
    private static final int LETTERS = 1_000_000;
    private static final Map<String, Shown> KEPT = new LinkedHashMap<>();
    private static boolean cleaned;

    private static File folder(Context context) { return new File(context.getCacheDir(), "previews"); }

    /** `key` names the message: a later one that names the same file shows it as it is then. */
    static void load(Pieces pieces, AgentChat chat, Item item, String key, boolean any, Consumer<Shown> done) {
        String whole = chat.list.host.origin + '\n' + chat.id + '\n' + (chat.subagent == null ? "" : chat.subagent.id) + '\n' + key + '\n' + item.path + '\n' + item.picture;
        Shown known = KEPT.get(whole);
        if (known != null) {
            done.accept(known);
            return;
        }
        File folder = folder(pieces.activity);
        if (!cleaned) {
            cleaned = true;
            File[] old = folder.listFiles();
            for (int i = 0; old != null && i < old.length; i++) remove(old[i]);
        }
        String title = item.name(pieces);
        chat.list.host.run(() -> {
            byte[] data = item.picture != null ? chat.picture(item.picture) : chat.list.host.file(item.path, any ? MOST : LIMIT);
            return data == null ? new Shown() : keep(folder, title, item, data);
        }, found -> {
            if (found.file != null) {
                KEPT.put(whole, found);
                if (KEPT.size() > 60) {
                    String first = KEPT.keySet().iterator().next();
                    remove(KEPT.remove(first).file.getParentFile());
                }
            }
            done.accept(found);
        }, e -> {
            Shown none = new Shown();
            none.missing = e.status == 404 || e.status == 403;
            done.accept(none);
        });
    }

    private static void remove(File folder) {
        File[] inside = folder.listFiles();
        for (int i = 0; inside != null && i < inside.length; i++) inside[i].delete();
        folder.delete();
    }

    private static Shown keep(File folder, String title, Item item, byte[] data) throws IOException {
        File place = new File(folder, UUID.randomUUID().toString());
        if (!place.mkdirs()) throw new IOException();
        Shown made = new Shown();
        // Other apps go by the ending of the name, which a picture from a tool does not have.
        String name = item.picture != null ? title + (data.length > 3 && data[0] == (byte) 0xFF ? ".jpg" : data.length > 3 && data[0] == 'G' ? ".gif" : data.length > 3 && data[0] == 'R' ? ".webp" : ".png") : title;
        made.file = new File(place, name.isEmpty() || name.equals(".") || name.equals("..") ? "file" : name);
        try (FileOutputStream out = new FileOutputStream(made.file)) {
            out.write(data);
        }
        String kind = kind(made.file);
        try {
            if (item.isImage()) made.picture = image(ImageDecoder.createSource(ByteBuffer.wrap(data)), 1000);
            else if (kind.equals("pdf")) made.picture = firstPage(made.file);
            else if (kind.equals("docx")) made.text = words(made.file);
            else made.text = text(data);
        } catch (IOException | RuntimeException | OutOfMemoryError e) {
            // It cannot be drawn here, but another app may open it.
        }
        return made;
    }

    static String kind(File file) {
        String name = file.getName();
        return name.substring(name.lastIndexOf('.') + 1).toLowerCase(Locale.ROOT);
    }

    static Bitmap image(ImageDecoder.Source source, int most) throws IOException {
        return ImageDecoder.decodeBitmap(source, (decoder, info, from) -> {
            int large = Math.max(info.getSize().getWidth(), info.getSize().getHeight());
            if (large > most) decoder.setTargetSize(Math.max(1, (int) ((long) info.getSize().getWidth() * most / large)), Math.max(1, (int) ((long) info.getSize().getHeight() * most / large)));
        });
    }

    private static Bitmap firstPage(File file) throws IOException {
        try (ParcelFileDescriptor in = ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY); PdfRenderer pdf = new PdfRenderer(in)) {
            return page(pdf, 0, 600);
        }
    }

    static Bitmap page(PdfRenderer pdf, int at, int width) {
        try (PdfRenderer.Page page = pdf.openPage(at)) {
            Bitmap picture = Bitmap.createBitmap(width, Math.max(1, Math.min(width * 4, width * page.getHeight() / Math.max(1, page.getWidth()))), Bitmap.Config.ARGB_8888);
            picture.eraseColor(0xFFFFFFFF);
            page.render(picture, null, null, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY);
            return picture;
        }
    }

    /** Null when it is no text. */
    static String text(byte[] data) {
        for (int i = 0; i < Math.min(8192, data.length); i++) if (data[i] == 0) return null;
        return new String(data, 0, Math.min(LETTERS, data.length), StandardCharsets.UTF_8);
    }

    /** The words of a Word document. Android draws none by itself. */
    static String words(File file) throws IOException {
        try (ZipInputStream zip = new ZipInputStream(new FileInputStream(file))) {
            for (ZipEntry entry; (entry = zip.getNextEntry()) != null; ) if (entry.getName().equals("word/document.xml")) return words(zip);
        }
        return null;
    }

    private static String words(InputStream in) throws IOException {
        StringBuilder all = new StringBuilder();
        try {
            XmlPullParser xml = android.util.Xml.newPullParser();
            xml.setInput(in, null);
            boolean text = false;
            for (int what; (what = xml.next()) != XmlPullParser.END_DOCUMENT && all.length() < LETTERS; ) {
                String name = xml.getName();
                if (what == XmlPullParser.TEXT && text) all.append(xml.getText());
                else if (what == XmlPullParser.START_TAG) {
                    text = name.equals("w:t");
                    if (name.equals("w:tab")) all.append('\t');
                    else if (name.equals("w:br")) all.append('\n');
                } else if (what == XmlPullParser.END_TAG) {
                    text = false;
                    if (name.equals("w:p")) all.append('\n');
                }
            }
        } catch (XmlPullParserException e) {
            throw new IOException(e);
        }
        return all.toString();
    }

    // Lending a file to another app.

    static Uri address(Context context, File file) {
        return new Uri.Builder().scheme("content").authority(context.getPackageName() + ".previews").appendPath(file.getParentFile().getName()).appendPath(file.getName()).build();
    }

    static String type(File file) {
        String type = MimeTypeMap.getSingleton().getMimeTypeFromExtension(kind(file));
        return type == null ? "application/octet-stream" : type;
    }

    private File file(Uri address) throws FileNotFoundException {
        java.util.List<String> parts = address.getPathSegments();
        File[] all = folder(getContext()).listFiles();
        if (parts.size() == 2 && all != null) for (File place : all) {
            File[] inside = place.getName().equals(parts.get(0)) ? place.listFiles() : null;
            if (inside != null) for (File file : inside) if (file.getName().equals(parts.get(1))) return file;
        }
        throw new FileNotFoundException();
    }

    @Override public boolean onCreate() { return true; }

    @Override
    public ParcelFileDescriptor openFile(Uri address, String mode) throws FileNotFoundException {
        if (!mode.equals("r")) throw new FileNotFoundException();
        return ParcelFileDescriptor.open(file(address), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri address, String[] columns, String where, String[] values, String order) {
        try {
            File file = file(address);
            String[] wanted = columns == null ? new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE} : columns;
            MatrixCursor cursor = new MatrixCursor(wanted, 1);
            cursor.addRow(Arrays.stream(wanted).map(name -> name.equals(OpenableColumns.DISPLAY_NAME) ? file.getName() : name.equals(OpenableColumns.SIZE) ? file.length() : null).toArray());
            return cursor;
        } catch (FileNotFoundException e) {
            return null;
        }
    }

    @Override
    public String getType(Uri address) {
        try {
            return type(file(address));
        } catch (FileNotFoundException e) {
            return null;
        }
    }

    @Override public Uri insert(Uri address, ContentValues values) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri address, String where, String[] values) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri address, ContentValues values, String where, String[] parts) { throw new UnsupportedOperationException(); }
}
