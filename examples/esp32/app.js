'use strict';
const $ = id => document.getElementById(id);
const all = selector => Array.from(document.querySelectorAll(selector));
const icon = (id, name) => $(id).querySelector('use').setAttribute('href','#'+name);
const rate = 24000;
const voices = [
  ['E06','温柔女声','#b8f0ff','#447fff','#3920ce'],
  ['TW02','台湾女声','#ffdab9','#fe809c','#bb368f'],
  ['E01','男声主持','#acf6df','#13bdbf','#1261bd'],
  ['K01','活泼童声','#fff1a2','#ffab49','#ef5a35']
];
const labels = {desk:'本机合成', s3:'S3 实机', p4:'P4 实机'};
const builtIn = ['K01','E06'];
const order = [...builtIn, 'E01', 'TW02'];
let s3Quad=false, s3Upgradeable=false, s3Ports=[], resumeVoice=null;
function canUpgrade(id){
  return state.target==='s3'&&!s3Quad&&s3Upgradeable&&['E01','TW02'].includes(id);
}
function upgradeLabel(event){
  const titles={
    check:['核对 S3 设备','Checking S3'],
    backup:['备份原固件','Backing up firmware'],
    verify:['校验备份','Verifying backup'],
    write:['写入并校验 S3 固件','Installing and verifying firmware'],
    restart:['等待 S3 重启','Restarting S3'],
    ready:['S3 已升级，准备载入音色','S3 updated, preparing voice']
  };
  const title=chooseText(...(titles[event.phase]||['正在升级 S3','Updating S3']));
  return Number.isFinite(event.percent)?title+' · '+event.percent+'%':title+'…';
}
const supportsVoice = (target,id) => (target==='s3'&&!s3Quad?builtIn:order).includes(id);
const query = new URLSearchParams(location.search);
const requested = Object.keys(labels).find(k=>query.has(k)) || 's3';
const initialVoice = order.includes(query.get(requested)) ? query.get(requested) : 'K01';
if(requested==='s3'&&!builtIn.includes(initialVoice))resumeVoice=initialVoice;
const state = {
  preferred:requested, target:requested,
  boardVoice:builtIn.includes(initialVoice)?initialVoice:'K01', voice:supportsVoice(requested,initialVoice)?initialVoice:'K01',
  mode:'w8a8', saved:[], result:null, board:null, ports:{}
};

let busy = null, pendingChoice = false, audioRevision = 0;
const audio = {ctx:null, nodes:new Set(), begin:0, end:0, paused:false, cursor:0, playing:false, lengths:[], gains:null, frame:0};
const voiceName = id=>ui(voices.find(v=>v[0]===id)[1]);
const boardName = id => id+' '+voiceName(id);
const tuneFormat = {
  tempo: v => (v/100).toFixed(2)+'×',
  pitch: v => (v>0?'+':'')+v+chooseText(' 半音',' st'),
  intonation: v => v+'%'
};
const tuneKeys = Object.keys(tuneFormat);
function tuneValues(){
  return Object.fromEntries(tuneKeys.map(id=>[id,Number($(id).value)]));
}
function tuneLabel(tune){
  return tuneKeys.filter(id=>tune[id]!==Number($(id).defaultValue))
    .map(id=>' · '+$(id).labels[0].textContent+' '+tuneFormat[id](tune[id])).join('');
}
function setTune(values={}){
  for(const id of tuneKeys){
    const input=$(id);
    input.value=values[id]??input.defaultValue;
    const label=tuneFormat[id](Number(input.value));
    input.setAttribute('aria-valuetext',label);
    $(id+'Value').textContent=label;
    input.style.setProperty('--pct',100*(input.value-input.min)/(input.max-input.min)+'%');
  }
}
function lockTune(){
  const locked=Boolean(busy)||(audio.playing&&!audio.paused);
  for(const id of tuneKeys)$(id).disabled=locked;
  $('resetTune').disabled=locked||tuneKeys.every(id=>$(id).value===$(id).defaultValue);
}
for(const id of tuneKeys)$(id).oninput=()=>{setTune(tuneValues());update()};
$('resetTune').onclick=()=>{setTune();update()};
const summary = r => boardName(r.voice)+' · '+(r.target==='desk'?r.mode.toUpperCase():'W8A8')+' · '+ui(labels[r.target])+tuneLabel(r.tune);
const size = {int8:5, w8a8:6, fp32:20};
const canvas = $('waveform'), brush = canvas.getContext('2d');
const waitState = $('health');
let lastError='', connected=null;
let renderStatus=()=>{};
function statusLine(render){
  renderStatus=()=>{$('boardStatus').textContent=render()};
  renderStatus();
}
function err(msg=''){
  lastError=msg;
  $('error').textContent=lang==='en'?(english[msg]||englishError(msg)):msg;
  $('error').hidden=!msg;
}
function updateHealth(ok){
  connected=ok;
  waitState.classList.toggle('ok',ok);
  waitState.textContent=ui(ok?'本机就绪':'服务未连接');
}
let installed=null;
async function health(){
  try{
    const response=await fetch('/api/health');
    const info=await response.json();
    updateHealth(response.ok&&info.service==='spx-live');
    if(info.voices){
      installed=info.voices;
      update();
    }
  }catch{updateHealth(false)}
}

