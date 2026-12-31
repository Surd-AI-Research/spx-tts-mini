// The static Space runs the whole synthesizer in a dedicated browser worker.
import workerSource from '../../build/web-objects/worker.txt';
import examples from '../sentences.jsonl';
import voices from '../../voices.json';

const workerURL = URL.createObjectURL(new Blob([workerSource], {type: 'text/javascript'}));
// A private static Space signs the page URL. Keep its query local to this Space.
const directory = new URL('.', location.href);
if (directory.hostname.endsWith('.static.hf.space')) directory.search = location.search;
// Keep downloads alive when the user interrupts a preview or edits the text.
// Only the current tab holds these blobs. No private files enter persistent storage.
const suffixes = {fp32:'.safetensors', int8:'.int8.safetensors', w8a8:'.w8a8.bin'};
const files = new Map();
const sizes = JSON.parse(document.getElementById('transfer').dataset.sizes);
const received = new Map();
let selected;
let scheduled = false;
function report() {
  if (scheduled) return;
  scheduled = true;
  requestAnimationFrame(() => {
    scheduled = false;
    const names = ['engine.wasm', selected];
    const total = names.reduce((n,name)=>n+sizes[name],0);
    const loaded = names.reduce((n,name)=>n+(received.get(name)||0),0);
    const pending = names.some(name=>received.has(name)&&received.get(name)<sizes[name]);
    document.dispatchEvent(new CustomEvent('spx-transfer',{detail:pending?{loaded,total}:null}));
  });
}
function asset(name) {
  if (files.has(name)) return files.get(name);
  const url = new URL(name, directory);
  if (url.origin !== location.origin) throw Error('invalid');
  url.search = directory.search;
  received.set(name,0);
  report();
  const pending = fetch(url, {referrerPolicy:'no-referrer'}).then(async response => {
    if (!response.ok) throw Object.assign(Error('unavailable'), {detail:name+' · HTTP '+response.status});
    const reader = response.body.getReader();
    const chunks = [];
    let size = 0;
    for (;;) {
      const {done,value} = await reader.read();
      if (done) break;
      chunks.push(value);
      size += value.byteLength;
      if (files.get(name) === pending) { received.set(name,size); report(); }
    }
    if (size !== sizes[name]) throw Error('unavailable');
    return new Blob(chunks);
  }).catch(error => {
    if (files.get(name) === pending) { files.delete(name); received.delete(name); report(); }
    throw error;
  });
  files.set(name, pending);
  // Retain the engine and at most two voice files.
  if (files.size > 3) files.delete([...files.keys()].find(key => key !== 'engine.wasm'));
  return pending;
}
function resources({voice,mode}) {
  if (!Object.hasOwn(voices,voice) || !Object.hasOwn(suffixes,mode)) throw Error('invalid');
  selected = voice+suffixes[mode];
  report();
  return Promise.all([asset('engine.wasm'), asset(selected)]);
}
export function warm(voice,mode) {
  resources({voice,mode}).catch(()=>{}); // Retry failed downloads on play.
}
export const catalog = {
  voices: Object.fromEntries(Object.keys(voices).map(key => [key, ['w8a8', 'int8', 'fp32']])),
  examples
};
let worker;
let current;
export function localSpeech(params, signal, onAudio) {
  signal.throwIfAborted();
  if (current) throw Error('busy');
  if (!worker) worker = new Worker(workerURL, {type: 'module'});
  const target = worker;
  return new Promise((resolve, reject) => {
    function close(error, summary) {
      if (current !== close) return;
      current = null;
      signal.removeEventListener('abort', cancel);
      target.onerror = target.onmessage = null;
      if (error) {
        // A synchronous WASM call cannot handle a cancel message while computing.
        if (error.detail?.includes('SHA-256')) files.delete(params.voice+suffixes[params.mode]);
        target.terminate();
        worker = null;
        reject(error);
      } else resolve(summary);
    }
    function cancel() { close(signal.reason || Error('aborted')); }
    current = close;
    signal.addEventListener('abort', cancel, {once:true});
    target.onerror = () => close(Error('failed'));
    target.onmessage = ({data}) => {
      if (current !== close) return;
      if (data.error) close(Object.assign(Error(data.error), {detail:data.detail}));
      else if (data.pcm) {
        try { onAudio(data.pcm); } catch (error) { close(error); }
      } else if (data.samples) close(null, data);
      else close(Error('failed'));
    };
    resources(params).then(([engine,weights]) => {
      if (current === close) target.postMessage({...params,engine,weights});
    }).catch(error => close(error));
  });
}
