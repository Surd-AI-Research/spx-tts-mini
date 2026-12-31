// Sentence-level readings shared with MiniTTS. The Lite frontend handles the phonemes.
const digits = s => s.replace(/\d/g, d => '零一二三四五六七八九'[d]);
const greek = {
  α: '阿尔法', β: '贝塔', γ: '伽马', δ: '德尔塔', ε: '艾普西隆', θ: '西塔',
  λ: '兰姆达', μ: '缪', σ: '西格玛', π: '派', ω: '欧米伽',
};

function validDate(year, month, day) {
  return month >= 1 && month <= 12 && day >= 1 &&
    day <= new Date(Date.UTC(+(year || 2000), +month, 0)).getUTCDate();
}

function monthDay(n) {
  const tens = Math.floor(n / 10);
  return (tens > 1 ? digits(String(tens)) : '') + (tens ? '十' : '') +
    (n % 10 ? digits(String(n % 10)) : '');
}

const spokenNames = new Set((
  'AI API ASR BPE CER CNN CPU CRC CSS CSV CTC DMA DNN DNS DSP FFT FPGA GPS GPT GPU HDMI ' +
  'HTML HTTP HTTPS ID IOT IP LCD LLM LSTM MFCC ML MLP NLP NPU OCR PCM PDF RGB RMS RNN ' +
  'RTF SDK SNR SPI SPX SSD SSH TCP TTS UI URL USB UUID VAD WER XML ADC BLE BMS CDN CLI ' +
  'CVV DDR EMMC ESP GPIO IIR IPC IRQ MCU NFC NVME OTA PCB PCI PWM RFID RTC RTP SBC SDIO ' +
  'SDR SMS SMTP SSID TLS TV UDP UHF VHF VPN XHR OPENAI CHATGPT FP BF INT'
).split(' '));

function splitName(word, i, text) {
  // Preserve abbreviations and units such as ChatGPT, mAh and kWh.
  if (spokenNames.has(word.toUpperCase())) return word;
  if (word.length <= 5 && /^[a-z]/.test(word) && /\d\s*$/.test(text.slice(0, i))) return word;
  return word.replace(/(?<=[a-z])(?=[A-Z][a-z])/g, ' ');
}

