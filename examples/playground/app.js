import {SpeechPlayer, wavBlob} from './audio.js';

const inBrowser = document.documentElement.dataset.runtime === 'browser';
const $ = id => document.getElementById(id);
const all = selector => Array.from(document.querySelectorAll(selector));
const icons = {
  github:'<path fill="currentColor" stroke="none" d="M12 1a11 11 0 0 0-3.48 21.44c.55.1.75-.24.75-.53v-2.14c-3.06.66-3.7-1.3-3.7-1.3-.5-1.28-1.23-1.62-1.23-1.62-1-.68.07-.67.07-.67 1.1.08 1.69 1.14 1.69 1.14.98 1.68 2.57 1.2 3.2.92.1-.71.38-1.2.7-1.47-2.44-.27-5.02-1.22-5.02-5.43 0-1.2.43-2.18 1.14-2.95-.12-.28-.5-1.4.11-2.9 0 0 .93-.3 3.03 1.13a10.5 10.5 0 0 1 5.5 0c2.1-1.43 3.03-1.13 3.03-1.13.6 1.5.22 2.62.11 2.9.7.77 1.13 1.75 1.13 2.95 0 4.22-2.58 5.15-5.04 5.43.4.34.75 1.01.75 2.04v3.1c0 .3.2.64.76.53A11 11 0 0 0 12 1Z"/>',
  play:'<path stroke="none" fill="currentColor" d="M6 4.8Q6 2.5 8.2 3.7L20 10.8Q21.9 12 20 13.2L8.2 20.3Q6 21.5 6 19.2Z"/>',
  stop:'<rect x="5" y="5" width="14" height="14" rx="2" fill="currentColor"/>',
  pause:'<path stroke-width="4" d="M8 5V19M16 5V19"/>',
  check:'<path d="m5 12 4 4L19 6"/>',
  trash:'<path d="M3 6h18M9 6V3h6v3M6 6l1 15h10l1-15M10 10v7M14 10v7"/>',
  reset:'<path d="M3 10a9 9 0 1 1 2 8M3 4v6h6"/>',
  speak:'<path stroke-width="2.3" d="M2 10v4M7 6v12M12 2v20M17 7v10M22 10v4"/>',
  history:'<path d="M3 10a9 9 0 1 1 2 8M3 4v6h6M12 7v5l3 2"/>',
  chevron:'<path d="m6 9 6 6 6-6"/>',
  shuffle:'<path d="M3 6h2c7 0 7 12 14 12h2m-3-3 3 3-3 3M3 18h2q3 0 5-3m4-6q2-3 5-3h2m-3-3 3 3-3 3"/>',
  download:'<path d="M12 3v12m-5-5 5 5 5-5M4 15v4q0 2 2 2h12q2 0 2-2v-4"/>',
  book:'<path d="M12 6Q8 3 2 5v14q6-2 10 1 4-3 10-1V5q-6-2-10 1v14"/>',
  volume:'<path d="M3 9h4l5-5v16l-5-5H3ZM16 8q3 4 0 8M19 5q6 7 0 14"/>',
  muted:'<path d="M3 9h4l5-5v16l-5-5H3ZM16 9l6 6m0-6-6 6"/>',
  x:'<path d="m6 6 12 12M18 6 6 18"/>',arrow:'<path d="M6 18 18 6M7 6h11v11"/>'
};
function icon(el,name){
  if(el.firstChild && el.dataset.icon===name)return;
  el.dataset.icon=name;
  el.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" aria-hidden="true">'+icons[name]+'</svg>';
}
all('[data-icon]').forEach(el=>icon(el,el.dataset.icon));
const words={
  playground:['Playground','语音体验'],langs:['Mandarin & English','中英双语'],params:['4.997M parameters','4.997M 参数'],
  voice:['Voices','音色'],precision:['Precision','推理精度'],text:['Text to speech','文本转语音'],
  controls:['Voice settings','声音调节'],speed:['Speed','语速'],pitch:['Pitch','音高'],intonation:['Intonation','语调起伏'],
  choose:['Choose','选择'],preview:['Preview','试听'],close:['Close','关闭'],examples:['Examples','例句'],clear:['Clear','清空'],
  reset:['Reset','重置'],shuffle:['Random example','随机例句'],generate:['Generate speech','合成并播放'],stop:['Stop','停止播放'],
  output:['Audio','合成结果'],history:['History','历史记录'],download:['Download WAV','下载 WAV'],
  play:['Play','播放'],pause:['Pause','暂停'],seek:['Playback position','播放进度'],volume:['Volume','音量'],mute:['Mute','静音'],unmute:['Unmute','取消静音'],
  details:['More voices on surdai.com','更多音色请访问 surdai.com'],stream:['Streaming','流式'],ready:['Ready','已就绪'],
  downloading:['Downloading','下载中'],
  loading:['Loading','加载中'],working:['Generating','合成中'],listen:['Playing','播放中'],offline:['Offline','未就绪'],
  hint:['Enter text in English, Mandarin, or both…','输入中文、英文或中英混合文本…'],
  nohistory:['Your last eight clips will appear here until you reload.','本页保留最近八条试听记录，刷新后清空。'],
  unavailable:['This voice or format is unavailable.','暂时无法使用所选音色或精度。'],
  busy:['The synthesizer is busy. Try again in a moment.','合成服务正在使用，请稍后重试。'],
  invalid:['Check the text and voice settings.','请检查文本和语音设置。'],
  too_long:['Please split this passage into shorter sentences.','文字展开后过长，请拆成短句。'],
  empty:['Enter a word, number or sentence to read aloud.','请输入可以朗读的文本或数字。'],
  failed:['Could not generate audio. Try a shorter passage or reload.','暂时无法合成，请缩短句子或刷新页面。'],
  connection:['Could not load the player. Please reload.','加载失败，请刷新页面。'],
  blocked:['Press play to resume audio.','请点击播放以继续试听。'],
  Everyday:['Everyday','日常对话'],'Long reads':['Long reads','长句'],Children:['Stories','童声故事'],
  Announcements:['Announcements','场景播报'],Mixed:['Mixed','中英混读'],English:['English','英文'],
  E06:['Soft female','温柔女声'],K01:['Curious child','活泼童声'],E01:['Male host','男声主持'],TW02:['Taiwan Mandarin','台湾女声']
};
const voices={
  E06:['#cfd2ff','#806bff','#3720a9'],K01:['#ffedac','#ff9650','#f54456'],
  E01:['#abe6ff','#168cff','#123cbf'],TW02:['#b6fff6','#12c7b9','#006692']
};
const ids=Object.keys(voices);
const controls=['tempo','pitch','intonation'];
const text=$('text');
let lang=spxLanguage.current(),voicesByMode={},voice='E06',mode=inBrowser?'int8':'w8a8',rows=[],group,follow=true;
let active=null,result=null,alertKey='',sessionState='loading',samples=[],view='examples';
const historyRows=[],player=new SpeechPlayer(queueRender);
const t=k=>words[k]?.[lang==='zh'?1:0]||k;
function setLabel(el,title){el.title=title;el.setAttribute('aria-label',title)}
function message(k=''){alertKey=k;$('error').hidden=!k;$('error').textContent=k?t(k):''}
function report(error){
  message(Object.hasOwn(words,error.message)?error.message:'failed');
  if(error.detail)$('error').textContent+=' '+error.detail;
}
function artwork(){
  let paths='';
  for(let i=0;i<43;i++){
    const u=i/42;
    paths+='M0 63 C70 65 73 '+(20+63*u)+' 151 '+(72-27*u)+' C220 '+(122-128*u)+' 208 '+(-6+125*u)+' 284 '+(42+40*u)+' C346 '+(79-61*u)+' 351 '+(171-214*u)+' 416 '+(69-5*u)+' S470 68 520 61 ';
  }
  document.querySelector('.ribbon g').innerHTML='<path d="'+paths+'"/>';
  for(const [n,id] of ids.entries()){
    const [a,b,c]=voices[id],row=document.createElement('div');
    row.className='voice';row.dataset.id=id;
    let lines='';
    for(let i=0;i<18;i++){
      const y=18+i*2.25;
      lines+='<path d="M-6 '+y+' Q13 '+(y-19+i*.55)+' 32 '+(34+i*.35)+' T72 '+(y-8)+'"/>';
    }
    row.innerHTML='<button class="select" data-voice="'+id+'"><svg viewBox="0 0 64 64" class="orb" aria-hidden="true"><defs><radialGradient id="orb'+id+'" cx=".32" cy=".12" r=".95"><stop stop-color="'+a+'"/><stop offset=".59" stop-color="'+b+'"/><stop offset="1" stop-color="'+c+'"/></radialGradient></defs><rect width="64" height="64" fill="url(#orb'+id+')"/><g fill="none" stroke="#fff" stroke-width=".75" stroke-opacity=".72" transform="rotate('+[-30,42,9,-62][n]+' 32 32)">'+lines+'</g></svg><span><strong>'+id+'<i class="check"></i></strong><small data-t="'+id+'"></small></span></button><button class="audition"><i></i></button>';
    icon(row.querySelector('.check'),'check');
    row.querySelector('.select').onclick=()=>pick(id);
    row.querySelector('.audition').onclick=()=>{
      if((active?.clip.voice===id||!active&&result?.voice===id)&&(active||player.playing)){stop();return}
      pick(id);synthesize();
    };
    $('voices').append(row);
  }
}
function warmVoice(){
  if(inBrowser)import('./browser.js').then(({warm})=>warm(voice,mode));
}
function pick(id){
  if(voice!==id){discardStarter();stop();voice=id}
  if(!voicesByMode[id]?.includes(mode))mode=voicesByMode[id]?.[0]||'w8a8';
  warmVoice();message();refresh();
}
function translate(language){
  lang=language;
  document.documentElement.lang=lang==='en'?'en':'zh-CN';
  document.title='SPX TTS Mini · '+t('playground');
  $('home').href='https://surdai.com/'+lang;
  $('details').href='https://surdai.com/'+lang+'/blog/spx-tts-preview';
  all('[data-t]').forEach(el=>el.textContent=t(el.dataset.t));
  all('[data-label]').forEach(el=>setLabel(el,t(el.dataset.label)));
  for (const [id,k] of [['text','text'],['voices','voice'],['modes','precision'],['download','download'],['history','history']])setLabel($(id),t(k));
  $('language').setAttribute('aria-label',lang==='en'?'Language':'界面语言');
  text.placeholder=t('hint');
  if(rows.length&&follow)starter();
  message(alertKey);tune();updateVolume();refresh();
}
function starter(){
  group=lang==='zh'?'Everyday':'English';
  text.value=(rows.find(row=>row.group===group)||rows[0]).text;
  text.scrollTop=0;
}
function fill(el){el.style.setProperty('--fill',100*(+el.value-el.min)/(el.max-el.min)+'%')}
function tune(){
  for(const key of controls){
    const el=$(key),v=+el.value;
    document.querySelector('output[for="'+key+'"]').value=key==='pitch'?(v>0?'+':'')+v:key==='tempo'?(v/100).toFixed(2)+'×':v+'%';
    fill(el);
  }
}
function updateVolume(){
  const el=$('volume');fill(el);player.volume=+el.value/100;
  icon($('mute').querySelector('i'),player.volume?'volume':'muted');
  setLabel($('mute'),t(player.volume?'mute':'unmute'));
}
let transfer=null;
document.addEventListener('spx-transfer',event=>{
  transfer=event.detail;
  refresh();
});
function refresh(){
  if(inBrowser){
    const box=$('transfer');
    box.hidden=!transfer;
    if(transfer){
      const {loaded,total}=transfer;
      $('transferLabel').textContent=t('downloading')+' · '+voice+' '+mode.toUpperCase();
      $('transferSize').textContent=(loaded/1e6).toFixed(1)+' / '+(total/1e6).toFixed(1)+' MB · '+Math.floor(100*loaded/total)+'%';
      box.querySelector('progress').value=loaded/total;
    }
  }
  const waiting=Boolean(active),running=waiting||player.playing;
  const status=transfer?'downloading':waiting?'working':player.playing?'listen':preload?'loading':sessionState;
  $('status').dataset.state=running?'working':status;
  $('status').textContent=t(status);
  for(const row of all('.voice')){
    const id=row.dataset.id,selected=id===voice,off=!voicesByMode[id];
    row.classList.toggle('selected',selected);
    row.classList.toggle('off',off);
    const btn=row.querySelector('.select'),preview=row.querySelector('.audition');
    const isPlaying=running&&(active?.clip||result)?.voice===id;
    btn.setAttribute('aria-pressed',selected);
    btn.disabled=off;
    setLabel(btn,t('choose')+' '+id+' · '+t(id));
    preview.disabled=off||(!isPlaying&&!text.value.trim());
    setLabel(preview,(isPlaying?t('stop'):t('preview'))+' '+id);
    icon(preview.firstChild,isPlaying?'stop':'play');
  }
  for(const b of all('[data-mode]')){
    b.setAttribute('aria-pressed',b.dataset.mode===mode);
    b.disabled=!voicesByMode[voice]?.includes(b.dataset.mode);
  }
  $('size').textContent=({w8a8:'6',fp32:'20',int8:'5'})[mode]+' MB'+(inBrowser||mode==='w8a8'?' · '+t('stream'):'');
  $('count').textContent=text.value.length+' / 240';
  $('erase').disabled=!text.value;
  $('shuffle').disabled=$('choose').disabled=!rows.length;
  $('speak').disabled=!running&&(!text.value.trim()||!voicesByMode[voice]?.includes(mode));
  $('speak').classList.toggle('stop',running);
  $('speak').querySelector('span').textContent=t(running?'stop':'generate');
  $('speak').querySelector('kbd').textContent=running?'Esc':(/Mac/.test(navigator.platform)?'⌘':'Ctrl')+' ↵';
  icon($('speak').querySelector('i'),running?'stop':'speak');
  const clip=active?.clip||result;
  $('track').textContent=clip?clip.voice+' · '+t(clip.voice):t('output');
  $('metrics').textContent=clip?[clip.mode.toUpperCase(),'24 kHz',...(!waiting&&clip.elapsed_ms?[Math.round(clip.elapsed_ms)+' ms',((clip.pcm.length/24)/clip.elapsed_ms).toFixed(1)+'×']:[])].join('  ·  '):'';
  $('download').disabled=!result||waiting;
  $('play').disabled=!player.duration;
  $('seek').disabled=waiting||!player.duration;
  setLabel($('play'),t(player.playing?'pause':'play'));
  icon($('play').firstChild,player.playing?'pause':'play');
  const count=$('history').querySelector('small');count.hidden=!historyRows.length;count.textContent=historyRows.length;
}

