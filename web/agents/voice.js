// Dictation: what is heard goes into the message box, and the person reads it and sends it.

export function createVoice({ language, write, say, ended }) {
  // This page can be a layer in the viewer. The phone apps give speech and the microphone to the top page only.
  const home = window.parent ?? window;
  const Recognition = home.SpeechRecognition || home.webkitSpeechRecognition;
  let on = false;
  let recognition = null;
  let kept = '';
  let interim = '';
  let hint = 0;
  let end = 0;

  function waitForWords() {
    clearTimeout(hint);
    clearTimeout(end);
    if (!kept && !interim) hint = setTimeout(() => say('Nothing heard yet. Check the microphone and the language.'), 8000);
    // A forgotten microphone must not stay on.
    end = setTimeout(stop, 30000);
  }

  function listen() {
    if (!on || recognition) return;
    recognition = new Recognition();
    recognition.lang = language();
    recognition.continuous = true;
    recognition.interimResults = true;
    recognition.onresult = (event) => {
      if (!on) return;
      interim = '';
      for (let i = event.resultIndex; i < event.results.length; i++) {
        const text = event.results[i][0].transcript;
        if (event.results[i].isFinal) kept += `${text.trim()} `;
        else interim += text;
      }
      say('Listening');
      write(`${kept}${interim}`.trim());
      waitForWords();
    };
    recognition.onerror = (event) => {
      if (!on || event.error === 'no-speech' || event.error === 'aborted') return;
      stop();
      say(event.error === 'not-allowed' || event.error === 'service-not-allowed'
        ? 'The microphone or speech recognition is not allowed. Turn both on in the settings of this device.'
        : `Speech recognition failed (${event.error}). The keyboard's dictation key still works.`);
    };
    // It ends by itself after a pause, also without a last result.
    recognition.onend = () => {
      recognition = null;
      if (interim) kept += `${interim.trim()} `;
      interim = '';
      setTimeout(listen, 300);
    };
    recognition.start();
  }

  function stop() {
    if (!on) return;
    on = false;
    clearTimeout(hint);
    clearTimeout(end);
    recognition?.abort();
    say('');
    ended();
  }

  return {
    supported: Boolean(Recognition),
    get on() { return on; },
    start() {
      on = true;
      kept = '';
      interim = '';
      say('Listening');
      waitForWords();
      listen();
    },
    stop,
  };
}