function mandarin(text) {
  if (text.includes('卡')) {
    text = text.replace(/((?:有效期|到期日|有效至)[^。！？；\d/]{0,16})(0[1-9]|1[0-2])\/(\d{2})(?![\d/])/g,
      (_, prefix, m, y) => prefix + digits('20' + y) + '年' + monthDay(m) + '月');
  }
  if (/文件|保存为|附件|下载|上传/.test(text)) {
    text = text.replace(/(?<![\w./-])([a-z][a-z0-9_-]*)\.(png|jpe?g|svg|txt|csv|pdf|xlsx?|pptx?|docx?)(?![\w./-])/gi,
      (_, stem, ext) => digits(stem).replace(/_/g, '下划线').replace(/-/g, '横杠') + '点' + [...ext.toUpperCase()].join(' '));
  }
  return text
    .replace(/(?<!\d)(?:([12]\d{3})\s*年\s*)?(\d{1,2})\s*月(?:\s*(\d{1,2})\s*([日号]))?/g,
      (raw, y, m, d, suffix) => validDate(y, m, d || 1)
        ? (y ? digits(y) + '年' : '') + monthDay(m) + '月' + (d ? monthDay(d) + suffix : '') : raw)
    .replace(/(?<=[一-鿿])\s*—{1,2}\s*(?=[一-鿿])/g, '，')
    .replace(/(?<=公元前)\s*([1-9]\d{3})(?=\s*年)/g, (_, y) => digits(y))
    .replace(/(?<=[一-鿿])[·・‧•](?=[一-鿿])/g, '')
    .replace(/(?<=[一-鿿])\s*[-/]\s*(?=[一-鿿])/g, '、')
    .replace(/(?<![A-Za-z])(UTC|GMT)\s+([01]\d[0-5]\d|2[0-3][0-5]\d)(?!\d)/g,
      (_, zone, time) => [...zone].join(' ') + ' ' + digits(time))
    .replace(/(?<!\d)([12]\d{3})\s*[-–—~～]\s*([12]\d{3})(?=\s*年)/g,
      (_, a, b) => digits(a) + '年至' + digits(b))
    .replace(/[A-Za-z]+/g, splitName)
    .replace(/([（(])\s*([12]\d{3})\s*[-–—~～]\s*([12]\d{3})\s*([）)])/g,
      (raw, l, a, b, r) => a <= b ? l + digits(a) + '至' + digits(b) + r : raw)
    .replace(/(?<![\d第满])[12]\d{3}(?=\s*年(?!代|来|间|里|内|前|后))/g, (y, i, s) =>
      /(?:^|[，。！？；：、,(（于在自从至以]|公元前?)\s*$/.test(s.slice(0, i)) ||
      /^\s*年\s*(?:\d{1,2}\s*月|[春夏秋冬])/.test(s.slice(i + 4)) ? digits(y) : y)
    .replace(/(?<![A-Za-z0-9])([A-Z](?:\s*[A-Z]){1,4})\s+(0\d{3}|\d{2,4}(?=[A-Z](?![A-Za-z])))(?:\s*([A-Z])(?![A-Za-z0-9]))?/g,
      (_, code, n, suffix) => [...code.replace(/ /g, '')].join(' ') + ' ' + digits(n) + (suffix ? ' ' + suffix : ''))
    .replace(/(?<![A-Za-zα-ω])([αβγδεθλμσπω])[-‐‑]?(?=[\u3400-\u9fff])/g, (_, c) => greek[c]);
}

const months = 'January February March April May June July August September October November December'.split(' ');
const namedDate = new RegExp(
  '(?<![\\w./-])(\\d{1,2})\\s+(' + months.join('|') + ')\\b(?:\\s+([12]\\d{3})\\b)?', 'gi'
);
const small = 'zero one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen'.split(' ');
const tens = 'zero ten twenty thirty forty fifty sixty seventy eighty ninety'.split(' ');
const spell = s => s.toUpperCase().replace(/[^A-Z0-9]/g, '').split('').map(c => small[c] || c).join(' ');

function number(n) {
  n = +n;
  if (n < 20) return small[n];
  const unit = n < 100 ? 10 : n < 1000 ? 100 : 1000;
  const head = unit === 10 ? tens[Math.floor(n / 10)] :
    number(Math.floor(n / unit)) + (unit === 100 ? ' hundred' : ' thousand');
  return head + (n % unit ? ' ' + number(n % unit) : '');
}

function year(y) {
  if (y >= 2000 && y <= 2009) return number(y);
  const n = y % 100;
  return number(Math.floor(y / 100)) + (n ? (n < 10 ? ' oh ' : ' ') + number(n) : ' hundred');
}

function date(raw, d, m, y) {
  if (!validDate(y, m, d)) return raw;
  const suffix = d > 10 && d < 14 ? 'th' : ({1: 'st', 2: 'nd', 3: 'rd'}[d % 10] || 'th');
  return months[m - 1] + ' ' + +d + suffix + (y ? ' ' + year(y) : '');
}

function names(text) {
  const signs = {__proto__: null, '_': 'underscore', '-': 'dash', '@': 'at', '/': 'slash'};
  return text
    .replace(/(?<![\w@./-])(https?:\/\/|www\.)((?:[a-z]+\.)+[a-z]{2,12})((?:\/[a-z]+)*)(?=[,;!)]?(?:\s|$)|\.(?:\s|$))/g,
      (_, p, host, path) => (p === 'www.' ? 'W W W dot ' : spell(p) + ' colon slash slash ') +
        host.replace(/\./g, ' dot ') + path.replace(/\//g, ' slash '))
    .replace(/#(?=[A-Za-z0-9])/g, ' number ').replace(/#/g, ' hash ')
    .replace(/(?<!\w)[+-](?=\d+(?:\.\d+)?\s*°)/g, sign => sign === '+' ? 'plus ' : 'minus ')
    .replace(/°\s*C\b/g, ' degrees Celsius ').replace(/°\s*F\b/g, ' degrees Fahrenheit ')
    .replace(/°/g, ' degrees ').replace(/ +/g, ' ').trim()
    .replace(/(?<![\w.-])([\w@-]+(?:\/[\w@-]+)*)\.(txt|csv|pdf|html?|jpe?g|png|gif|svg|pptx?|xlsx?|docx?|zip|tar|exe|sh|py|log)\b/gi,
      (_, stem, ext) => stem.match(/[A-Za-z]+|\d+|[-_@/]/g).map(part => signs[part] ||
        (/\d/.test(part) ? spell(part) : part)).join(' ') + ' dot ' + (/^(zip|tar|log|doc)$/i.test(ext) ? ext : spell(ext)))
    .replace(/(?<![\w./-])((?:[a-z]+\.)+[a-z]{2,8})\/([a-zA-Z0-9]+)(?![\w/-]|\.\w)/g,
      (_, host, path) => host.replace(/\./g, ' dot ') + ' slash ' + (/\d/.test(path) ? spell(path) : path))
    .replace(/\b((?:Pixel|Galaxy|model|phone)\s+)(\d{1,2})a\b/gi, (_, p, n) => p + number(n) + ' A')
    .replace(/\bmacOS\b/g, 'Mac O S')
    .replace(/\b[vV](\d+(?:\.\d+)+)\b/g, (_, v) =>
      'V ' + v.split('.').map(n => n.length < 4 && n[0] !== '0' ? number(n) : spell(n)).join(' point '))
    .replace(/\bref\.\s*no\./gi, 'reference number').replace(/\bno\.\s*(?=\d)/gi, 'number ')
    .replace(/\best\.(?=\s+(?:arrival|departure|time|cost|price|delivery)\b)/gi, 'estimated')
    .replace(/\b((?:order|claim number|tracking number|parcel number|reference(?: number)?|shipment|transaction ID)\s+(?:is\s+)?)(\d[\d /]{4,}\d)(?![\w/])/gi,
      (_, p, id) => p + spell(id))
    .replace(/\b((?:case|invoice|payment|receipt|account|transaction|order)\s+(?:number\s+)?)(\d{3,6}-\d{2,6})\b/gi, (_, p, id) => p + spell(id))
    .replace(/(?<![\w.])0\d{2,4} +\d{3,4} +\d{3,4}\b/g, spell)
    .replace(/\b((?:text|send|sms)\s+(?:\w+\s+)?to\s+)(\d{5,6})\b/gi, (_, p, id) => p + spell(id))
    .replace(/(?<![\w-])[A-Z]{1,4}-\d{2,6}(?:-[A-Za-z0-9]{1,6})+(?![\w-])/g, spell);
}

function english(text) {
  text = names(text);
  if (/\b(?:card|credit|debit|payment|bank)\b/i.test(text)) {
    text = text.replace(/\b((?:exp(?:iry|iration)?\.?|expires?|valid (?:thru|through|until))(?: date)?(?: is| on|:)?\s+)(0[1-9]|1[0-2])\/(\d{2})(?![\w/])/gi,
      (_, p, m, y) => p + months[m - 1] + ' ' + year('20' + y));
  }
  text = text.replace(namedDate, (raw, d, name, y) => {
    const month = months.findIndex(m => m.toLowerCase() === name.toLowerCase()) + 1;
    if (!validDate(y, month, d) || (!y && ['march', 'may'].includes(name))) return raw;
    return name + ' ' + +d + (y ? ', ' + y : '');
  }).replace(/\b((?:in|since|by|during) (?:1[0-9]{3}|20\d\d)) (?=(?:the|a|an|he|she|it|they|we)\b)/gi, '$1, ')
    .replace(/(?<![\w./@-])([a-z]{2,})\/([a-z]{2,})(?![\w/@-]|\.\w)/g,
      (s, a, b) => ['and/or', 'km/hr', 'mi/hr'].includes(s) ? s : a + ', ' + b);
  if (/\b(?:scores?|scored|won|lost|tied|defeated|victory|record (?:of|against|is))\b/i.test(text)) {
    text = text.replace(/(?<![\w./:-])(\d{1,2})[-–](\d{1,2})(?![\w/:-]|\.\d)/g, (_, a, b) => number(a) + ', ' + number(b));
  }
  text = text.replace(/(?<![\w.])(\d{2})\.(\d{2})\.([12]\d{3})(?!\w|\.\d)/g, date);
  if (/\b(?:on|date|runs|covers|shipped|from|arrives|begins|until|due|moved to|deadline|expires)\b/i.test(text)) {
    text = text.replace(/(?<![\w/])(\d{2})\/(\d{2})(?![\w/])/g, (s, d, m) => date(s, d, m));
  }
  const comparisons = {'<': 'less than', '>': 'greater than', '≥': 'greater than or equal to', '≤': 'less than or equal to'};
  text = text.replace(/(?<=\d)\s+hp\b/g, ' horsepower').replace(/\s+\+(?=\s+(?:button|key|icon)\b)/gi, ' plus')
    .replace(/(?<=[a-zA-Z] )[<>≥≤](?=\s*\d)/g, c => comparisons[c] + ' ')
    .replace(/(?<![\w./:-])([1-9]\d{0,2}|[12]\d{3})[-–]([1-9]\d{0,2}|[12]\d{3})(?![\w/:-]|\.\d)/g, (_, a, b) => {
      const say = a.length === 4 && b.length === 4 ? year : number;
      return say(a) + ' to ' + say(b);
    });
  const special = /\b(?:lasted|duration|elapsed|race time|recording|ratio|scale)\b/i.test(text);
  const colons = text.split(':').length - 1;
  if (!special && (colons >= 2 || /\b(?:at|until|from|between|clock|by|booked|set for|flight|arrival|departure|alarm)\b/i.test(text))) {
    text = text.replace(/(?<![\w:])((?:[01]?\d|2[0-3]):[0-5]\d)\s*[-–—]\s*(?=(?:[01]?\d|2[0-3]):[0-5]\d(?![:\d]))/g, '$1 to ')
      .replace(/(?<![\w:])([01]?\d|2[0-3]):([0-5]\d)(?![:\d])/g, (_, h, m) =>
        +m ? number(h) + (m < 10 ? ' oh ' : ' ') + number(m) : +h ? number(h) + (h <= 12 ? " o'clock" : ' hundred') : 'midnight');
  }
  text = text.replace(/(?<![\w./-])([1-9]\d{0,3})([½¼¾])(?=\s|$|[.,;!?])/g,
    (_, n, f) => number(n) + ' and ' + {'½': 'a half', '¼': 'a quarter', '¾': 'three quarters'}[f])
    .replace(/\bvol\.\s+(?=\d+\b)/gi, s => s[0] + 'olume ');
  if (!special) return text;
  text = text.replace(/([(（])([12]\d{3})\s*[-–—]\s*([12]\d{3})([)）])/g,
    (raw, l, a, b, r) => a <= b ? l + year(a) + ' to ' + year(b) + r : raw);
  if (colons !== 1) return text;
  if (/\b(?:scale|ratio)\b/i.test(text)) {
    return text.replace(/(?<![\w.:])(\d{1,3})\s*:\s*([1-9]\d{0,2}(?:,\d{3})+|[1-9]\d{0,5})(?![\d:]|[.,]\d|\w)/g,
      (raw, a, b) => +b.replace(/,/g, '') >= 1e6 ? raw : number(a) + ' to ' + number(b.replace(/,/g, '')));
  }
  return text.replace(/(?<![\w:])(\d{1,2}):([0-5]\d)(?![:\w])/g, (_, a, b) => number(a) + (b < 10 ? ' oh ' : ' ') + number(b));
}

export function prepare(text, voice, speeds) {
  text = text.replace(/\r\n|[\n\r\v\f\x1c-\x1e\x85\u2028\u2029]/g, ' ').trim();
  if (!text) throw new Error('Empty text');
  if (!/[\u3400-\u9fff\u3040-\u30ff\uac00-\ud7af]/.test(text) && /[A-Za-z]/.test(text)) {
    return {phrase: english(text), speed: speeds.en};
  }
  const len = [...text].length;
  const speed = len <= 22 ? speeds.zh : len <= 44 && voice === 'E06' ? 0.90 : 0.86;
  return {phrase: mandarin(text), speed};
}