function voiceButton(id){
  const i=voices.findIndex(v=>v[0]===id);
  const [,name,hi,mid,low]=voices[i],gradient='voice'+i;
  const b=document.createElement('button');
  b.dataset.voice=id;
  const curves = Array.from({length:9},(_,k)=>{
    const y=12+3*k;
    return '<path d="M-2 '+(y+3*i)+' C15 '+(y-29+i*4)+' 30 '+(y+25-i*7)+' 54 '+(y-9)+'" stroke="white" stroke-opacity="'+(.68-k*.057)+'" stroke-width="1.35" fill="none"/>';
  }).join('');
  b.innerHTML='<svg viewBox="0 0 48 48" class="orb" aria-hidden="true"><defs><radialGradient id="g'+gradient+'" cx=".23" cy=".07" r="1.05"><stop stop-color="'+hi+'"/><stop offset=".58" stop-color="'+mid+'"/><stop offset="1" stop-color="'+low+'"/></radialGradient></defs><rect width="48" height="48" fill="url(#g'+gradient+')"/><g transform="rotate('+(i%2?18:-21)+' 24 24)">'+curves+'</g></svg><span><strong>'+id+'</strong><small>'+name+'</small><small class="route"></small></span><svg class="tick" aria-hidden="true"><use href="#check"/></svg>';
  b.onclick=event=>selectCard(id,event.isTrusted);
  return b;
}
for(const id of order)$('voices').append(voiceButton(id));
function trackLabel(r){
  const match = r.target===state.target && r.voice===state.voice && (r.target!=='desk'||state.mode===r.mode) && r.text===$('text').value.trim()
    && tuneKeys.every(id=>r.tune[id]===Number($(id).value));
  return (match?'':chooseText('上次 · ','Last · '))+summary(r);
}
let actionVisible=true;
function syncQuickStop(){
  $('quickStop').hidden=actionVisible||!$('generate').classList.contains('stop');
}
new IntersectionObserver(([entry])=>{
  actionVisible=entry.intersectionRatio>=.8;
  syncQuickStop();
},{threshold:[.8]}).observe($('generate'));
function updateAction(){
  const usb=state.target!=='desk', board=state.target.toUpperCase();
  const active=Boolean(busy&&!busy.switching || audio.playing || audio.pending);
  const btn=$('generate'), shortcut=btn.querySelector('kbd');
  btn.disabled=active ? Boolean(busy?.stopping) :
    Boolean(busy || (!usb&&installed&&!installed[state.voice]) || !$('text').value.trim() || (usb&&(!$('ports').value||!supportsVoice(state.target,state.voice))));
  btn.classList.toggle('stop',active&&!busy?.stopping);
  syncQuickStop();
  btn.querySelector('span').textContent=ui(active ?
    (busy?.recovering?'设备重启中…':busy?.stopping?'正在停止…':'停止播放') :
    busy?.phase?chooseText('升级中…','Updating…'):busy?.switching?'切换音色…':usb?chooseText('在 '+board+' 上播放','Play on '+board):'合成并播放');
  shortcut.textContent=active?'Esc':'Ctrl ↵';
  shortcut.hidden=Boolean(busy?.stopping||(!active&&usb));
  if(!active&&usb)btn.removeAttribute('aria-keyshortcuts');
  else btn.setAttribute('aria-keyshortcuts',active?'Escape':'Control+Enter Meta+Enter');
  icon('generate',busy?.stopping||busy?.switching?'wave':active?'stop':'play');
}
function update(){
  if(state.target==='desk'&&installed){
    const first=order.find(id=>installed[id]);
    if(first&&!installed[state.voice])state.voice=first;
    const formats=installed[state.voice];
    if(formats&&!formats.includes(state.mode))state.mode=formats[0];
  }
  const {target,voice,mode}=state, usb=target!=='desk', board=target.toUpperCase();
  for(const el of all('[data-voice]')){
    const id=el.dataset.voice;
    const upgrade=canUpgrade(id);
    el.disabled=(!usb&&installed&&!installed[id])||Boolean(busy?.upgrade)||(upgrade?Boolean(busy):!supportsVoice(target,id));
    el.classList.toggle('upgradable',upgrade);
    if(upgrade)el.setAttribute('aria-describedby','s3Hint');
    else el.removeAttribute('aria-describedby');
    el.querySelector('small').textContent=voiceName(id);
    el.setAttribute('aria-pressed',id===voice);
    el.querySelector('.route').textContent=upgrade?chooseText('升级并切换','Upgrade & switch')
      :!supportsVoice(target,id)?chooseText('需升级固件','Upgrade needed'):ui(usb?labels[target]:'电脑播放');
  }
  for(const el of all('[data-mode]')){
    el.setAttribute('aria-pressed',el.dataset.mode===mode);
    el.disabled=Boolean(installed&&!installed[voice]?.includes(el.dataset.mode));
  }
  for(const el of all('[data-target]')){
    el.setAttribute('aria-pressed',el.dataset.target===target);
    el.disabled=Boolean(busy?.usb);
  }
  $('selectedVoice').innerHTML=voice+'<span> '+voiceName(voice)+'</span>';
  $('localSettings').hidden=usb;
  $('usbSettings').hidden=!usb;
  $('player').hidden=usb;
  $('boardResult').hidden=!usb;
  $('engineFooter').textContent=usb?'ESP32-'+board+chooseText(' · 板端流式合成',' · Streaming on device'):'SPX TTS Frontend Lite';
  const upload=busy?.stopping||pendingChoice?null:busy?.upload;
  $('p4Hint').hidden=target!=='p4'||Boolean(upload);
  $('s3Hint').hidden=target!=='s3'||Boolean(upload);
  const phase=target==='s3'&&busy?.phase;
  $('s3Hint').classList.toggle('upgradeHint',Boolean(phase||!s3Quad&&s3Upgradeable));
  $('s3Hint').textContent=phase?
    chooseText('请保持 USB 连接。完成后自动切换到 '+phase.voice+'，不会自动播放。','Keep USB connected. The board will switch to '+phase.voice+' without playing.'):
    s3Quad?
    chooseText('切换到 E01 或 TW02 时，通过 USB 载入音色。请保持连接。','Switching to E01 or TW02 loads the voice over USB. Keep the board connected.'):
    s3Upgradeable?
    chooseText('首次点击 E01 或 TW02 会先备份并校验整盘，再通过 USB 升级 S3 固件并切换音色。请勿拔线。','Click E01 or TW02 to back up and verify the full flash, then update S3 over USB and select the voice. Keep USB connected.'):
    chooseText('当前固件支持 K01 和 E06。另两个音色需升级 S3 固件。','This firmware supports K01 and E06. The other voices require a firmware update.');
  $('voiceProgress').hidden=!upload&&!phase;
  $('voiceProgress').setAttribute('aria-label',phase?chooseText('S3 固件升级进度','S3 update progress'):ui('音色载入进度'));
  if(usb){
    const confirmed=state.confirmed?.target===target && state.confirmed.device===$('ports').value && state.confirmed.voice===voice;
    const changing=busy?.switching||pendingChoice;
    const name=boardName(voice);
    $('usbNote').textContent=busy?.stopping ? chooseText('正在停止，设备就绪后可用 '+name+' 播放。','Stopping. Play '+name+' when ready.')
      : upload ? chooseText('正在将 '+voice+' 载入 '+board,'Loading '+voice+' onto '+board)+' · '+upload.percent+'%'
      : pendingChoice&&busy?.upload ? chooseText('已选 '+voice+'，待当前载入完成后切换。',voice+' will load after this transfer.')
      : changing ? chooseText('正在切换到 ','Switching to ')+name+'…'
      : busy?.usb ? chooseText('正在使用 '+name+'。按 Esc 可停止。','Using '+name+'. Press Esc to stop.')
      : confirmed ? chooseText(board+' 已确认 '+name+'，按播放即可试听。',board+' confirmed '+name+'. Press play to listen.')
      : chooseText('已选择 '+name+'，按播放后才会朗读。',name+' selected. Press play to listen.');
    $('usbNote').classList.toggle('confirmed',confirmed&&!busy);
    if(phase){
      const caption=upgradeLabel(phase);
      $('usbNote').textContent=caption;
      $('boardStatus').textContent=caption;
      $('boardMessage').textContent=$('s3Hint').textContent;
      if(Number.isFinite(phase.percent))$('voiceProgress').value=phase.percent;
      else $('voiceProgress').removeAttribute('value');
    }else if(busy?.stopping){
      $('boardStatus').textContent=ui(busy.recovering?'设备重新连接中':'正在停止');
      $('boardMessage').textContent=ui(busy.recovering?'已发出停播指令，设备重启约需 4 秒。可继续选择音色。':'正在取消本次播放和剩余重复。');
    }else if(upload){
      $('voiceProgress').value=upload.percent;
      $('boardStatus').textContent=chooseText('正在载入 ','Loading ')+voice+' · '+upload.percent+'%';
      $('boardMessage').textContent=chooseText('USB 传输 '+upload.size+'，请保持 '+board+' 连接。','USB transfer · '+upload.size+'. Keep '+board+' connected.');
    }else if(changing){
      $('boardMessage').textContent=chooseText('正在等待 '+board+' 确认 '+name+'…','Waiting for '+board+' to confirm '+name+'…');
    }else if(!busy&&!state.board&&$('error').hidden){
      $('boardMessage').textContent=chooseText('已选择 '+name+'。点击「在 '+board+' 上播放」即可通过板载扬声器试听。',name+' selected. Press “Play on '+board+'” to use the board speaker.');
    }
  }
  $('localNote').textContent=chooseText('已选择 '+boardName(voice)+'。按「合成并播放」试听。',boardName(voice)+' selected. Press “Synthesize & play” to listen.');
  if(!usb&&installed&&!installed[voice]){
    $('localNote').textContent=chooseText('请下载音色并构建本机程序。','Download a voice and build the CPU runtime first.');
  }
  $('size').textContent=size[mode]+' MB';
  const val=$('text').value;
  $('count').textContent=val.length+' / 240';
  const working=Boolean(busy);
  updateAction();
  if(!working && !usb && state.result)$('trackName').textContent=trackLabel(state.result);
  $('repeat').disabled=working;
  for(const el of all('#presets button,.exampleRow select,#randomExample,#restoreDraft,#clear'))el.disabled=working;
  picker.value=examplePool.includes(val)?val:'';
  scope.disabled=working||!scope.options.length;
  picker.disabled=working||!examplePool.length;
  $('randomExample').disabled=working||examplePool.length<2;
  $('restoreDraft').hidden=!draft||draft===val;
  lockTune();
  for(const field of ['refresh','ports','boardVolume'])$(field).disabled=Boolean(busy?.usb);
  const ready=Boolean(state.result?.pcm && !working);
  $('playPause').disabled=!ready;
  $('download').disabled=!ready;
  $('showHistory').disabled=working;
  $('badge').hidden=!state.saved.length;
  $('badge').textContent=state.saved.length;
}

