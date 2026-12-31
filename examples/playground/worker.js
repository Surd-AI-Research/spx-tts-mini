import SPX from '../../build/web-objects/engine.js';
import voices from '../../voices.json';
import {prepare} from './prepare.js';

const formats = {
  w8a8: ['.w8a8.bin', 'w8a8_sha256'],
  int8: ['.int8.safetensors', 'int8_sha256'],
  fp32: ['.safetensors', 'sha256']
};
const capacity = 512;
let wasm, ids, stress, weight = 0, selected;
let start, first, total;

let detail;
function assetError(note) {
  detail = note;
  throw Error('unavailable');
}
async function init(engine) {
  wasm = await SPX({
    locateFile: name => name,
    wasmBinary: await engine.arrayBuffer(),
    onPCM(pcm) {
      if (!total) first = performance.now();
      total += pcm.length;
      postMessage({pcm}, [pcm.buffer]);
    }
  });
  if (wasm.ccall('spx_front_init','number',['string'],['/assets'])) throw Error('unavailable');
  ids = wasm._malloc(capacity * 4);
  stress = wasm._malloc(capacity * 4);
}
async function select(voice, mode, weights) {
  if (!Object.hasOwn(voices, voice) || !Object.hasOwn(formats, mode)) throw Error('invalid');
  const [suffix, key] = formats[mode], name = voice + suffix;
  if (selected === name) return;
  const bytes = await weights.arrayBuffer();
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
  const hash = Array.from(digest, n => n.toString(16).padStart(2, '0')).join('');
  if (hash !== voices[voice][key]) assetError(name + ' · SHA-256');

  if (weight) {
    wasm._spx_load(0,0);
    wasm._spx_float_load(0,0,0);
    wasm._free(weight);
  }
  weight = wasm._malloc(bytes.byteLength);
  wasm.HEAPU8.set(new Uint8Array(bytes), weight);
  const status = mode === 'w8a8' ? wasm._spx_load(weight,bytes.byteLength)
    : wasm._spx_float_load(weight,bytes.byteLength,Number(mode === 'int8'));
  if (status) throw Error('unavailable');
  selected = name;
}
// Keep full context inside each phrase. Avoid numeric separators, initials,
// short trailing fragments and splitting the W8A8 engine's own frame stream.
function phrases(text, mode) {
  if (mode === 'w8a8') return [text];
  const result = [];
  let offset = 0;
  const breaks = /(?:[。！？!?；;]+|\.(?=\s+[A-Z])|，|,\s+|\n+)[”’"」』)]*/gu;
  for (const match of text.matchAll(breaks)) {
    const end = match.index + match[0].length;
    const part = text.slice(offset,end).trim();
    const rest = text.slice(end).trim();
    if (/\b(?:Mr|Mrs|Ms|Dr|Prof|St|[A-Z])\.$/i.test(part)) continue;
    const chinese = /[\u3400-\u9fff]/u.test(part);
    const comma = /^[，,]/.test(match[0]);
    if (part.length < (chinese ? (comma ? 12 : 6) : (comma ? 42 : 18))) continue;
    if (rest.length < (chinese ? 6 : 15) || !/[\p{L}\p{N}]/u.test(rest)) break;
    if (!/[\p{L}\p{N}]/u.test(part)) continue;
    result.push(part);
    offset = end;
  }
  result.push(text.slice(offset).trim());
  return result;
}
self.onmessage = async ({data}) => {
  try {
    const {text, voice, mode, tempo, pitch, intonation} = data;
    if (!text.trim() || !/[\p{L}\p{N}]/u.test(text)) throw Error('empty');
    if (text.length > 240) throw Error('too_long');
    if (!wasm) await init(data.engine);
    await select(voice,mode,data.weights);
    start = performance.now();
    first = total = 0;
    for (const part of phrases(text, mode)) {
      const before = total;
      const {phrase, speed} = prepare(part, voice, voices[voice]);
      const count = wasm.ccall('spx_phones','number',['string','number','number','number'],
                               [phrase,ids,stress,capacity]);
      if (count < 1) throw Error(count === -2 ? 'too_long' : 'empty');
      const fixed = mode === 'w8a8';
      const fn = fixed ? wasm._spx_speak : wasm._spx_float_speak;
      const mandarin = /[\u3400-\u9fff\u3040-\u30ff\uac00-\ud7af]/u.test(part) || !/[a-zA-Z]/.test(part);
      const range = !fixed && voice === 'E06' && mandarin ? Math.round(intonation * .95) : intonation;
      const outcome = fn(ids,stress,count,speed,tempo,pitch,range);
      if (outcome || total === before) throw Error(outcome === -2 ? 'too_long' : 'failed');
    }
    postMessage({samples:total, elapsed_ms:performance.now()-start, first_ms:first-start});
  } catch (e) {
    postMessage({detail,error:['invalid','unavailable','empty','too_long'].includes(e.message) ? e.message : 'failed'});
  }
};
