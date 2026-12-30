package io.github.bangmaple.tailremote;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.function.Consumer;
import org.json.JSONObject;

/** Listens and reads aloud for the page, because a WebView can do neither. Main thread only. */
final class Speech implements RecognitionListener {
    static final int ASK_SPEECH = 4;

    /** The parts of the Web Speech API that web/agents/voice.js uses. */
    static final String SHIM = "if(!window.tailremoteSaid){(()=>{let last=0,open=null;const said=new Map();"
            + "window.SpeechRecognition=class{"
            + "start(){this.id=++last;open=this;TailRemoteApp.listen(this.id,this.lang||'');}"
            + "abort(){if(open!==this)return;open=null;TailRemoteApp.mute();setTimeout(()=>this.onend?.());}"
            + "stop(){this.abort();}};"
            + "window.tailremoteHeard=(id,text,final,error)=>{const r=open;if(r?.id!==id)return;if(final||error)open=null;"
            + "if(error)r.onerror?.({error});"
            + "else r.onresult?.({resultIndex:0,results:[Object.assign([{transcript:text}],{isFinal:final})]});"
            + "if(final||error)r.onend?.();};"
            + "window.SpeechSynthesisUtterance=class{constructor(text){this.text=text;}};"
            + "Object.defineProperty(window,'speechSynthesis',{configurable:true,value:{"
            + "speak(u){said.set(++last,u);TailRemoteApp.speak(last,u.text,u.lang||'');},"
            + "cancel(){said.clear();TailRemoteApp.hush();}}});"
            + "window.tailremoteSaid=(id)=>{const u=said.get(id);said.delete(id);u?.onend?.();};})();}";

    private final Activity activity;
    private final Consumer<String> page;
    private SpeechRecognizer recognizer;
    private int listening;
    private String language = "";
    private TextToSpeech voice;
    private boolean ready;
    private final List<Runnable> waiting = new ArrayList<>();

    /** `page` runs JavaScript in the page on screen. */
    Speech(Activity activity, Consumer<String> page) {
        this.activity = activity;
        this.page = page;
    }

    void listen(int id, String lang) {
        listening = id;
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
        if (listening == 0) return;
        if (yes) listen(listening, language);
        else heard("", false, "not-allowed");
    }

    void mute() {
        listening = 0;
        if (recognizer != null) recognizer.cancel();
    }

    void speak(int id, String text, String lang) {
        if (text.trim().isEmpty()) {
            said(id);
            return;
        }
        Runnable say = () -> {
            voice.setLanguage(Locale.forLanguageTag(lang));
            if (voice.speak(text, TextToSpeech.QUEUE_ADD, null, String.valueOf(id)) != TextToSpeech.SUCCESS) said(id);
        };
        if (ready) {
            say.run();
            return;
        }
        waiting.add(say);
        if (voice != null) return;
        voice = new TextToSpeech(activity, status -> activity.runOnUiThread(() -> {
            if (voice == null) return;
            // Without an engine speak() fails, and that counts as said.
            ready = true;
            voice.setOnUtteranceProgressListener(new UtteranceProgressListener() {
                @Override
                public void onStart(String id) {}

                @Override
                public void onDone(String id) {
                    activity.runOnUiThread(() -> said(Integer.parseInt(id)));
                }

                @Override
                public void onError(String id) {
                    onDone(id);
                }
            });
            List<Runnable> all = new ArrayList<>(waiting);
            waiting.clear();
            all.forEach(Runnable::run);
        }));
    }

    void hush() {
        waiting.clear();
        if (voice != null) voice.stop();
    }

    void close() {
        mute();
        hush();
        if (recognizer != null) recognizer.destroy();
        if (voice != null) voice.shutdown();
        recognizer = null;
        voice = null;
        ready = false;
    }

    private void said(int id) {
        page.accept("window.tailremoteSaid?.(" + id + ")");
    }

    private void heard(String text, boolean end, String error) {
        int id = listening;
        if (id == 0) return;
        if (end || !error.isEmpty()) listening = 0;
        page.accept(script(id, text, end, error));
    }

    static String script(int id, String text, boolean end, String error) {
        return "window.tailremoteHeard?.(" + id + "," + JSONObject.quote(text) + "," + end + "," + JSONObject.quote(error) + ")";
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