// Apply every click immediately. While USB is in use, only the newest
// selection may run next. No voice change ever queues a play request.
let portsReady=Promise.resolve();
function selectCard(id,trusted){
  if(busy?.upgrade)return;
  // Only an explicit click on a card labeled “Upgrade & switch” may start a write.
  // Never queue an upgrade behind another request or infer it from a URL.
  if(canUpgrade(id)){
    const device=$('ports').value;
    if(!trusted||busy||!device)return;
    choose('s3',id);
    applyChoice(device);
    return;
  }
  if(!supportsVoice(state.target,id)||busy?.usb&&state.voice===id)return;
  pendingChoice=true;
  choose(state.preferred,id);
  if(busy?.usb){
    if(!busy.switching)stopPlayback();
    return;
  }
  applyChoice();
}
function finishJob(job){
  if(busy!==job)return;
  busy=null;
  if(pendingChoice)applyChoice();
  else update();
}
async function applyChoice(upgradeDevice=null){
  pendingChoice=false;
  const {target,voice:id}=state;
  if(target==='desk'){update();return}
  const job={usb:true,target,switching:true,controller:new AbortController()};
  if(upgradeDevice){
    job.upgrade=true;
    job.phase={phase:'check',voice:id};
  }
  busy=job;
  statusLine(()=>ui('切换音色中'));
  update();
  try{
    await portsReady;
    if(pendingChoice||busy!==job)return;
    const device=$('ports').value;
    if(!device)throw new Error('请选择设备串口，再点音色。');
    if(upgradeDevice&&(device!==upgradeDevice||!canUpgrade(id)))throw new Error('设备没有确认所选音色，请重试。');
    const response=await post(upgradeDevice?'s3-upgrade':'voice',{device,voice:id},job);
    const data=await voiceSelection(response,id,job);
    if(pendingChoice)return;
    if(data.board!==target||data.voice!==id||!Number.isFinite(data.switch_ms)||data.switch_ms<0)
      throw new Error('设备没有确认所选音色，请重试。');
    if(upgradeDevice&&typeof data.uploaded!=='boolean')throw new Error('设备没有确认所选音色，请重试。');
    if(target==='s3')s3Quad=typeof data.uploaded==='boolean';
    state.confirmed={device,target,voice:id};
    statusLine(()=>ui('音色已就绪'));
    err();
  }catch(error){
    if(pendingChoice)return;
    if(upgradeDevice&&!s3Quad)choose('s3',state.boardVoice);
    statusLine(()=>ui('未确认切换'));
    $('boardMessage').textContent=chooseText('未切换到 '+id+'。播放前会重新核验设备音色。','Could not confirm '+id+'. The board will check again before playback.');
    err(error.message||'切换失败，请检查设备。');
    if(upgradeDevice){
      job.phase=null;
      // A disconnected response does not imply that flashing stopped.
      devices();
    }
  }finally{finishJob(job)}
}
function choose(preferred,voice=state.voice){
  resumeVoice=null;
  cancelJob();
  stop();
  err();
  const oldTarget=state.target;
  state.confirmed=null;
  state.preferred=preferred;
  state.voice=voice;
  state.target=preferred;
  const url=new URL(location.href);
  for(const key of Object.keys(labels))url.searchParams.delete(key);
  url.searchParams.set(preferred,voice);
  history.replaceState(null,'',url);
  state.board=null;
  statusLine(()=>ui('等待播放'));
  $('boardReport').hidden=$('streamSummary').hidden=true;
  $('boardResult').classList.remove('sending');
  $('boardResult').querySelector('.notice')?.remove();
  if(state.target==='desk'){
    showLocal(state.result?.voice===voice?state.result:null);
  }else{
    if(builtIn.includes(voice))state.boardVoice=voice;
    if(oldTarget!==state.target)devices();
  }
  update();
}
function changeTarget(target){
  if(busy?.usb||target===state.target)return;
  const voice=supportsVoice(target,state.voice)?state.voice:state.boardVoice;
  choose(target,voice);
  if(target!=='desk')applyChoice();
}
for(const b of all('[data-target]'))b.onclick=()=>changeTarget(b.dataset.target);
for(const b of all('[data-mode]'))b.onclick=()=>{state.mode=b.dataset.mode;update()};
const scope=$('exampleScope'),picker=$('examplePicker'),field=$('text');
const groupNames = new Map([
  ['Everyday','日常对话'], ['Long reads','生活长句'], ['Children','童声故事'],
  ['Announcements','场景播报'], ['Mixed','中英混读'], ['English','英文']
]);
const recommended=[];
let followExample=true;
function defaultExample(){
  const group=lang==='en'?'英文':'日常对话';
  const entry=recommended.find(([label])=>label===group) || recommended[0];
  if(!entry)return;
  scope.value=lang==='en'?entry[0]:'all';
  setExampleScope();
  field.value=entry[1][0][1];
  field.scrollTop=0;
}
async function loadExamples(){
  let initial;
  try {
    const response=await fetch('/sentences.jsonl');
    if(!response.ok)throw Error();
    const rows=(await response.text()).trim().split(/\r?\n/).map(line=>JSON.parse(line));
    for(const [key,label] of groupNames){
      const matching=rows.filter(r=>r.group===key);
      if(matching.length)recommended.push([label,matching.map(r=>[r.title_zh||r.title,r.text]),matching.map(r=>r.title_en||r.title)]);
    }
    initial=rows.find(r=>r.out==='samples/'+query.get('sample')+'.wav');
  } catch {
    err('精选例句暂时无法载入，请刷新页面或直接输入文字。');
  }
  examplesReady=true;
  renderExamples();
  if(followExample&&!edited&&!busy&&!field.value&&!state.result){
    if(initial)showExample(initial.text);
    else defaultExample();
  }
  update();
}
let examplesReady=false, draft='',edited=false,examplePool=[],remainingExamples=[];
function renderExamples(){
  if(!examplesReady)return;
  const previous=scope.value;
  scope.replaceChildren();
  $('presets').replaceChildren();
  const count=recommended.reduce((n,[,rows])=>n+rows.length,0);
  if(count)scope.add(new Option(chooseText('精选试听 '+count+' 条','Featured ('+count+')'),'all'));
  for(const [label,rows] of recommended){
    scope.add(new Option(ui(label)+chooseText(' '+rows.length+' 条',' ('+rows.length+')'),label));
    const button=document.createElement('button');
    button.textContent=ui(label);
    button.title=chooseText('点击切换到'+label+'，再点可换下一条','Select '+ui(label)+'. Click again for the next passage.');
    button.onclick=()=>{
      scope.value=label;
      setExampleScope();
      const index=rows.findIndex(([,text])=>text===field.value);
      showExample(rows[(index+1)%rows.length][1]);
    };
    $('presets').append(button);
  }
  if(previous)scope.value=previous;
  setExampleScope(true);
}
function showExample(text){
  followExample=false;
  if(edited&&field.value.trim())draft=field.value;
  edited=false;
  field.value=text;
  field.scrollTop=0;
  update();err();
}
function setExampleScope(keepOrder=false){
  picker.replaceChildren(new Option(ui('选择例句…'),''));
  picker.options[0].disabled=true;
  examplePool=[];
  for(const [label,rows,titles] of recommended){
    if(scope.value!=='all'&&scope.value!==label)continue;
    const group=document.createElement('optgroup');
    group.label=ui(label);
    for(const [i,[name,text]] of rows.entries()){
      group.append(new Option(chooseText(name,titles[i]||name),text));
      examplePool.push(text);
    }
    picker.append(group);
  }
  if(!keepOrder)remainingExamples=[];
  if(!scope.selectedOptions.length)return;
  $('randomExample').title=chooseText('从'+scope.selectedOptions[0].textContent+'中随机抽取，一轮内不重复','Shuffle without repeating in '+scope.selectedOptions[0].textContent);
}
scope.onchange=()=>{followExample=false;setExampleScope();update()};
picker.onchange=()=>showExample(picker.value);
$('randomExample').onclick=()=>{
  const current=field.value.trim();
  if(!remainingExamples.some(s=>s!==current))remainingExamples=examplePool.slice();
  const choices=remainingExamples.filter(s=>s!==current);
  const next=choices[Math.floor(Math.random()*choices.length)];
  remainingExamples.splice(remainingExamples.indexOf(next),1);
  showExample(next);
};
$('clear').onclick=()=>{showExample('');field.focus()};
$('restoreDraft').onclick=()=>{showExample(draft);edited=true;field.focus()};
field.oninput=()=>{followExample=false;edited=true;update();err()};
$('text').onkeydown=e=>{
  if(e.key==='Enter'&&(e.ctrlKey||e.metaKey)&&!e.isComposing&&!e.repeat&&state.target==='desk'){
    e.preventDefault();$('generate').click();
  }
};
let discovery=0,portMessage='';
function portLabel(){
  const board=state.target.toUpperCase();
  return portMessage==='empty'?chooseText('未发现 '+board+' 设备','No '+board+' found'):ui(portMessage);
}
function portPlaceholder(message){
  portMessage=message;
  return new Option(portLabel(),'');
}
function readCapabilities(){
  if(state.target!=='s3')return;
  const selected=s3Ports.find(row=>row.id===$('ports').value);
  s3Quad=selected?.quad===true;
  s3Upgradeable=selected?.upgradeable===true&&!s3Quad;
  if(s3Quad&&resumeVoice)state.voice=resumeVoice;
  else if(!supportsVoice('s3',state.voice))state.voice=state.boardVoice;
  if(selected)resumeVoice=null;
}
function devices(){
  state.confirmed=null;
  portsReady=discoverPorts();
}
async function discoverPorts(){
  const target=state.target;
  if(target==='desk')return;
  const seq=++discovery, menu=$('ports');
  if(target==='s3')s3Upgradeable=false;
  if(!busy?.watching)menu.replaceChildren(portPlaceholder('正在查找本机设备…'));
  update();
  try{
    const res=await fetch('/api/devices');
    if(!res.ok)throw new Error();
    const data=await res.json();
    if(seq!==discovery||target!==state.target)return;
    // On reload, observe the server's existing job without resubmitting it.
    const event=data.s3Update;
    if(target==='s3'&&['E01','TW02'].includes(event?.voice)&&['upgrade','loading','upload'].includes(event.stage)){
      busy={usb:true,switching:true,upgrade:true,watching:true};
      pendingChoice=false;
      resumeVoice=state.voice=event.voice;
      if(event.stage==='upload')uploadProgress(event,event.voice,busy);
      else {
        busy.phase=event.stage==='upgrade'?event:{phase:'ready',voice:event.voice};
        update();
      }
      setTimeout(devices,1200);
      return;
    }
    if(busy?.watching){
      busy=null;
      statusLine(()=>ui('等待播放'));
    }
    const matches=data.devices.filter(d=>d.board===target);
    if(target==='s3')s3Ports=matches;
    menu.replaceChildren();
    if(!matches.length)menu.add(portPlaceholder('empty'));
    else {
      if(matches.length>1)menu.add(portPlaceholder('请选择目标设备'));
      for(const {label,id} of matches)menu.add(new Option(label,id));
      if(matches.some(d=>d.id===state.ports[target]))menu.value=state.ports[target];
    }
    readCapabilities();
  }catch{
    if(seq!==discovery||target!==state.target)return;
    menu.replaceChildren(portPlaceholder('刷新失败，请检查本机服务'));
    if(busy?.watching)setTimeout(devices,2000);
  }
  update();
}
$('refresh').onclick=()=>{err();devices()};
$('ports').onchange=()=>{state.confirmed=null;state.ports[state.target]=$('ports').value;readCapabilities();err();update()};
function volumes(){
  const v=Number($('volume').value);
  $('volumeValue').textContent=v+'%';
  $('volume').style.setProperty('--pct',v+'%');
  $('boardVolume').style.setProperty('--pct',$('boardVolume').value+'%');
  $('volValue').textContent=$('boardVolume').value+'%';
  if(audio.gains)audio.gains.gain.setTargetAtTime(v/100,audio.ctx.currentTime,.008);
  icon('muteAudio',v?'i-volume':'mute');
  $('muteAudio').setAttribute('aria-label',ui(v?'静音':'取消静音'));
}
let previous=Number($('volume').defaultValue);
$('muteAudio').onclick=()=>{
  if(Number($('volume').value)){previous=$('volume').value;$('volume').value=0}
  else $('volume').value=previous;
  volumes();
};
$('volume').oninput=$('boardVolume').oninput=volumes;

