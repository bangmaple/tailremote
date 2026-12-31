import { settings as effects, FILTERS, BACKGROUNDS } from './camera-effects.js';
import { readClipboardPayload } from './clipboard-data.js';
import { t } from './i18n.js';

const $ = (id) => document.getElementById(id);

// Icons from Lucide (https://lucide.dev), licence in lucide-license.txt.
const ICONS = {
  x: 'M18 6 6 18 M6 6l12 12',
  monitor: 'M4 3h16a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2h-16a2 2 0 0 1-2-2v-10a2 2 0 0 1 2-2z M8 21L16 21 M12 17L12 21',
  keyboard: 'M10 8h.01 M12 12h.01 M14 8h.01 M16 12h.01 M18 8h.01 M6 8h.01 M7 16h10 M8 12h.01 M4 4h16a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2h-16a2 2 0 0 1-2-2v-12a2 2 0 0 1 2-2z',
  mouse: 'M12 2h0a7 7 0 0 1 7 7v6a7 7 0 0 1-7 7h-0a7 7 0 0 1-7-7v-6a7 7 0 0 1 7-7z M12 6v4',
  pointer: 'M22 14a8 8 0 0 1-8 8 M18 11v-1a2 2 0 0 0-2-2 2 2 0 0 0-2 2 M14 10V9a2 2 0 0 0-2-2 2 2 0 0 0-2 2v1 M10 9.5V4a2 2 0 0 0-2-2 2 2 0 0 0-2 2v10 M18 11a2 2 0 1 1 4 0v3a8 8 0 0 1-8 8h-2c-2.8 0-4.5-.86-5.99-2.34l-3.6-3.6a2 2 0 0 1 2.83-2.82L7 15',
  'sliders-horizontal': 'M10 5H3 M12 19H3 M14 3v4 M16 17v4 M21 12h-9 M21 19h-5 M21 5h-7 M8 10v4 M8 12H3',
  'ellipsis-vertical': 'M11 12a1 1 0 1 0 2 0a1 1 0 1 0-2 0 M11 5a1 1 0 1 0 2 0a1 1 0 1 0-2 0 M11 19a1 1 0 1 0 2 0a1 1 0 1 0-2 0',
  'chevron-down': 'M6 9l6 6 6-6',
  'chevron-up': 'M18 15l-6-6-6 6',
  'volume-2': 'M11 4.702a.705.705 0 0 0-1.203-.498L6.413 7.587A1.4 1.4 0 0 1 5.416 8H3a1 1 0 0 0-1 1v6a1 1 0 0 0 1 1h2.416a1.4 1.4 0 0 1 .997.413l3.383 3.384A.705.705 0 0 0 11 19.298z M16 9a5 5 0 0 1 0 6 M19.364 18.364a9 9 0 0 0 0-12.728',
  camera: 'M13.997 4a2 2 0 0 1 1.76 1.05l.486.9A2 2 0 0 0 18.003 7H20a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V9a2 2 0 0 1 2-2h1.997a2 2 0 0 0 1.759-1.048l.489-.904A2 2 0 0 1 10.004 4z M9 13a3 3 0 1 0 6 0a3 3 0 1 0-6 0',
  mic: 'M12 19v3 M19 10v2a7 7 0 0 1-14 0v-2 M12 2h0a3 3 0 0 1 3 3v7a3 3 0 0 1-3 3h-0a3 3 0 0 1-3-3v-7a3 3 0 0 1 3-3z',
  upload: 'M12 3v12 M17 8l-5-5-5 5 M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4',
  'clipboard-paste': 'M9 2h6a1 1 0 0 1 1 1v2a1 1 0 0 1-1 1h-6a1 1 0 0 1-1-1v-2a1 1 0 0 1 1-1z M16 4h2a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2h2 M12 10v7 M9 14l3 3 3-3',
  'clipboard-type': 'M9 2h6a1 1 0 0 1 1 1v2a1 1 0 0 1-1 1h-6a1 1 0 0 1-1-1v-2a1 1 0 0 1 1-1z M16 4h2a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2h2 M9 12v-1h6v1 M11 17h2 M12 11v6',
  command: 'M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3',
  lock: 'M5 11h14a2 2 0 0 1 2 2v7a2 2 0 0 1-2 2h-14a2 2 0 0 1-2-2v-7a2 2 0 0 1 2-2z M7 11V7a5 5 0 0 1 10 0v4',
  'zoom-out': 'M3 11a8 8 0 1 0 16 0a8 8 0 1 0-16 0 M21 21L16.65 16.65 M8 11L14 11',
  'refresh-cw': 'M3 12a9 9 0 0 1 9-9 9.75 9.75 0 0 1 6.74 2.74L21 8 M21 3v5h-5 M21 12a9 9 0 0 1-9 9 9.75 9.75 0 0 1-6.74-2.74L3 16 M8 16H3v5',
  maximize: 'M8 3H5a2 2 0 0 0-2 2v3 M21 8V5a2 2 0 0 0-2-2h-3 M3 16v3a2 2 0 0 0 2 2h3 M16 21h3a2 2 0 0 0 2-2v-3',
  bot: 'M12 8V4H8 M6 8h12a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2h-12a2 2 0 0 1-2-2v-8a2 2 0 0 1 2-2z M2 14h2 M20 14h2 M15 13v2 M9 13v2',
  check: 'M20 6 9 17l-5-5',
  'shield-check': 'M20 13c0 5-3.5 7.5-7.66 8.95a1 1 0 0 1-.67-.01C7.5 20.5 4 18 4 13V6a1 1 0 0 1 1-1c2 0 4.5-1.2 6.24-2.72a1.17 1.17 0 0 1 1.52 0C14.51 3.81 17 5 19 5a1 1 0 0 1 1 1z M9 12l2 2 4-4',
  pause: 'M15 3h3a1 1 0 0 1 1 1v16a1 1 0 0 1-1 1h-3a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z M6 3h3a1 1 0 0 1 1 1v16a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z',
  play: 'M5 5a2 2 0 0 1 3.008-1.728l11.997 6.998a2 2 0 0 1 .003 3.458l-12 7A2 2 0 0 1 5 19z',
  square: 'M5 3h14a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2z',
};

