// Sends this device's camera and microphone to a Linux host, which offers them as virtual devices.
import { readStorage, writeStorage } from './api.js';
import { $ } from './overlay.js';
import { createPainter } from './camera-effects.js';

const partSize = 16000;
const width = 1280;
const height = 720;

// [0x22, seq u16, part, parts, width u16, height u16, bytes]
export function cameraParts(seq, picture) {
  const count = Math.ceil(picture.length / partSize);
  if (count > 64) return [];
  return Array.from({ length: count }, (_, part) => {
    const bytes = picture.subarray(part * partSize, (part + 1) * partSize);
    const message = new Uint8Array(9 + bytes.length);
    const view = new DataView(message.buffer);
    message.set([0x22, 0, 0, part, count]);
    view.setUint16(1, seq & 0xffff, true);
    view.setUint16(5, width, true);
    view.setUint16(7, height, true);
    message.set(bytes, 9);
    return message;
  });
}

// Worklets only load from a URL. 960 samples are one 20 ms Opus frame.
const recorder = `registerProcessor('recorder', class extends AudioWorkletProcessor {
  constructor() { super(); this.pcm = new Float32Array(960); this.filled = 0; }
  process([[input]]) {
    for (const sample of input || []) {
      this.pcm[this.filled++] = sample;
      if (this.filled === 960) { this.port.postMessage(this.pcm); this.filled = 0; }
    }
    return true;
  }
});`;