// Play samples as they arrive. Adjacent chunks share a single audio clock.
async function activate(){
  if(!audio.ctx){
    audio.ctx=new AudioContext({sampleRate:rate});
    audio.gains=audio.ctx.createGain(); audio.gains.connect(audio.ctx.destination);
    audio.gains.gain.value=Number($('volume').value)/100;
  }
  if(audio.ctx.state!=='running')await audio.ctx.resume();
  if(audio.ctx.state!=='running')throw new Error('浏览器阻止了声音播放，请再点一次播放。');
}
function queue(pcm){
  const a=audio, ctx=a.ctx;
  const buffer=ctx.createBuffer(1,pcm.length,rate);
  const f=buffer.getChannelData(0);
  for(let i=0;i<pcm.length;i++)f[i]=pcm[i]/32768;
  const src=ctx.createBufferSource();
  src.buffer=buffer;src.connect(a.gains);
  const at=Math.max(a.end,ctx.currentTime+(a.end?0:.034));
  if(!a.begin)a.begin=at;
  src.start(at);
  a.end=at+buffer.duration;
  a.nodes.add(src);
  src.onended=()=>a.nodes.delete(src);
  if(!a.playing){a.playing=true;audio.paused=false;setPlaying(true);animate()}
}
function setPlaying(yes){
  lockTune();updateAction();
  icon('playPause',yes?'pause':'play');
  $('playPause').setAttribute('aria-label',ui(yes?'暂停播放':'播放音频'));
}
function stop(reset=true){
  ++audioRevision;audio.pending=false;
  cancelAnimationFrame(audio.frame);
  for(const s of audio.nodes){try{s.stop()}catch{}s.disconnect()}
  audio.nodes.clear();
  Object.assign(audio,{playing:false,paused:false,begin:0,end:0,lengths:[]});
  if(reset)audio.cursor=0;
  setPlaying(false);paint(0);
}
async function replay(from=0){
  const track=state.result;
  if(!track||busy)return;
  stop();
  const revision=audioRevision;
  audio.pending=true;updateAction();
  try{await activate()}
  finally{if(revision===audioRevision){audio.pending=false;updateAction()}}
  if(revision!==audioRevision||state.result!==track||busy)return;
  from=Math.max(0,Math.min(track.pcm.length-1,Math.floor(from*rate)));
  audio.cursor=from/rate;
  audio.lengths=[track.duration];
  queue(track.pcm.subarray(from));
  audio.begin-=from/rate;
}
$('playPause').onclick=async()=>{
  const revision=audioRevision;
  try{
    if(audio.playing){
      if(audio.paused){await activate();if(revision!==audioRevision)return;audio.paused=false;setPlaying(true);animate()}
      else{await audio.ctx.suspend();if(revision!==audioRevision)return;audio.paused=true;setPlaying(false);cancelAnimationFrame(audio.frame)}
    }else await replay(audio.cursor);
  }catch{err('播放失败，请检查浏览器的声音权限。')}
};
function animate(){
  if(!audio.playing || audio.paused)return;
  let pos=Math.max(0,audio.ctx.currentTime-audio.begin);
  let take=0;
  while(take<audio.lengths.length-1 && pos>=audio.lengths[take])pos-=audio.lengths[take++];
  if(!busy && audio.ctx.currentTime>=audio.end){
    const duration=state.result?.duration||0;
    stop();paint(duration);
    if(state.result)$('trackName').textContent=trackLabel(state.result);
    return;
  }
  if(!busy&&audio.lengths.length>1&&state.result)$('trackName').textContent=summary(state.result)+' · '+(take+1)+'/3';
  if(!scrubbing)paint(pos);
  audio.frame=requestAnimationFrame(animate);
}