const clock=s=>Math.floor(s/60)+':'+String(Math.floor(s%60)).padStart(2,'0');
let frame,dirty=true,bars=[];
function queueRender(){
  dirty=true;
  if(!frame)frame=requestAnimationFrame(draw);
}
function draw(){
  frame=0;
  if(dirty){refresh();dirty=false}
  const at=player.position,len=player.duration,progress=len?at/len:0;
  $('clock').textContent=clock(at);$('duration').textContent=clock(len);
  $('seek').value=Math.round(progress*1000);
  $('seek').setAttribute('aria-valuetext',clock(at)+' / '+clock(len));
  const canvas=$('wave'),ctx=canvas.getContext('2d'),dpr=window.devicePixelRatio||1;
  const width=canvas.clientWidth,height=canvas.clientHeight;
  if(canvas.width!==Math.round(width*dpr)||canvas.height!==Math.round(height*dpr)){
    canvas.width=Math.round(width*dpr);canvas.height=Math.round(height*dpr);
  }
  ctx.setTransform(dpr,0,0,dpr,0,0);
  ctx.clearRect(0,0,width,height);
  const count=Math.floor(width/4);
  if(!active&&result&&bars.length!==count){
    const pcm=result.pcm;
    const step=pcm.length/count;
    bars=Array.from({length:count},(_,i)=>{
      let peak=0;
      for(let j=Math.floor(step*i);j<Math.floor(step*(i+1));j++)peak=Math.max(peak,Math.abs(pcm[j]));
      return peak;
    });
    const max=Math.max(1,...bars);bars=bars.map(v=>Math.pow(v/max,.72));
  }
  for(let x=0;x<count;x++){
    const value=active?samples[x-count+samples.length]||0:bars[x]||0;
    const half=1.3+(height*.48-1.3)*value;
    ctx.fillStyle=active&&value||x<progress*count?'#165bff':value?'#8cafff':'#c9d8f1';
    ctx.beginPath();ctx.roundRect(4*x+1,height/2-half,2.6,half*2,1.3);ctx.fill();
  }
  if(player.playing&&len)frame=requestAnimationFrame(draw);
}
new ResizeObserver(queueRender).observe($('wave'));
function stop(){
  if(active){
    const prev=active.previous;
    active.controller.abort();active=null;player.clear();
    if(prev)load(prev);
  }else player.stop();
  queueRender();
}
function load(clip){
  result=clip;bars=[];
  player.load(clip.pcm);queueRender();
}
function request(){
  return {voice,mode,text:text.value.trim(),...Object.fromEntries(controls.map(k=>[k,+$(k).value]))};
}
function decode(base64){
  const bytes=atob(base64);
  if(!bytes.length||bytes.length%2)throw Error('failed');
  const pcm=new Int16Array(bytes.length/2);
  for(let i=0;i<pcm.length;i++)pcm[i]=bytes.charCodeAt(i*2)|(bytes.charCodeAt(i*2+1)<<8);
  return pcm;
}
async function receive(params,signal,add){
  if(inBrowser){
    const {localSpeech}=await import('./browser.js');
    return localSpeech(params,signal,add);
  }
  let response;
  for(const delay of [0,180,350]){
    if(delay)await new Promise(resolve=>setTimeout(resolve,delay));
    signal.throwIfAborted();
    response=await fetch('./api/speak',{method:'POST',signal,headers:{'Content-Type':'application/json','X-SPX-Client':'playground'},body:JSON.stringify(params)});
    if(response.status!==409||delay===350)break;
    await response.body?.cancel();
  }
  if(!response.ok)throw Error((await response.json()).error||'failed');
  const reader=response.body.getReader(),decoder=new TextDecoder();
  let buffer='',summary,total=0;
  try{
    while(true){
      const {done,value}=await reader.read();
      if(done)break;
      signal.throwIfAborted();
      buffer+=decoder.decode(value,{stream:true});
      const lines=buffer.split('\n');buffer=lines.pop();
      for(const line of lines){
        if(!line)continue;
        const packet=JSON.parse(line);
        if(packet.error)throw Error(packet.error);
        if(packet.pcm){
          const chunk=decode(packet.pcm);
          total+=chunk.length;add(chunk);
        }else summary=packet;
      }
    }
  }finally{reader.releaseLock()}
  if(!total||total!==summary?.samples)throw Error('failed');
  return summary;
}
// Prepare only the supplied example. Never send a listener's edits until they press play.
let preload;
function discardStarter(){if(preload){preload.abort();preload=null;queueRender()}}
async function preloadStarter(){
  if(!follow||active||result||!text.value||!rows.some(row=>row.text===text.value))return;
  discardStarter();
  const params=request(),controller=new AbortController(),chunks=[];
  preload=controller;refresh();
  try{
    const summary=await receive(params,controller.signal,p=>chunks.push(p));
    if(preload!==controller||!follow||active||result)return;
    const pcm=new Int16Array(summary.samples);
    let offset=0;
    for(const p of chunks){pcm.set(p,offset);offset+=p.length}
    load({...params,...summary,pcm,starter:true});
  }catch(e){
    if(!controller.signal.aborted)report(e);
  }finally{if(preload===controller){preload=null;refresh()}}
}
async function synthesize(){
  if(!text.value.trim()||!voicesByMode[voice]?.includes(mode))return;
  discardStarter();
  stop();
  message();follow=false;
  const clip=request();
  const job={controller:new AbortController(),clip,previous:result};
  active=job;result=null;samples=[];bars=[];refresh();
  try{
    await player.begin();
    if(active!==job)return;
    const summary=await receive(clip,job.controller.signal,pcm=>{
      if(active!==job)return;
      player.append(pcm);
      for(let i=0;i<pcm.length;i+=480){
        let peak=0;
        for(let j=i;j<Math.min(i+480,pcm.length);j++)peak=Math.max(peak,Math.abs(pcm[j]));
        samples.push(Math.sqrt(peak/32768));
      }
    });
    if(active!==job)return;
    const pcm=player.finish();
    result={...clip,...summary,pcm};
    historyRows.unshift(result);historyRows.length=Math.min(8,historyRows.length);
    active=null;
  }catch(error){
    if(active!==job)return;
    stop();report(error);
  }
  queueRender();
}
function edit(value){
  discardStarter();
  follow=false;
  if(value!==undefined){stop();text.value=value;text.scrollTop=0}
  message();refresh();
}
function showLibrary(){
  const examples=view==='examples',items=$('items'),cats=$('categories');
  $('libtitle').textContent=t(view);
  cats.replaceChildren();items.replaceChildren();
  if(examples){
    const groups=[...new Set(rows.map(r=>r.group))];
    if(lang==='en')groups.unshift(...groups.splice(groups.indexOf('English'),1));
    for(const name of groups){
      const b=document.createElement('button');
      b.textContent=t(name);
      b.setAttribute('aria-pressed',name===group);
      b.onclick=()=>{group=name;showLibrary()};
      cats.append(b);
    }
  }
  const entries=examples?rows.filter(r=>r.group===group):historyRows;
  if(!entries.length){
    const p=document.createElement('p');p.textContent=t('nohistory');items.append(p);
  }
  for(const row of entries){
    const b=document.createElement('button'),main=document.createElement('strong'),sub=document.createElement('span');
    main.textContent=examples?row['title_'+lang]||row.title:
      [row.voice,t(row.voice),row.mode.toUpperCase(),(row.pcm.length/24000).toFixed(1)+' s'].join(' · ');
    sub.textContent=row.text;b.append(main,sub);
    b.onclick=()=>{
      $('library').close();edit(row.text);
      if(!examples){
        voice=row.voice;mode=row.mode;
        for(const k of controls)$(k).value=row[k];
        tune();load(row);refresh();
        player.play().catch(()=>message('blocked'));
      }
    };
    items.append(b);
  }
  items.scrollTop=0;
  if(!$('library').open)$('library').showModal();
}
$('choose').onclick=()=>{view='examples';showLibrary()};
$('history').onclick=()=>{view='history';showLibrary()};
$('close').onclick=()=>$('library').close();
$('library').onclick=e=>{const box=$('library').getBoundingClientRect();
  if(e.clientX<box.left||e.clientX>box.right||e.clientY<box.top||e.clientY>box.bottom)$('library').close()};
