// Hands-free talk with an agent: what is heard is sent as a chat message, new replies are read aloud.
// It only ever uses the message route, which refuses while Claude asks a question, so speech cannot approve one.

/** Agent texts of a page that follow the newest one already known. */
export function newReplies(messages, seen) {
  return messages.filter((m) => m.role !== 'user' && m.text && m.time > seen).map((m) => m.text);
}

export function createVoice({ language, say, send, poll }) {
  // This page can be a layer in the viewer. The phone apps give speech and the microphone to the top page only.
  const home = window.parent ?? window;
  const Recognition = home.SpeechRecognition || home.webkitSpeechRecognition;
  let on = false;
  let recognition = null;
  let pending = '';
  let sendTimer = 0;
  let pollTimer = 0;
  // Utterances not finished yet; speechSynthesis.pending leaves out the one being read.
  let speaking = 0;
  let seen = '';
  let warned = false;
  let round = 0;

  function listen() {
    if (!on || speaking || recognition) return;
    recognition = new Recognition();
    recognition.lang = language();
    recognition.continuous = true;
    recognition.interimResults = true;
    recognition.onresult = (event) => {
      clearTimeout(sendTimer);
      let interim = '';
      for (let i = event.resultIndex; i < event.results.length; i++) {
        const text = event.results[i][0].transcript;
        if (event.results[i].isFinal) pending += `${text.trim()} `;
        else interim += text;
      }
      say(`${pending}${interim}`, Boolean(pending));
      // 2 s of silence sends it; more speech or a tap on the text starts over.
      if (pending && !interim) sendTimer = setTimeout(flush, 2000);
    };
    recognition.onerror = (event) => {
      if (event.error === 'no-speech' || event.error === 'aborted') return;
      stop();
      say(`Speech recognition failed (${event.error}). The keyboard's dictation key still works.`);
    };
    recognition.onend = () => {
      recognition = null;
      setTimeout(listen, 300);
    };
    recognition.start();
  }

  async function flush() {
    const text = pending.trim();
    pending = '';
    if (!text) return;
    try {
      await send(text);
      say(`Sent: ${text}`);
    } catch (error) {
      say(error.message);
      read(error.message);
    }
  }

  function read(text) {
    if (!home.speechSynthesis) return;
    speaking++;
    const mine = round;
    recognition?.abort();
    const utterance = new home.SpeechSynthesisUtterance(text.replace(/```[\s\S]*?```/g, ' … ').slice(0, 1500));
    utterance.lang = language();
    utterance.onend = utterance.onerror = () => {
      if (mine !== round) return;
      speaking--;
      listen();
    };
    home.speechSynthesis.speak(utterance);
  }

  async function watch(mine) {
    try {
      const { messages, waits } = await poll();
      if (mine !== round) return;
      for (const text of newReplies(messages, seen)) read(text);
      seen = messages.reduce((latest, m) => (m.time > latest ? m.time : latest), seen);
      if (waits && !warned) read('Claude is asking a question. Open the terminal and tap your answer.');
      warned = waits;
    } catch (error) {
      if (mine === round) say(error.message);
    }
    if (mine === round) pollTimer = setTimeout(() => watch(mine), 3000);
  }

  function stop() {
    on = false;
    round++;
    pending = '';
    speaking = 0;
    clearTimeout(sendTimer);
    clearTimeout(pollTimer);
    recognition?.abort();
    home.speechSynthesis?.cancel();
  }

  return {
    supported: Boolean(Recognition),
    get on() { return on; },
    async start() {
      on = true;
      warned = false;
      const mine = ++round;
      // Only what arrives from now on is read.
      home.speechSynthesis?.speak(new home.SpeechSynthesisUtterance(''));
      listen();
      const { messages } = await poll().catch(() => ({ messages: [] }));
      seen = messages.reduce((latest, m) => (m.time > latest ? m.time : latest), '');
      if (mine === round) watch(mine);
    },
    cancel() {
      clearTimeout(sendTimer);
      pending = '';
      say('Cancelled.');
    },
    stop,
  };
}