const clock=t=>Math.floor(t/60)+':'+(t%60).toFixed(1).padStart(4,'0');
let points=[], duration=0, lastPos=0;
function waveform(pcm,seconds){
  const w=canvas.clientWidth, h=canvas.clientHeight;
  if(!w||!h)return;
  const dpr=window.devicePixelRatio||1;
  canvas.width=Math.round(w*dpr);canvas.height=Math.round(h*dpr);
  brush.setTransform(dpr,0,0,dpr,0,0);
  duration=seconds;points=[];
  const n=Math.max(1,Math.floor(w/(w<400?3.25:4.2)));
  let peak=1;
  for(let i=0;i<n;i++){
    let amp=0;
    if(pcm){
      const start=Math.floor(i*pcm.length/n),end=Math.floor((i+1)*pcm.length/n);
      for(let k=start;k<end;k++)amp=Math.max(amp,Math.abs(pcm[k]));
    }
    peak=Math.max(peak,amp);points.push(amp)
  }
  points=points.map(v=>Math.max(2,(h-6)*Math.pow(v/peak,.72)));
  $('total').textContent=clock(duration);
  paint(0)
}
function paint(t){
  const w=canvas.clientWidth,h=canvas.clientHeight;
  if(!w)return;
  lastPos=Math.max(0,Math.min(t,duration));
  const progress=duration?lastPos/duration:0;
  brush.clearRect(0,0,w,h);
  brush.lineWidth=w<400?2:2.8;brush.lineCap='round';
  const sw=w/points.length;
  for(let i=0;i<points.length;i++){
    const x=(i+.5)*sw, v=points[i];
    brush.strokeStyle=!duration?'#cbdafa':x<w*progress?'#164be8':progress>0?'#9cbcff':'#548aff';
    brush.beginPath();brush.moveTo(x,h/2-v/2);brush.lineTo(x,h/2+v/2);brush.stroke();
  }
  $('current').textContent=clock(lastPos);
  canvas.setAttribute('aria-valuenow',String(Math.round(progress*100)));
}
function seek(sec){
  if(busy||!state.result)return;
  sec=Math.max(0,Math.min(sec,duration));
  if(audio.playing&&!audio.paused){replay(sec).catch(()=>err('无法定位播放，请重试。'));return}
  stop();audio.cursor=sec===duration?0:sec;paint(sec)
}
let scrubbing=false;
canvas.onlostpointercapture=()=>{scrubbing=false};
function scrubTime(e){
  const rect=canvas.getBoundingClientRect();
  return Math.max(0,Math.min(duration,duration*(e.clientX-rect.left)/rect.width));
}
canvas.onpointerdown=e=>{
  if(!busy&&state.result&&e.button===0){
    scrubbing=true; canvas.setPointerCapture(e.pointerId);
    paint(scrubTime(e));
  }
};
canvas.onpointermove=e=>{if(canvas.hasPointerCapture(e.pointerId))paint(scrubTime(e))};
canvas.onpointerup=e=>{
  if(canvas.hasPointerCapture(e.pointerId)){
    canvas.releasePointerCapture(e.pointerId);seek(scrubTime(e))
  }
};
canvas.onkeydown=e=>{
  if(['ArrowRight','ArrowLeft'].includes(e.key)){e.preventDefault();seek(lastPos+(e.key==='ArrowRight'?1:-1))}
};
new ResizeObserver(()=>{
  if(canvas.clientWidth&&!busy){
    const pos=lastPos;
    waveform(state.result?.pcm,state.result?.duration||0);paint(pos)
  }
}).observe(canvas);

