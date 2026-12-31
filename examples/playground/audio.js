const rate = 24000;

export function wavBlob(pcm) {
  if (!(pcm instanceof Int16Array)) throw new TypeError('Expected mono PCM16');
  const view = new DataView(new ArrayBuffer(44 + pcm.byteLength));
  const fourCC = (at, tag) => {
    for (let i = 0; i < tag.length; ++i) view.setUint8(at + i, tag.charCodeAt(i));
  };
  fourCC(0, 'RIFF');
  view.setUint32(4, 36 + pcm.byteLength, true);
  fourCC(8, 'WAVEfmt ');
  view.setUint32(16, 16, true);
  view.setUint16(20, 1, true);
  view.setUint16(22, 1, true);
  view.setUint32(24, rate, true);
  view.setUint32(28, rate * 2, true);
  view.setUint16(32, 2, true);
  view.setUint16(34, 16, true);
  fourCC(36, 'data');
  view.setUint32(40, pcm.byteLength, true);
  for (let i = 0; i < pcm.length; ++i) view.setInt16(44 + 2 * i, pcm[i], true);
  return new Blob([view.buffer], {type: 'audio/wav'});
}

export class SpeechPlayer {
  #notify;
  #context;
  #gain;
  #volume = 1;
  #playing = false;
  #streaming = false;
  #revision = 0;
  #chunks = [];
  #length = 0;
  #cursor = 0;
  #queue = [];

  constructor(onChange = () => {}) {
    this.#notify = onChange;
  }

  get playing() { return this.#playing; }
  get streaming() { return this.#streaming; }
  get duration() { return this.#length / rate; }
  get position() { return this.#positionInSamples() / rate; }
  get volume() { return this.#volume; }

  set volume(value) {
    if (!Number.isFinite(Number(value))) return;
    this.#volume = Math.max(0, Math.min(1, Number(value)));
    if (this.#gain) {
      this.#gain.gain.setTargetAtTime(this.#volume, this.#context.currentTime, 0.008);
    }
  }

  #positionInSamples() {
    if (!this.#queue.length) return this.#cursor;
    // Elapsed wall time includes gaps if the network stalls. Count only audio.
    const now = this.#context.currentTime;
    for (const item of this.#queue) {
      if (now < item.end) {
        const elapsed = Math.max(0, Math.floor((now - item.start) * rate));
        return Math.min(item.limit, item.offset + elapsed);
      }
    }
    return this.#queue[this.#queue.length - 1].limit;
  }

  #schedule(pcm, offset) {
    const ctx = this.#context;
    const buffer = ctx.createBuffer(1, pcm.length, rate);
    const channel = buffer.getChannelData(0);
    for (let i = 0; i < pcm.length; ++i) channel[i] = pcm[i] / 32768;
    const node = ctx.createBufferSource();
    node.buffer = buffer;
    node.connect(this.#gain);
    // Schedule against the audio clock, not packet arrivals or onended callbacks.
    const tail = this.#queue[this.#queue.length - 1];
    const now = ctx.currentTime;
    const start = tail && tail.end > now ? tail.end : now + 0.035;
    const item = {node, start, end: start + buffer.duration, offset, limit: offset + pcm.length};
    node.onended = () => {
      node.disconnect();
      const index = this.#queue.indexOf(item);
      if (index < 0) return;
      this.#queue.splice(index, 1);
      this.#cursor = Math.max(this.#cursor, item.limit);
      if (!this.#queue.length && !this.#streaming) {
        this.#playing = false;
        this.#notify();
      }
    };
    node.start(start);
    this.#queue.push(item);
  }

  #halt(cursor) {
    ++this.#revision;
    this.#playing = false;
    for (const {node} of this.#queue) {
      node.onended = null;
      node.stop();
      node.disconnect();
    }
    this.#queue.length = 0;
    this.#cursor = cursor;
  }

  #reset(pcm) {
    this.#halt(0);
    this.#streaming = false;
    this.#length = pcm?.length ?? 0;
    this.#chunks = this.#length ? [pcm] : [];
  }

  // Call from a user gesture before waiting for the synthesis request.
  async begin() {
    this.#reset();
    this.#streaming = true;
    await this.play();
  }

  append(pcm) {
    if (!this.#streaming || !pcm.length) return;
    if (!(pcm instanceof Int16Array)) throw new TypeError('Expected mono PCM16');
    const chunk = pcm.slice();
    const offset = this.#length;
    this.#chunks.push(chunk);
    this.#length += chunk.length;
    if (this.#playing) this.#schedule(chunk, offset);
    this.#notify();
  }

  finish() {
    if (!this.#streaming) return this.#chunks[0] ?? new Int16Array();
    const pcm = new Int16Array(this.#length);
    let offset = 0;
    for (const chunk of this.#chunks) {
      pcm.set(chunk, offset);
      offset += chunk.length;
    }
    this.#chunks = pcm.length ? [pcm] : [];
    this.#streaming = false;
    if (!this.#queue.length) this.#playing = false;
    this.#notify();
    return pcm;
  }

  load(pcm) {
    if (!(pcm instanceof Int16Array)) throw new TypeError('Expected mono PCM16');
    this.#reset(pcm);
    this.#notify();
  }

  async play() {
    if (this.#playing || (!this.#streaming && !this.#length)) return;
    const revision = ++this.#revision;
    try {
      if (!this.#context || this.#context.state === 'closed') {
        const Context = window.AudioContext || window.webkitAudioContext;
        try { this.#context = new Context({sampleRate: rate}); }
        catch { this.#context = new Context(); }
        this.#gain = this.#context.createGain();
        this.#gain.gain.value = this.#volume;
        this.#gain.connect(this.#context.destination);
      }
      if (this.#context.state !== 'running') await this.#context.resume();
      if (revision !== this.#revision) return;
      if (!this.#streaming && this.#cursor === this.#length) this.#cursor = 0;
      this.#playing = true;
      this.#scheduleFromCursor();
    } catch (error) {
      if (revision !== this.#revision) return;
      this.stop();
      throw error;
    }
    this.#notify();
  }

  #scheduleFromCursor() {
    let start = 0;
    for (const chunk of this.#chunks) {
      const skip = Math.max(0, this.#cursor - start);
      if (skip < chunk.length) this.#schedule(chunk.subarray(skip), start + skip);
      start += chunk.length;
    }
  }

  pause() {
    this.#halt(this.#positionInSamples());
    this.#notify();
  }

  seek(seconds) {
    if (!Number.isFinite(seconds)) return;
    const playing = this.#playing;
    this.#halt(Math.max(0, Math.min(this.#length, Math.round(seconds * rate))));
    if (playing && (this.#streaming || this.#cursor < this.#length)) {
      this.#playing = true;
      this.#scheduleFromCursor();
    }
    this.#notify();
  }

  stop() {
    if (this.#streaming) this.#reset();
    else this.#halt(0);
    this.#notify();
  }

  clear() {
    this.#reset();
    this.#notify();
  }
}
