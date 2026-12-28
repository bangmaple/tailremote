package io.github.bangmaple.tailremote;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.DownloadManager;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.webkit.CookieManager;
import android.webkit.JavascriptInterface;
import android.webkit.PermissionRequest;
import android.webkit.URLUtil;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;
import java.io.ByteArrayInputStream;
import java.util.ArrayList;
import java.util.List;

public final class MainActivity extends Activity {
    private static final int PICK_FILES = 1;
    private static final int ASK_MEDIA = 2;

    // WebView refuses clipboard reads, and plain http pages have no navigator.clipboard at all.
    private static final String CLIPBOARD_SHIM =
            "Object.defineProperty(navigator,'clipboard',{configurable:true,value:{"
                    + "readText:async()=>TailRemoteApp.readText(),"
                    + "writeText:async(t)=>TailRemoteApp.writeText(String(t))}});";

    private FrameLayout root;
    private WebView web;
    private View fullscreen;
    private WebChromeClient.CustomViewCallback fullscreenDone;
    private ValueCallback<Uri[]> filesDone;
    private PermissionRequest mediaRequest;
    private volatile String address;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        root.setOnApplyWindowInsetsListener((view, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars()
                        | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom);
                return WindowInsets.CONSUMED;
            }
            return view.onApplyWindowInsets(insets);
        });
        setContentView(root);
        if (Build.VERSION.SDK_INT >= 33) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(0, this::goBack);
        }
        showAddress();
    }

    // Android 12 and older; newer versions use the callback registered in onCreate.
    @SuppressLint("GestureBackNavigation")
    @Override
    public void onBackPressed() {
        goBack();
    }

    private void goBack() {
        if (fullscreen != null) leaveFullscreen();
        else if (web == null) finish();
        else new AlertDialog.Builder(this)
                    .setMessage(R.string.leave)
                    .setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(android.R.string.ok, (d, w) -> showAddress())
                    .show();
    }

    private void showAddress() {
        closeWeb();
        SharedPreferences saved = getPreferences(MODE_PRIVATE);
        int gap = Math.round(24 * getResources().getDisplayMetrics().density);

        TextView label = new TextView(this);
        label.setText(R.string.address_label);
        label.setTextColor(Color.WHITE);
        EditText field = new EditText(this);
        field.setId(View.generateViewId());
        label.setLabelFor(field.getId());
        field.setTextColor(Color.WHITE);
        field.setHintTextColor(Color.GRAY);
        field.setHint(R.string.address_hint);
        field.setSingleLine();
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        field.setText(saved.getString("address", ""));
        Button connect = new Button(this);
        connect.setText(R.string.connect);
        connect.setOnClickListener(v -> {
            String parsed = Address.parse(field.getText().toString());
            if (parsed == null) {
                field.setError(getString(R.string.address_bad));
                return;
            }
            saved.edit().putString("address", parsed).apply();
            getSystemService(InputMethodManager.class).hideSoftInputFromWindow(field.getWindowToken(), 0);
            openWeb(parsed);
        });
        field.setOnEditorActionListener((v, action, event) -> connect.performClick());

        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setGravity(Gravity.CENTER);
        form.setPadding(gap, gap, gap, gap);
        form.addView(label);
        form.addView(field, new LinearLayout.LayoutParams(-1, -2));
        form.addView(connect, new LinearLayout.LayoutParams(-1, -2));
        root.addView(form);
    }

    private void openWeb(String target) {
        root.removeAllViews();
        address = target;
        web = new WebView(this);
        WebSettings settings = web.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setMediaPlaybackRequiresUserGesture(false);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        web.addJavascriptInterface(new Clipboard(), "TailRemoteApp");
        web.setWebViewClient(new Pages());
        web.setWebChromeClient(new Chrome());
        web.setDownloadListener((url, agent, disposition, type, size) -> download(url, disposition, type));
        root.addView(web, new FrameLayout.LayoutParams(-1, -1));
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        web.loadUrl(target);
        web.requestFocus();
    }

    private void closeWeb() {
        leaveFullscreen();
        root.removeAllViews();
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (web != null) web.destroy();
        web = null;
        address = null;
        mediaRequest = null;
    }

    @Override
    protected void onDestroy() {
        closeWeb();
        super.onDestroy();
    }

    private void leaveFullscreen() {
        if (fullscreen == null) return;
        root.removeView(fullscreen);
        fullscreen = null;
        if (web != null) web.setVisibility(View.VISIBLE);
        if (Build.VERSION.SDK_INT >= 30) getWindow().getInsetsController().show(WindowInsets.Type.systemBars());
        fullscreenDone.onCustomViewHidden();
    }

    private void download(String url, String disposition, String type) {
        // The host's cookie goes with the request, so never send it anywhere else.
        if (!Address.sameOrigin(address, url)) return;
        String name = URLUtil.guessFileName(url, disposition, type);
        DownloadManager.Request request = new DownloadManager.Request(Uri.parse(url))
                .setTitle(name)
                .setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED)
                .setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, name);
        String cookies = CookieManager.getInstance().getCookie(url);
        if (cookies != null) request.addRequestHeader("Cookie", cookies);
        getSystemService(DownloadManager.class).enqueue(request);
        toast(getString(R.string.downloading, name));
    }

    private void toast(String text) {
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }

    @Override
    protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        if (code != PICK_FILES || filesDone == null) return;
        Uri[] picked = null;
        if (result == RESULT_OK && data != null) {
            ClipData many = data.getClipData();
            if (many != null) {
                picked = new Uri[many.getItemCount()];
                for (int i = 0; i < picked.length; i++) picked[i] = many.getItemAt(i).getUri();
            } else if (data.getData() != null) {
                picked = new Uri[] {data.getData()};
            }
        }
        filesDone.onReceiveValue(picked);
        filesDone = null;
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] names, int[] results) {
        super.onRequestPermissionsResult(code, names, results);
        if (code == ASK_MEDIA) answerMedia();
    }

    private static String androidPermission(String resource) {
        if (resource.equals(PermissionRequest.RESOURCE_AUDIO_CAPTURE)) return Manifest.permission.RECORD_AUDIO;
        if (resource.equals(PermissionRequest.RESOURCE_VIDEO_CAPTURE)) return Manifest.permission.CAMERA;
        return null;
    }

    private void answerMedia() {
        if (mediaRequest == null) return;
        List<String> granted = new ArrayList<>();
        for (String resource : mediaRequest.getResources()) {
            String permission = androidPermission(resource);
            if (permission != null && checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED)
                granted.add(resource);
        }
        if (granted.isEmpty()) mediaRequest.deny();
        else mediaRequest.grant(granted.toArray(new String[0]));
        mediaRequest = null;
    }

    private final class Clipboard {
        @JavascriptInterface
        public String readText() {
            ClipData clip = getSystemService(ClipboardManager.class).getPrimaryClip();
            if (clip == null || clip.getItemCount() == 0) return "";
            CharSequence text = clip.getItemAt(0).coerceToText(MainActivity.this);
            return text == null ? "" : text.toString();
        }

        @JavascriptInterface
        public void writeText(String text) {
            getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("TailRemote", text));
        }
    }

    private final class Pages extends WebViewClient {
        @Override
        public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
            Uri url = request.getUrl();
            // Only the host may run in here, because the page can use the clipboard bridge.
            if (Address.sameOrigin(address, url.toString())) return false;
            String scheme = url.getScheme();
            if (request.isForMainFrame() && request.hasGesture() && ("http".equals(scheme) || "https".equals(scheme))) {
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, url));
                } catch (ActivityNotFoundException e) {
                    toast(url.toString());
                }
            }
            return true;
        }

        // The clipboard bridge is visible to every frame, so nothing from another origin may load,
        // including form posts and frames, which shouldOverrideUrlLoading does not see.
        @Override
        public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
            if (Address.sameOrigin(address, request.getUrl().toString())) return null;
            return new WebResourceResponse("text/plain", "utf-8", new ByteArrayInputStream(new byte[0]));
        }

        @Override
        public void onPageStarted(WebView view, String url, Bitmap icon) {
            view.evaluateJavascript(CLIPBOARD_SHIM, null);
        }

        @Override
        public void onPageFinished(WebView view, String url) {
            view.evaluateJavascript(CLIPBOARD_SHIM, null);
        }

        @Override
        public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
            if (!request.isForMainFrame() || view != web) return;
            toast(getString(R.string.load_failed, error.getDescription()));
            view.post(MainActivity.this::showAddress);
        }
    }

    private final class Chrome extends WebChromeClient {
        // Replaces the grey play icon WebView shows before the first video frame.
        @Override
        public Bitmap getDefaultVideoPoster() {
            return Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888);
        }

        @Override
        public void onPermissionRequest(PermissionRequest request) {
            if (!Address.sameOrigin(address, request.getOrigin().toString())) {
                request.deny();
                return;
            }
            if (mediaRequest != null) mediaRequest.deny();
            mediaRequest = request;
            List<String> missing = new ArrayList<>();
            for (String resource : request.getResources()) {
                String permission = androidPermission(resource);
                if (permission != null && checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED)
                    missing.add(permission);
            }
            if (missing.isEmpty()) answerMedia();
            else requestPermissions(missing.toArray(new String[0]), ASK_MEDIA);
        }

        @Override
        public void onPermissionRequestCanceled(PermissionRequest request) {
            if (mediaRequest == request) mediaRequest = null;
        }

        @Override
        public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> done, FileChooserParams params) {
            if (filesDone != null) filesDone.onReceiveValue(null);
            filesDone = done;
            Intent pick = params.createIntent();
            pick.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, params.getMode() == FileChooserParams.MODE_OPEN_MULTIPLE);
            try {
                startActivityForResult(pick, PICK_FILES);
            } catch (ActivityNotFoundException e) {
                filesDone = null;
                return false;
            }
            return true;
        }

        @Override
        public void onShowCustomView(View view, CustomViewCallback done) {
            if (fullscreen != null) {
                done.onCustomViewHidden();
                return;
            }
            fullscreen = view;
            fullscreenDone = done;
            web.setVisibility(View.INVISIBLE);
            root.addView(view, new FrameLayout.LayoutParams(-1, -1));
            if (Build.VERSION.SDK_INT >= 30) {
                WindowInsetsController bars = getWindow().getInsetsController();
                bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                bars.hide(WindowInsets.Type.systemBars());
            }
        }

        @Override
        public void onHideCustomView() {
            leaveFullscreen();
        }
    }
}