function metric(caption, value, unit='', tip=''){
  const box=document.createElement('div');
  box.className='metric'+(caption==='PCM CRC32'?' crc':'');
  if(tip)box.title=ui(tip);
  const strong=document.createElement('strong'), suffix=document.createElement('small');
  suffix.textContent=unit;
  strong.append(value??'–',suffix);
  box.append(ui(caption),strong);
  return box;
}
function report(id, runs, usb){
  const holder=$(id),r=runs?.[0];
  holder.replaceChildren(
    metric(usb?'开播时间':'首包耗时',r?.first_ms.toFixed(1),' ms',usb?'从收到请求到板端首个音频 DMA 包':'从服务开始处理文本到第一个 PCM 数据包，不含浏览器缓冲和声卡延迟'),
    metric('生成倍速',r?.speed.toFixed(2),'×','音频时长除以合成耗时'),
    metric('音频时长',r?.duration.toFixed(2),' s'),
  );
  if(usb){
    holder.prepend(metric('首段音频',r.first_pcm_ms.toFixed(1),' ms','从板端开始处理请求到生成首段 PCM'));
    holder.insertBefore(metric('整句生成',(r.stream_ms??r.generation_ms).toFixed(1),' ms','从板端开始处理文本至生成最后一个音频块，包括前端和队列等待'),holder.children[2]);
    holder.append(metric('断流采样',r.gaps.toString()));
  }
  holder.append(metric('PCM CRC32',r?.crc.toUpperCase(),'','同一配置重复试听时可对照音频校验值'));
  const prev=holder.parentElement.querySelector('.notice');
  if(prev)prev.remove();
  if(!r)return;
  const gaps=runs.reduce((sum,x)=>sum+(x.gaps||0),0);
  if(runs.length===1&&!gaps)return;
  const note=document.createElement('div');
  const same=runs.every(x=>x.crc===r.crc&&x.duration===r.duration);
  note.className='notice'+(same&&!gaps?' good':'');
  const lines=[];
  if(runs.length>1){
    lines.push(ui(same?'3 次采样数与波形校验值一致':'3 次输出不一致，请对照下方结果'));
    if(usb||!same)runs.forEach((x,i)=>lines.push(chooseText('第 '+(i+1)+' 次　','Run '+(i+1)+'　')+x.first_ms.toFixed(1)+' ms　'+x.speed.toFixed(2)+'×　'+x.duration.toFixed(3)+' s　'+x.crc.toUpperCase()+(usb?chooseText('　断流 '+x.gaps+' 采样','　Gap samples '+x.gaps):'')));
  }
  if(gaps)lines.push(chooseText('检测到断流，共 '+gaps+' 个采样。','Missing samples · '+gaps));
  note.textContent=lines.join('\n');
  holder.after(note);
}
function showLocal(r){
  state.result=r;
  $('trackName').textContent=r?summary(r):boardName(state.voice)+chooseText(' · 等待合成',' · Ready');
  waveform(r?.pcm,r?.duration||0);
  report('localReport',r?.runs,false);
  update();
}
function showBoard(r){
  state.board=r;
  statusLine(()=>chooseText('播放完成 · ','Finished · ')+summary(r));
  $('boardResult').classList.remove('sending');
  $('boardMessage').textContent=r.text;
  $('boardReport').hidden=false;
  report('boardReport',r.runs,true);
  const first=r.runs[0], end=first.stream_ms??first.generation_ms;
  const lead=end-first.first_ms;
  const details=[ui(r.runs.length>1?'首轮':'本次')];
  const hasPitch=first.f0_hz>0&&Number.isFinite(first.spread_cents);
  if(hasPitch)details.push(chooseText('预测基频 ','Pitch ')+first.f0_hz.toFixed(1)+' Hz',chooseText('起伏 ','Variation ')+first.spread_cents+chooseText(' 音分',' cents'));
  $('streamSummary').title=hasPitch?ui('模型有声帧的基频几何均值和音高标准差，来自板端预测。'):'';
  if(r.switchMs>0)details.push(chooseText('载入音色 ','Voice load ')+r.switchMs.toFixed(0)+chooseText(' ms（开播时间另计）',' ms (excluded from playback delay)'));
  details.push(chooseText('纯合成耗时 ','Synthesis ')+first.generation_ms.toFixed(1)+' ms');
  if(first.stream_ms!=null)details.push(lead>0?chooseText('在整句生成完毕前 '+lead.toFixed(1)+' ms 开播','Playback started '+lead.toFixed(1)+' ms before synthesis finished'):ui('首帧播放时已完成整句合成'));
  $('streamSummary').textContent=details.join(' · ');
  $('streamSummary').hidden=false;
}

