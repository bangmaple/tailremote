package io.github.bangmaple.tailremote;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import java.util.List;

/** Turns speech into text. Main thread only. */
final class Speech implements RecognitionListener {
    static final int ASK_SPEECH = 4;

    /** The words so far; `end` once they are final. `error` is the name a browser uses, or empty. */
    interface Listener { void heard(String text, boolean end, String error); }

    private final Activity activity;
    private SpeechRecognizer recognizer;
    private Listener listener;
    private String language = "";

    Speech(Activity activity) { this.activity = activity; }

    void listen(String lang, Listener listener) {
        this.listener = listener;
        language = lang;
        if (activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            activity.requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, ASK_SPEECH);
            return;
        }
        if (!SpeechRecognizer.isRecognitionAvailable(activity)) {
            heard("", false, "service-not-allowed");
            return;
        }
        if (recognizer == null) {
            recognizer = SpeechRecognizer.createSpeechRecognizer(activity);
            recognizer.setRecognitionListener(this);
        }
        recognizer.startListening(new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH)
                .putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM)
                .putExtra(RecognizerIntent.EXTRA_LANGUAGE, lang)
                .putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true));
    }

    /** The person answered the microphone question. */
    void permitted(boolean yes) {
        if (listener == null) return;
        if (yes) listen(language, listener);
        else heard("", false, "not-allowed");
    }

    void mute() {
        listener = null;
        if (recognizer != null) recognizer.cancel();
    }

    void close() {
        mute();
        if (recognizer != null) recognizer.destroy();
        recognizer = null;
    }

    private void heard(String text, boolean end, String error) {
        Listener now = listener;
        if (now == null) return;
        if (end || !error.isEmpty()) listener = null;
        now.heard(text, end, error);
    }

    /** The names a browser uses. */
    static String error(int code) {
        switch (code) {
            case SpeechRecognizer.ERROR_NO_MATCH:
            case SpeechRecognizer.ERROR_SPEECH_TIMEOUT:
                return "no-speech";
            case SpeechRecognizer.ERROR_CLIENT:
            case SpeechRecognizer.ERROR_RECOGNIZER_BUSY:
                return "aborted";
            case SpeechRecognizer.ERROR_INSUFFICIENT_PERMISSIONS:
                return "not-allowed";
            case SpeechRecognizer.ERROR_AUDIO:
                return "audio-capture";
            case SpeechRecognizer.ERROR_NETWORK:
            case SpeechRecognizer.ERROR_NETWORK_TIMEOUT:
            case SpeechRecognizer.ERROR_SERVER:
                return "network";
            default:
                return "language-not-supported";
        }
    }

    private static String best(Bundle results) {
        List<String> texts = results.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
        return texts == null || texts.isEmpty() || texts.get(0) == null ? "" : texts.get(0);
    }

    @Override
    public void onPartialResults(Bundle results) {
        String text = best(results);
        if (!text.isEmpty()) heard(text, false, "");
    }

    @Override
    public void onResults(Bundle results) {
        String text = best(results);
        heard(text, !text.isEmpty(), text.isEmpty() ? "no-speech" : "");
    }

    @Override
    public void onError(int code) {
        heard("", false, error(code));
    }

    @Override
    public void onReadyForSpeech(Bundle params) {}

    @Override
    public void onBeginningOfSpeech() {}

    @Override
    public void onRmsChanged(float level) {}

    @Override
    public void onBufferReceived(byte[] buffer) {}

    @Override
    public void onEndOfSpeech() {}

    @Override
    public void onEvent(int type, Bundle params) {}
}