export function icon(name) {
  const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  const path = document.createElementNS('http://www.w3.org/2000/svg', 'path');
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('aria-hidden', 'true');
  path.setAttribute('d', ICONS[name]);
  svg.append(path);
  return svg;
}

function button(label, onclick) {
  const b = document.createElement('button');
  b.type = 'button';
  b.setAttribute('aria-label', label);
  b.onclick = onclick;
  return b;
}

/** Splits text on whole characters, because one message to the host carries a limited size. */
export function textChunks(text, size = 200) {
  const characters = [...text.replace(/\r\n?/g, '\n')];
  const chunks = [];
  for (let i = 0; i < characters.length; i += size) chunks.push(characters.slice(i, i + size).join(''));
  return chunks;
}

/** The phone apps close the viewer themselves; a browser tab only ends the session. */
function tellApp(message) {
  const ios = window.webkit?.messageHandlers?.app;
  if (ios) ios.postMessage(message);
  else if (message === 'disconnect' && window.TailRemoteApp?.disconnect) window.TailRemoteApp.disconnect();
  else return false;
  return true;
}

export function installBottomBar({
  input,
  zoom,
  getHost,
  getPrefs,
  setVolume,
  canSetVolume,
  getMicGain,
  setMicGain,
  getCurrent,
  closePanel,
  sendFiles,
  showToast,
  disconnect,
  restoreStageFocus,
}) {
  const bar = document.createElement('nav');
  bar.id = 'bottomBar';
  const sheet = document.createElement('dialog');
  sheet.id = 'barSheet';
  sheet.tabIndex = -1;
  const files = document.createElement('input');
  files.type = 'file';
  files.multiple = true;
  files.hidden = true;
  files.onchange = () => {
    if (files.files.length) sendFiles([...files.files]);
    files.value = '';
  };
  let opened = '';

  function closeSheet() {
    if (!sheet.open) return;
    bar.querySelector(`[data-bar=${opened === 'mode' ? 'mouse' : opened}]`)?.setAttribute('aria-expanded', 'false');
    opened = '';
    sheet.close();
    restoreStageFocus?.(sheet);
  }

  function openSheet(name, title, fill) {
    const again = opened === name;
    closePanel();
    closeSheet();
    if (again) return;
    input.flushPendingTap?.();
    sheet.replaceChildren();
    sheet.setAttribute('aria-label', title);
    fill();
    opened = name;
    bar.querySelector(`[data-bar=${name === 'mode' ? 'mouse' : name}]`).setAttribute('aria-expanded', 'true');
    sheet.show();
    // Otherwise the first entry gets a focus ring as if it were selected.
    sheet.focus();
  }

  function row(name, label, action, pressed) {
    const b = button(label, () => {
      closeSheet();
      action();
    });
    b.className = 'barRow';
    const text = document.createElement('span');
    text.textContent = label;
    b.append(icon(name), text);
    if (pressed === true) b.append(icon('check'));
    if (pressed !== undefined) b.setAttribute('aria-pressed', String(pressed));
    sheet.append(b);
  }

  function chord(modifiers, code) {
    input.clearLatched();
    for (const modifier of modifiers) input.toggleModifier(modifier);
    input.keyTap(code);
  }

  /** Text, a picture or files. A phone only allows this read as the first thing in the tap. */
  async function pasteClipboard() {
    const payload = await readClipboardPayload(navigator.clipboard);
    if (!payload || payload.kind === 'empty') return showToast(t('bar.nothingToPaste'), 3000);
    input.keyCombo(getHost()?.platform === 'macos' ? 'MetaLeft' : 'ControlLeft', 'KeyV', payload);
  }

  async function typeClipboard() {
    let text = '';
    try {
      text = await navigator.clipboard.readText();
    } catch {}
    if (!text) return showToast(t('bar.clipboardEmpty'), 3000);
    // A Linux host can only type what its keyboard layout has, and drops the other letters.
    if (getHost()?.platform === 'linux' && /[^\x00-\x7f]/.test(text)) return input.keyCombo('ControlLeft', 'KeyV');
    for (const chunk of textChunks(text)) getCurrent()?.sendInput({ type: 'text', text: chunk });
  }

  function resetView() {
    const { viewport } = zoom;
    if (!viewport) return;
    zoom.zoomAt(1, { x: viewport.left + viewport.width / 2, y: viewport.top + viewport.height / 2 });
    zoom.settle?.();
  }

  function slider(label, max, value, onInput) {
    const wrap = document.createElement('label');
    wrap.className = 'barSlider';
    const text = document.createElement('span');
    text.textContent = label;
    const range = document.createElement('input');
    range.type = 'range';
    range.min = 0;
    range.max = max;
    range.step = 0.05;
    range.value = value;
    range.oninput = () => onInput(Number(range.value));
    wrap.append(text, range);
    sheet.append(wrap);
  }

  function choices(label, values, current, choose) {
    const title = document.createElement('p');
    title.className = 'barLabel';
    title.textContent = label;
    const group = document.createElement('div');
    group.className = 'segmented';
    for (const [value, key] of values) {
      const b = button(t(key), () => {
        for (const other of group.children) other.setAttribute('aria-pressed', String(other === b));
        choose(value);
      });
      b.textContent = t(key);
      b.setAttribute('aria-pressed', String(value === current));
      group.append(b);
    }
    sheet.append(title, group);
  }

  const picture = document.createElement('input');
  picture.type = 'file';
  picture.accept = 'image/*';
  picture.hidden = true;
  picture.onchange = async () => {
    const [file] = picture.files;
    picture.value = '';
    if (file) effects.image = await createImageBitmap(file);
  };
  document.body.append(picture);

  function fillLevels() {
    if (canSetVolume && $('sound').getAttribute('aria-pressed') === 'true') {
      slider(t('bar.volume'), 1, $('screen').volume, setVolume);
    }
    if ($('microphoneButton').getAttribute('aria-pressed') === 'true') {
      slider(t('bar.micLevel'), 2, getMicGain(), setMicGain);
    }
    if ($('cameraButton').getAttribute('aria-pressed') === 'true') {
      choices(t('bar.filter'), FILTERS.map((name) => [name, 'bar.filter.' + name]), effects.filter, (name) => { effects.filter = name; });
      choices(t('bar.background'), BACKGROUNDS.map((name) => [name, 'bar.background.' + name]), effects.background, (name) => {
        effects.background = name;
        if (name === 'image') picture.click();
      });
    }
  }

  const monitor = (body) => fetch('/api/monitor', {
    method: body ? 'POST' : 'GET', headers: { 'X-TailRemote': '1' }, body: body && JSON.stringify(body),
  }).catch(() => null);

  /** The host puts the screen back after 15 s unless this button is tapped. */
  function askToKeep() {
    const keep = button(t('bar.keepScreen'), async () => {
      clearTimeout(timer);
      keep.remove();
      await monitor({ keep: true });
    });
    keep.className = 'barKeep';
    keep.textContent = t('bar.keepScreen');
    const timer = setTimeout(() => keep.remove(), 14000);
    document.body.append(keep);
  }

  async function changeScreen(body) {
    closeSheet();
    const response = await monitor(body);
    if (response?.ok) askToKeep();
    else showToast(t('bar.screenFailed'), 4000);
  }

  function fillScreen(state) {
    const modes = document.createElement('select');
    modes.setAttribute('aria-label', t('bar.screen'));
    for (const mode of state.modes) {
      const [size, rate] = mode.split('@');
      modes.add(new Option(`${size} · ${Math.round(rate * 100) / 100} Hz`, mode, false, mode === state.mode));
    }
    modes.onchange = () => changeScreen({ mode: modes.value });
    sheet.replaceChildren(modes);
    const turns = [['normal', '0°'], ['90', '90°'], ['180', '180°'], ['270', '270°']];
    const group = document.createElement('div');
    group.className = 'segmented';
    for (const [value, label] of turns) {
      const b = button(label, () => changeScreen({ transform: value }));
      b.textContent = label;
      b.setAttribute('aria-pressed', String(value === state.transform));
      group.append(b);
    }
    sheet.append(group);
  }

  async function addScreenRow() {
    const response = await monitor();
    if (!response?.ok) return;
    const state = await response.json();
    if (opened !== 'more' || sheet.querySelector('[data-row=screen]')) return;
    // Not row(): the sheet stays open and shows the choices.
    const b = button(t('bar.screen'), () => fillScreen(state));
    b.className = 'barRow';
    b.dataset.row = 'screen';
    const text = document.createElement('span');
    text.textContent = t('bar.screen');
    b.append(icon('monitor'), text);
    sheet.append(b);
  }

  function fillMore() {
    const platform = getHost()?.platform;
    for (const [id, key, name] of [['sound', 'toolbar.sound', 'volume-2'], ['cameraButton', 'toolbar.camera', 'camera'], ['microphoneButton', 'toolbar.microphone', 'mic']]) {
      const source = $(id);
      if (!source.hidden) row(name, t(key), () => source.click(), source.getAttribute('aria-pressed') === 'true');
    }
    fillLevels();
    row('upload', t('bar.sendFiles'), () => files.click());
    row('clipboard-paste', t('transfer.paste'), pasteClipboard);
    row('clipboard-type', t('bar.typeClipboard'), typeClipboard);
    if (platform === 'windows') row('command', 'Ctrl + Alt + Del', () => input.sendSas());
    if (platform === 'linux') row('command', 'Ctrl + Alt + Del', () => chord(['ControlLeft', 'AltLeft'], 'Delete'));
    // Windows ignores a simulated Win + L.
    if (platform === 'linux') row('lock', t('bar.lock'), () => chord(['MetaLeft'], 'KeyL'));
    if (platform === 'macos') row('lock', t('bar.lock'), () => chord(['ControlLeft', 'MetaLeft'], 'KeyQ'));
    row('zoom-out', t('bar.resetView'), resetView);
    row('refresh-cw', t('bar.refresh'), () => getCurrent()?.sendRaw?.('request-keyframe'));
    if (!$('full').hidden) row('maximize', $('full').textContent.trim(), () => $('full').click());
    // A full page: the host forbids framing /settings/.
    if (getHost()?.aiControl !== undefined) row('shield-check', t('bar.aiControl'), () => location.assign('/settings/?from=viewer'));
    if (platform === 'linux') {
      addScreenRow();
      addAgentsRow();
    }
  }

  /** A layer over the picture, so the session stays connected behind it. Closing only hides it, with its open conversations. */
  function openAgents() {
    // The iPhone app has its own screen for them.
    if (window.tailremoteNative?.agents && tellApp('agents')) return;
    // Host audio would be heard by the layer's voice mode and sent to the agent as speech.
    const video = $('screen');
    const wasMuted = video.muted;
    const hush = () => { if (!video.muted) video.muted = true; };
    video.addEventListener('volumechange', hush);
    hush();
    let layer = $('agentsLayer');
    if (layer) {
      layer.hidden = false;
      layer.contentWindow.postMessage('agents-open', location.origin);
    } else {
      layer = document.createElement('iframe');
      layer.id = 'agentsLayer';
      layer.src = '/agents/';
      layer.allow = 'microphone';
      layer.title = t('bar.agents');
      document.body.append(layer);
    }
    const onMessage = (event) => {
      if (event.source !== layer.contentWindow || event.origin !== location.origin || event.data !== 'agents-close') return;
      window.removeEventListener('message', onMessage);
      layer.hidden = true;
      video.removeEventListener('volumechange', hush);
      video.muted = wasMuted;
    };
    window.addEventListener('message', onMessage);
    layer.focus();
  }

  /** Only hosts that allow it, and only from the tailnet, answer with 200. */
  async function addAgentsRow() {
    const response = await fetch('/api/agents', { headers: { 'X-TailRemote': '1' } }).catch(() => null);
    // Switched off, the row still shows: the layer says how to turn it on.
    const off = response?.status === 403 && /Turned off/.test(await response.clone().text());
    if ((response?.ok || off) && opened === 'more' && !sheet.querySelector('[data-row=agents]')) {
      row('bot', t('bar.agents'), openAgents);
      sheet.lastElementChild.dataset.row = 'agents';
    }
  }

  function fillMode() {
    const direct = getPrefs()?.touch === 'direct';
    const modes = document.createElement('div');
    modes.className = 'segmented';
    for (const [isDirect, key] of [[false, 'bar.mouseMode'], [true, 'bar.touchMode']]) {
      const b = button(t(key), () => {
        if ((getPrefs()?.touch === 'direct') !== isDirect) $('mouseButton').click();
        refresh();
        sheet.replaceChildren();
        fillMode();
      });
      b.textContent = t(key);
      b.setAttribute('aria-pressed', String(direct === isDirect));
      modes.append(b);
    }
    const list = document.createElement('dl');
    for (const [gesture, result] of [
      ['bar.tap', 'bar.leftClick'],
      ['bar.twoTap', 'bar.rightClick'],
      ['bar.holdDrag', 'bar.drag'],
      ['bar.oneDrag', direct ? 'bar.moveView' : 'bar.movePointer'],
      ['bar.twoDrag', 'bar.scroll'],
      ['bar.pinch', 'bar.zoom'],
      ['bar.threeDrag', 'bar.moveView'],
    ]) {
      const dt = document.createElement('dt');
      const dd = document.createElement('dd');
      dt.textContent = t(gesture);
      dd.textContent = t(result);
      list.append(dt, dd);
    }
    sheet.append(modes, list);
  }

  const openPanelOf = (id) => () => {
    closeSheet();
    $(id).click();
  };
  const buttons = [
    ['close', 'x', 'bar.disconnect', () => {
      closePanel();
      closeSheet();
      if (!tellApp('disconnect')) disconnect();
    }],
    ['display', 'monitor', 'toolbar.display', openPanelOf('displayButton')],
    ['keyboard', 'keyboard', 'toolbar.keys', openPanelOf('dockKeyboard')],
    ['mouse', 'mouse', 'bar.mode', () => getPrefs() && openSheet('mode', t('bar.mode'), fillMode)],
    ['stream', 'sliders-horizontal', 'toolbar.stream', openPanelOf('qualityButton')],
    ['more', 'ellipsis-vertical', 'bar.more', () => getPrefs() && openSheet('more', t('bar.more'), fillMore)],
    ['down', 'chevron-down', 'bar.hide', () => show(false)],
  ].map(([name, shape, key, action]) => {
    const b = button(t(key), action);
    b.dataset.bar = name;
    b.append(icon(shape));
    bar.append(b);
    return [b, key];
  });
  const reveal = button(t('toolbar.showControls'), () => show(true));
  reveal.id = 'barReveal';
  reveal.append(icon('chevron-up'));

  function show(on) {
    closePanel();
    closeSheet();
    bar.hidden = !on;
    reveal.hidden = on;
    document.body.classList.toggle('bar-open', on);
  }

  function refresh() {
    for (const [b, key] of buttons) b.setAttribute('aria-label', t(key));
    reveal.setAttribute('aria-label', t('toolbar.showControls'));
    bar.setAttribute('aria-label', t('toolbar.aria'));
    const mode = bar.querySelector('[data-bar=mouse]');
    mode.replaceChildren(icon(getPrefs()?.touch === 'direct' ? 'pointer' : 'mouse'));
  }

  document.addEventListener('pointerdown', (e) => {
    if (sheet.open && !sheet.contains(e.target) && !bar.contains(e.target)) closeSheet();
  });
  $('viewer').append(sheet, bar, reveal, files);
  // On a very low screen the bar would push the mouse buttons into the middle of the picture.
  show(window.innerHeight >= 300);
  refresh();
  tellApp('bar');
  return { refresh };
}