export function installDevices({ getHost, getCurrent, setLabel, showToast, t }) {
  const running = { camera: null, microphone: null };
  let micGain = Number(readStorage('localStorage', 'tailremote.micGain') ?? 1);
  let micLevel = null;

  function setMicGain(value) {
    micGain = value;
    if (micLevel) micLevel.value = value;
    writeStorage('localStorage', 'tailremote.micGain', String(value));
  }

  function channelFor(label, options) {
    const session = getCurrent();
    if (session?.pc.connectionState !== 'connected') return null;
    session.deviceChannels ??= {};
    return (session.deviceChannels[label] ??= session.pc.createDataChannel(label, options));
  }

  async function startCamera(stream, stops) {
    const video = document.createElement('video');
    video.muted = true;
    video.playsInline = true;
    video.srcObject = stream;
    await video.play();
    const canvas = document.createElement('canvas');
    canvas.width = width;
    canvas.height = height;
    const context = canvas.getContext('2d', { alpha: false });
    const paint = createPainter((error) => showToast(`${t('toolbar.camera')}: ${error.message || error.name}`, 5000));
    let seq = 0;
    let frames = 0;
    let used = null;
    const encoder = new VideoEncoder({
      output(chunk) {
        const channel = channelFor('camera');
        if (channel?.readyState !== 'open' || channel !== used) return;
        const picture = new Uint8Array(chunk.byteLength);
        chunk.copyTo(picture);
        seq += 1;
        for (const part of cameraParts(seq, picture)) channel.send(part);
      },
      error: (error) => fail('camera', error),
    });
    stops.push(() => { if (encoder.state !== 'closed') encoder.close(); });
    encoder.configure({
      codec: 'avc1.42E01F', width, height, bitrate: 1500000, framerate: 30,
      latencyMode: 'realtime', avc: { format: 'annexb' },
    });
    const timer = setInterval(() => {
      const channel = channelFor('camera');
      // Skipped before encoding, because every picture builds on the one before it.
      if (channel?.readyState !== 'open' || channel.bufferedAmount > 40000 || encoder.encodeQueueSize > 1 || !video.videoWidth) return;
      // The host needs one landscape size, also when a phone is held upright.
      const scale = Math.min(width / video.videoWidth, height / video.videoHeight);
      const w = video.videoWidth * scale;
      const h = video.videoHeight * scale;
      context.fillRect(0, 0, width, height);
      paint(context, video, (width - w) / 2, (height - h) / 2, w, h);
      const frame = new VideoFrame(canvas, { timestamp: Math.round(performance.now() * 1000) });
      encoder.encode(frame, { keyFrame: channel !== used || frames % 60 === 0 });
      frame.close();
      used = channel;
      frames += 1;
    }, 1000 / 30);
    stops.push(() => {
      clearInterval(timer);
      video.srcObject = null;
      const channel = getCurrent()?.deviceChannels?.camera;
      if (channel?.readyState === 'open') channel.send(new Uint8Array([0x22, 0, 0, 0, 0]));
    });
  }

  async function startMicrophone(stream, stops, audio) {
    const url = URL.createObjectURL(new Blob([recorder], { type: 'text/javascript' }));
    try {
      await audio.audioWorklet.addModule(url);
    } finally {
      URL.revokeObjectURL(url);
    }
    const encoder = new AudioEncoder({
      output(chunk) {
        const channel = channelFor('media', { ordered: false, maxRetransmits: 0 });
        if (channel?.readyState !== 'open') return;
        const message = new Uint8Array(1 + chunk.byteLength);
        message[0] = 0x20;
        chunk.copyTo(message.subarray(1));
        channel.send(message);
      },
      error: (error) => fail('microphone', error),
    });
    stops.push(() => { if (encoder.state !== 'closed') encoder.close(); });
    encoder.configure({ codec: 'opus', sampleRate: 48000, numberOfChannels: 1, bitrate: 32000 });
    const node = new AudioWorkletNode(audio, 'recorder', { numberOfOutputs: 0, channelCount: 1, channelCountMode: 'explicit' });
    let samples = 0;
    node.port.onmessage = ({ data }) => {
      if (encoder.state !== 'configured') return;
      const sound = new AudioData({
        format: 'f32-planar', sampleRate: 48000, numberOfFrames: data.length, numberOfChannels: 1,
        timestamp: Math.round(samples / 0.048), data,
      });
      samples += data.length;
      encoder.encode(sound);
      sound.close();
    };
    const gain = audio.createGain();
    gain.gain.value = micGain;
    micLevel = gain.gain;
    stops.push(() => { micLevel = null; });
    audio.createMediaStreamSource(stream).connect(gain).connect(node);
  }

  function refresh() {
    const linux = getHost()?.platform === 'linux';
    const usable = linux && Boolean(navigator.mediaDevices?.getUserMedia);
    $('cameraButton').hidden = !usable || typeof VideoEncoder === 'undefined';
    $('microphoneButton').hidden = !usable || typeof AudioEncoder === 'undefined';
    for (const kind of ['camera', 'microphone']) {
      const button = $(kind + 'Button');
      button.setAttribute('aria-pressed', String(Boolean(running[kind])));
      setLabel(kind + 'Button', t('toolbar.' + kind));
      button.title = t('toolbar.' + kind);
    }
  }

  function stop(kind) {
    const stops = running[kind];
    running[kind] = null;
    // Last started, first stopped.
    for (const undo of stops?.reverse() ?? []) undo();
    refresh();
  }

  function fail(kind, error) {
    if (!running[kind]) return;
    stop(kind);
    showToast(`${t('toolbar.' + kind)}: ${error.message || error.name}`, 5000);
  }

  async function toggle(kind) {
    if (running[kind]) return stop(kind);
    const stops = [];
    running[kind] = stops;
    refresh();
    try {
      let audio;
      if (kind === 'microphone') {
        // Created during the tap, or iOS keeps it suspended.
        audio = new AudioContext({ sampleRate: 48000 });
        stops.push(() => audio.close());
        audio.resume();
      }
      const stream = await navigator.mediaDevices.getUserMedia(kind === 'camera'
        ? { video: { facingMode: 'user', width: { ideal: width }, height: { ideal: height }, frameRate: { ideal: 30 } } }
        : { audio: { echoCancellation: true, noiseSuppression: true, autoGainControl: true } });
      const release = () => stream.getTracks().forEach((track) => track.stop());
      if (running[kind] !== stops) return release();
      stops.push(release);
      stream.getTracks()[0].onended = () => { if (running[kind] === stops) stop(kind); };
      await (kind === 'camera' ? startCamera(stream, stops) : startMicrophone(stream, stops, audio));
      // Switched off while it was still starting.
      if (running[kind] !== stops) for (const undo of stops.reverse()) undo();
    } catch (error) {
      if (running[kind] === stops) fail(kind, error);
    }
  }

  $('cameraButton').onclick = () => toggle('camera');
  $('microphoneButton').onclick = () => toggle('microphone');
  // Out of sight, nothing here may keep listening or filming.
  window.addEventListener('tailremote-minimized', ({ detail }) => {
    if (detail) for (const kind of ['camera', 'microphone']) if (running[kind]) stop(kind);
  });
  return { refresh, setMicGain, getMicGain: () => micGain };
}