async function post(path,data,job){
  let res;
  try{
    const headers={'Content-Type':'application/json','X-SPX-Client':'local',
      'Accept':path==='stop'?'application/json':'application/x-ndjson'};
    if(path==='board')headers['X-SPX-Playback']='interruptible';
    res=await fetch('/api/'+path,{method:'POST',headers,
      body:JSON.stringify(data),signal:job.controller.signal});
  }catch(e){
    if(e.name==='AbortError')throw e;
    health();throw new Error('连接已中断，请检查本机服务。')
  }
  if(!res.ok){
    if(path==='stop'&&res.status===404)return res;
    const info=await res.json().catch(()=>({}));
    throw new Error(info.error||'请求失败，请刷新重试。');
  }
  updateHealth(true);
  return res;
}
function decodePCM(s){
  const bytes=atob(s);
  if(bytes.length%2)throw new Error('音频数据不完整。');
  const samples=new Int16Array(bytes.length/2);
  for(let i=0;i<samples.length;i++)samples[i]=bytes.charCodeAt(i*2)|(bytes.charCodeAt(i*2+1)<<8);
  return samples;
}
function join(chunks,n){
  const pcm=new Int16Array(n);let pos=0;
  for(const part of chunks){pcm.set(part,pos);pos+=part.length}
  return pcm;
}
async function localRun(r,job,index){
  const response=await post('stream',{text:r.text,voice:r.voice,mode:r.mode,...r.tune},job);
  const stream=response.body.getReader(), decoder=new TextDecoder();
  let text='', n=0, first, last, lastPaint=0;
  const chunks=[];
  while(true){
    const packet=await stream.read();
    if(job!==busy)throw new DOMException('取消','AbortError');
    if(packet.done)break;
    text+=decoder.decode(packet.value,{stream:true});
    const rows=text.split('\n');text=rows.pop();
    for(const row of rows){
      if(!row)continue;
      const item=JSON.parse(row);
      if(item.error)throw new Error(item.error);
      if(item.pcm){
        const part=decodePCM(item.pcm);
        if(!index)chunks.push(part);
        n+=part.length;
        if(first===undefined)first=item.first_ms;
        if(!job.preview)queue(part);
      }else last=item;
    }
    if(!index&&n&&performance.now()-lastPaint>=95){
      waveform(join(chunks,n),n/rate);lastPaint=performance.now();
    }
  }
  if(!n||last?.samples!==n||!last.crc||!Number.isFinite(first))throw new Error('音频接收不完整，请再试一次。');
  if(!index){r.pcm=join(chunks,n);r.duration=n/rate;waveform(r.pcm,r.duration)}
  audio.lengths.push(n/rate);
  return {duration:n/rate,speed:last.speed,crc:last.crc,first_ms:first};
}

function cancelJob(){
  if(!busy||busy.usb)return;
  busy.controller.abort();
  busy=null;
  stop();
  showLocal(state.result);
}
// Keep the board stream open until the firmware has confirmed the stop.
// A stop clicked before the first packet is sent as soon as its ID arrives.
async function sendStop(job){
  if(!job.playback||job.stopSent)return;
  job.stopSent=true;
  try{await post('stop',{playback:job.playback},job)}
  catch(e){
    if(job!==busy||job.recovering)return;
    job.stopSent=job.stopping=false;
    err(e.message||'未能停止，请再点一次。');
    statusLine(()=>ui('停播未确认'));
    update();
  }
}
function stopPlayback(){
  if(busy?.usb){
    if(busy.switching||busy.stopping)return;
    busy.stopping=true;
    update();
    sendStop(busy);
  }else{
    if(busy)cancelJob();
    else stop();
    update();
  }
}
document.addEventListener('keydown',e=>{
  if(e.key==='Escape'&&!e.repeat&&!e.isComposing&&
     (busy&&!busy.switching||audio.playing||audio.pending)){
    e.preventDefault();
    if($('historyDialog').open)$('historyDialog').close();
    stopPlayback();
  }
});
async function* deviceEvents(response){
  const reader=response.body.getReader(), decoder=new TextDecoder();
  let text='';
  while(true){
    const {value,done}=await reader.read();
    text+=decoder.decode(value,{stream:!done});
    const lines=text.split('\n');
    if(!done)text=lines.pop();
    for(const line of lines){
      if(!line.trim())continue;
      const event=JSON.parse(line);
      if(event.error)throw new Error(event.error);
      yield event;
    }
    if(done)return;
  }
}
function uploadProgress({voice,received,total},id,job){
  if(job!==busy||pendingChoice||job.stopping)return;
  if(voice!==id||state.target==='desk'||!Number.isSafeInteger(received)||!Number.isSafeInteger(total)
    ||total<=0||received<0||received>total)throw new Error('设备返回的音色传输进度有误。');
  const percent=Math.floor(100*received/total);
  if(percent===job.upload?.percent)return;
  job.upload={percent,size:(received/1e6).toFixed(1)+' / '+(total/1e6).toFixed(1)+' MB'};
  update();
}
async function voiceSelection(response,id,job){
  if(!response.headers.get('content-type')?.includes('application/x-ndjson'))return response.json();
  let selected;
  for await(const event of deviceEvents(response)){
    if(pendingChoice)continue;
    if(event.voice!==id)throw new Error('请求音色和正在载入的板端音色不一致。');
    if(event.stage==='upgrade'){
      if(!job.upgrade||job.target!=='s3')throw new Error('设备返回的音色传输进度有误。');
      job.phase=event;
      if(event.phase==='ready')s3Quad=true;
      update();
      continue;
    }
    if(job.upgrade)job.phase=null;
    if(event.stage==='upload')uploadProgress(event,id,job);
    if(event.stage==='selected')selected=event;
  }
  if(!selected&&!pendingChoice)throw new Error('未收到板载音色确认，请重试。');
  return selected;
}
async function boardEvents(response,r,n,job){
  for await(const event of deviceEvents(response)){
    if(event.stage==='started'){
      job.playback=event.playback;
      if(job.stopping)sendStop(job);
      continue;
    }
    if(event.stage==='stopping'){
      job.stopping=true;
      job.recovering=!event.native;
      $('boardResult').classList.remove('sending');
      update();
      continue;
    }
    if(event.stage==='stopped'){job.stopped=true;continue}
    if(job.stopping){
      if(event.stage==='done')job.stopped=true;
      continue;
    }
    if(event.stage==='upload'){
      uploadProgress(event,r.voice,job);
      continue;
    }
    if(event.stage==='loading'){
      if(event.voice!==r.voice)throw new Error('请求音色和正在载入的板端音色不一致。');
      statusLine(()=>chooseText('正在载入 ','Loading ')+r.voice);
      $('boardResult').classList.add('sending');
      update();
      continue;
    }
    if(event.stage==='ready'){
      if(r.target==='s3'&&event.board===r.target&&event.voice===r.voice) s3Quad=event.firmware==='quad';
      const compatible=event.firmware==='quad'&&(r.target==='p4'||r.target==='s3'&&s3Quad)||event.firmware==='dual'&&builtIn.includes(r.voice);
      if(!compatible||event.voice!==r.voice||event.board!==r.target)throw new Error('设备未确认所选的 W8A8 音色。');
      job.upload=null;
      r.firmware=event.firmware;
      r.switchMs=event.switch_ms;
      continue;
    }
    if(!r.firmware)throw new Error('尚未收到板端的音色确认。');
    if(event.stage==='done'){r.runs=event.runs;continue}
    if(event.stage==='sent'||event.stage==='playing'){
      statusLine(()=>r.target.toUpperCase()+(event.stage==='playing'?chooseText(' 正在播放',' playing'):chooseText(' 正在合成',' synthesizing'))+(n>1?' '+event.take+'/'+n:'')+' · '+boardName(r.voice));
      $('boardMessage').textContent=r.text;
      $('boardResult').classList.add('sending');
      update();
    }
  }
  if(job.stopping){
    if(!job.stopped&&!r.runs)throw new Error('未收到设备停止确认，请检查连接。');
    job.stopped=true;
    return;
  }
  if(!r.firmware||!Array.isArray(r.runs)||r.runs.length!==n)throw new Error('未收到板端完整播放结果。');
  if(r.runs.some(x=>x.voice!==r.voice))throw new Error('板端返回的音色与请求不一致。');
}