$('shuffle').onclick=()=>{
  const pool=rows.filter(row=>row.text!==text.value&&(lang==='en'?row.group==='English':row.group!=='English'));
  if(pool.length){const r=pool[Math.floor(Math.random()*pool.length)];group=r.group;edit(r.text)}
};
$('erase').onclick=()=>{edit('');text.focus()};
text.oninput=()=>edit();
for(const key of controls)$(key).oninput=()=>{discardStarter();tune()};
$('reset').onclick=()=>{for(const k of controls)$(k).value=$(k).defaultValue;tune()};
all('[data-mode]').forEach(b=>b.onclick=()=>{
  if(mode!==b.dataset.mode){stop();discardStarter();mode=b.dataset.mode;warmVoice();refresh();message()}
});
$('speak').onclick=()=>active||player.playing?stop():synthesize();
$('play').onclick=()=>{
  if(result?.starter)follow=false;
  if(player.playing)player.pause();
  else player.play().catch(()=>message('blocked'));
};
$('seek').oninput=()=>player.seek(player.duration*Number($('seek').value)/1000);
let loud=100;
$('volume').oninput=updateVolume;
$('mute').onclick=()=>{
  if(+$('volume').value){loud=+$('volume').value;$('volume').value=0}
  else $('volume').value=loud;
  updateVolume();
};
$('download').onclick=()=>{
  if(!result)return;
  const a=document.createElement('a');
  a.href=URL.createObjectURL(wavBlob(result.pcm));
  a.download='SPX-TTS-Mini-'+result.voice+'-'+result.mode+'.wav';
  a.click();setTimeout(()=>URL.revokeObjectURL(a.href),30000);
};
window.addEventListener('keydown',e=>{
  if(e.isComposing||e.repeat||$('library').open)return;
  if(e.key==='Escape'){stop();return}
  if((e.ctrlKey||e.metaKey)&&e.key==='Enter'){e.preventDefault();$('speak').click()}
});
window.addEventListener('pagehide',()=>{discardStarter();stop()});
artwork();
spxLanguage.bind(next=>{
  if(next!==lang&&follow){
    if(player.playing)follow=false;
    discardStarter();
    if(result?.starter&&!player.playing){result=null;bars=[];player.clear()}
  }
  translate(next);
  if(sessionState==='ready')preloadStarter();
});
async function init(){
  try{
    let catalog;
    if(inBrowser){
      ({catalog}=await import('./browser.js'));
    }else{
      const [res,list]=await Promise.all([fetch('./api/info'),fetch('./sentences.jsonl')]);
      if(!res.ok||!list.ok)throw Error();
      catalog={...await res.json(),examples:await list.text()};
    }
    rows=catalog.examples.trim().split(/\r?\n/).map(line=>JSON.parse(line));
    voicesByMode=catalog.voices;
    sessionState=ids.some(id=>voicesByMode[id]?.length)?'ready':'offline';
    if(follow)starter();
    else group=lang==='en'?'English':'Everyday';
    if(sessionState==='ready'){
      pick(ids.find(id=>voicesByMode[id]?.length));
      preloadStarter();
    }else message('unavailable');
  }catch{sessionState='offline';message('connection')}
  refresh();
}
init();