async function run(preview=false){
  if(busy?.upgrade)return;
  if(busy||audio.playing||audio.pending){stopPlayback();return}
  const usb=state.target!=='desk';
  const n=preview||!$('repeat').checked?1:3;
  const r={text:$('text').value.trim(), voice:state.voice, target:state.target,
    mode:usb?'w8a8':state.mode, tune:tuneValues(), runs:[]};
  if(!r.text||usb&&preview)return;
  followExample=false;
  const job={controller:new AbortController(),usb,preview};
  busy=job;
  stop();err();update();
  try{
    if(usb){
      if(!supportsVoice(r.target,r.voice))throw new Error('请选择设备支持的音色。');
      statusLine(()=>chooseText('正在连接 · ','Connecting · ')+boardName(r.voice));
      $('streamSummary').hidden=true;
      $('boardMessage').textContent=r.text;
      $('boardReport').hidden=true;
      $('boardResult').querySelector('.notice')?.remove();
      const response=await post('board',{text:r.text,voice:r.voice,device:$('ports').value,volume:+$('boardVolume').value,repeat:n,...r.tune},job);
      await boardEvents(response,r,n,job);
      if(job.stopped||pendingChoice){
        state.board=null;
        state.confirmed=null;
        $('boardResult').classList.remove('sending');
        statusLine(()=>ui('已停止播放'));
        return;
      }
      state.confirmed={target:r.target,voice:r.voice,device:$('ports').value};
      showBoard(r);
    }else{
      job.track=()=>ui(preview?'正在生成示例…':'正在合成…');
      $('trackName').textContent=job.track();
      waveform(null,0);report('localReport',null,false);
      if(!preview)await activate();
      for(let i=0;i<n;i++){
        if(busy!==job)return;
        job.track=()=>summary(r)+(n>1?chooseText(' · 校验 ',' · Check ')+(i+1)+'/3':'');
        $('trackName').textContent=job.track();
        r.runs.push(await localRun(r,job,i));
      }
      if(busy!==job)return;
      showLocal(r);
    }
    if(!preview){state.saved.unshift(r);state.saved.length=Math.min(state.saved.length,8)}
  }catch(e){
    if(busy!==job)return;
    stop();
    if(usb){
      state.confirmed=null;
      state.board=null;
      $('boardResult').classList.remove('sending');
      statusLine(()=>ui(job.stopping?'停播未确认':'未确认播放'));
      $('boardMessage').textContent=chooseText('请确认 '+r.target.toUpperCase()+' 已刷入配套的 W8A8 固件，且串口未被其他程序占用。','Check the '+r.target.toUpperCase()+' firmware and close other serial monitors.');
    }else showLocal(state.result);
    err(e instanceof TypeError?'数据流中断，请重新合成。':e.message||'未能完成试听。');
  }finally{
    finishJob(job);
  }
}
$('generate').onclick=()=>run();
$('quickStop').onclick=stopPlayback;

$('download').onclick=()=>{
  const r=state.result;if(!r?.pcm)return;
  const header=new DataView(new ArrayBuffer(44));
  const write=(pos,txt)=>Array.from(txt).forEach((s,i)=>header.setUint8(pos+i,s.charCodeAt(0)));
  const u32=(p,v)=>header.setUint32(p,v,true),u16=(p,v)=>header.setUint16(p,v,true);
  write(0,'RIFF');u32(4,36+r.pcm.byteLength);write(8,'WAVEfmt ');u32(16,16);u16(20,1);u16(22,1);
  u32(24,rate);u32(28,rate*2);u16(32,2);u16(34,16);write(36,'data');u32(40,r.pcm.byteLength);
  const url=URL.createObjectURL(new Blob([header.buffer,r.pcm],{type:'audio/wav'}));
  const a=document.createElement('a');
  a.href=url;a.download='SPX-'+r.voice+'-'+r.mode+'-'+r.runs[0].crc+'.wav';
  a.click();setTimeout(()=>URL.revokeObjectURL(url),30000);
};
$('showHistory').onclick=()=>{
  const list=$('historyList');list.replaceChildren();
  if(!state.saved.length){
    const p=document.createElement('p');p.textContent=ui('还没有试听记录');list.append(p)
  }
  for(const r of state.saved){
    const b=document.createElement('button'),span=document.createElement('span'),s=document.createElement('small');
    s.textContent=summary(r)+' · '+r.runs[0].duration.toFixed(2)+' s';
    span.append(s,r.text);
    b.innerHTML='<svg aria-hidden="true"><use href="'+(r.pcm?'#play':'#history')+'"/></svg>';
    b.prepend(span);
    b.onclick=()=>{
      $('historyDialog').close();
      choose(r.target,r.voice);
      showExample(r.text);
      setTune(r.tune);
      if(r.pcm){
        if(r.target==='desk')state.mode=r.mode;
        showLocal(r);replay().catch(()=>err('请点击播放按钮重试。'))
      }else{
        showBoard(r);statusLine(()=>chooseText('历史记录 · ','History · ')+summary(r));
      }
      update();
    };
    list.append(b);
  }
  $('historyDialog').showModal();
};
$('closeHistory').onclick=()=>$('historyDialog').close();
$('historyDialog').onclick=e=>{if(e.target===$('historyDialog')&&e.clientX<$('historyDialog').getBoundingClientRect().left)$('historyDialog').close()};
window.addEventListener('pagehide',()=>{cancelJob();stop()});
function switchLanguage(next){
  if(next===lang)return;
  lang=next;
  renderLabels();
  renderExamples();
  if(followExample&&examplesReady&&!busy&&!state.result&&!state.board)defaultExample();
  const placeholder=$('ports').querySelector('option[value=""]');
  if(placeholder)placeholder.text=portLabel();
  if(connected!==null)updateHealth(connected);
  setTune(tuneValues());
  $('muteAudio').setAttribute('aria-label',ui(Number($('volume').value)?'静音':'取消静音'));
  $('playPause').setAttribute('aria-label',ui(audio.playing&&!audio.paused?'暂停播放':'播放音频'));
  err(lastError);
  if(lastError&&state.target!=='desk')$('boardMessage').textContent=chooseText('请检查设备连接，重试音色切换或播放。','Check your device connection and try again.');
  if(state.board&&!busy&&!lastError&&!$('boardReport').hidden)showBoard(state.board);
  else renderStatus();
  if(!busy?.usb&&busy?.track)$('trackName').textContent=busy.track();
  else if(!state.result)$('trackName').textContent=boardName(state.voice)+chooseText(' · 等待合成',' · Ready');
  report('localReport',busy&&!busy.usb?null:state.result?.runs,false);
  update();
}
spxLanguage.bind(switchLanguage);
setTune();update();volumes();health();devices();loadExamples();
