'use strict';

// Keep UI language separate from speech text, requests, and voice selection.
let lang=spxLanguage.current();
const chooseText=(zh,en)=>lang==='en'?en:zh;
const english={
  "请选择设备串口，再点音色。":"Select a device first, then choose a voice.",
  '实时试听 · SPX TTS Mini':'Listen · SPX TTS Mini',
  '正在连接':'Connecting', '本机就绪':'Ready','服务未连接':'Offline',
  '试听历史':'History','实时试听':'Listen','中英双语 · 24 kHz':'Mandarin & English · 24 kHz',
  '本机合成':'Computer', 'S3 实机':'ESP32-S3', 'P4 实机':'ESP32-P4',
  '音色':'Voices','4.997M 参数':'4.997M parameters','推理精度':'Precision',
  '温柔女声':'Soft female','台湾女声':'Taiwan Mandarin','男声主持':'Male host','活泼童声':'Child',
  '设备串口':'USB device','板载音量':'Speaker volume',
  'E01、TW02 首次载入各约 16 秒。断电后需重新载入。':'E01 and TW02 each take about 16 seconds to load the first time after power-up.',
  '合成文本':'Text','恢复输入':'Restore draft','清空':'Clear','随机换一句':'Shuffle',
  '声音调节':'Voice controls','恢复默认':'Reset','语速':'Speed','音高':'Pitch','语调起伏':'Intonation',
  '重复 3 次':'Repeat 3 times','校验波形':'Compare audio','在 S3 上播放':'Play on S3',
  '试听结果':'Audio','下载 WAV':'Save WAV','实机结果':'Device playback','等待播放':'Ready to play',
  '仅在本机与 USB 设备间传输':'Audio and text stay on this computer and the USB device',
  '停止播放':'Stop','仅保留本页最近 8 条结果，刷新后清空。':'The latest eight results stay here until you reload.',
  '例句与随机抽取范围':'Example category','关闭':'Close','切换例句和随机抽取的范围':'Choose a group for browsing and shuffling',
  '刷新设备':'Refresh devices','恢复默认语速、音高和语调起伏':'Reset speed, pitch and intonation',
  '按范围选择或随机抽取例句':'Browse or shuffle examples','播放进度':'Playback position','播放音频':'Play audio',
  '网页播放音量':'Browser volume','输入中文、英文或中英混合文本…':'Type Chinese, English or a mix of both…',
  '选择例句':'Select an example','选择精度':'Select precision','选择运行方式':'Playback device',
  '选择音色':'Select voice','静音':'Mute','音色载入进度':'Voice loading progress',
  '语言':'Language','更多详情请访问':'More details at','保留所有权利。':'All rights reserved.',
  '取消静音':'Unmute','暂停播放':'Pause','设备重启中…':'Restarting…','正在停止…':'Stopping…',
  '切换音色…':'Loading voice…','合成并播放':'Synthesize & play','电脑播放':'Computer',
  '设备重新连接中':'Reconnecting','正在停止':'Stopping','切换音色中':'Switching voice',
  '音色已就绪':'Voice ready','未确认切换':'Voice unconfirmed','请选择目标设备':'Select a device',
  '正在查找本机设备…':'Looking for devices…','刷新失败，请检查本机服务':'Check the local server',
  '日常对话':'Everyday','生活长句':'Long reads','童声故事':'Children','场景播报':'Announcements',
  '中英混读':'Mixed','英文':'English',
  '选择例句…':'Select an example…',
  '开播时间':'Playback delay','首包耗时':'First packet','生成倍速':'Speed','音频时长':'Duration',
  '首段音频':'First PCM','整句生成':'Total time','断流采样':'Gap samples',
  '从收到请求到板端首个音频 DMA 包':'Time from request receipt to the first DMA audio frame',
  '从服务开始处理文本到第一个 PCM 数据包，不含浏览器缓冲和声卡延迟':'Time to the first PCM packet, excluding browser buffering and sound card latency',
  '音频时长除以合成耗时':'Audio duration divided by synthesis time',
  '从板端开始处理请求到生成首段 PCM':'Time to the first block of PCM samples on the board',
  '从板端开始处理文本至生成最后一个音频块，包括前端和队列等待':'Time to the final audio block, including text processing and queue time',
  '同一配置重复试听时可对照音频校验值':'Compare checksums across runs with the same settings',
  '3 次采样数与波形校验值一致':'All three runs have matching sample counts and checksums.',
  '3 次输出不一致，请对照下方结果':'The three runs differ. Compare the results below.',
  '首轮':'First run','本次':'This run','模型有声帧的基频几何均值和音高标准差，来自板端预测。':'Geometric mean of voiced pitch and pitch variation predicted on the device.',
  '首帧播放时已完成整句合成':'Synthesis finished before playback began',
  '停播未确认':'Stop unconfirmed','未确认播放':'Playback unconfirmed','已停止播放':'Stopped',
  '正在生成示例…':'Preparing example…','正在合成…':'Synthesizing…','还没有试听记录':'No history yet',
  '已发出停播指令，设备重启约需 4 秒。可继续选择音色。':'Restarting the board takes about four seconds. You can still select a voice.',
  '正在取消本次播放和剩余重复。':'Stopping playback and cancelling remaining repeats.',
  '设备没有确认所选音色，请重试。':'The board did not confirm the voice. Try again.',
  '切换失败，请检查设备。':'Could not switch voices. Check the device.',
  '精选例句暂时无法载入，请刷新页面或直接输入文字。':'Could not load examples. Reload the page or enter your own text.',
  '浏览器阻止了声音播放，请再点一次播放。':'Your browser blocked audio. Press play again.',
  '播放失败，请检查浏览器的声音权限。':'Check audio permissions in your browser.',
  '无法定位播放，请重试。':'Could not seek. Try again.',
  '连接已中断，请检查本机服务。':'Disconnected. Check the local server.',
  '请求失败，请刷新重试。':'Request failed. Reload the page and try again.',
  '音频数据不完整。':'Incomplete audio data.',
  '音频接收不完整，请再试一次。':'Incomplete audio stream. Try again.',
  '未能停止，请再点一次。':'Could not stop. Press stop again.',
  '设备返回的音色传输进度有误。':'The device returned invalid voice transfer progress.',
  '请求音色和正在载入的板端音色不一致。':'The board is loading a different voice.',
  '未收到板载音色确认，请重试。':'The board did not confirm the voice. Try again.',
  '设备未确认所选的 W8A8 音色。':'The device did not confirm the selected W8A8 voice.',
  '尚未收到板端的音色确认。':'The board has not confirmed the voice yet.',
  '未收到设备停止确认，请检查连接。':'The board did not confirm the stop. Check the connection.',
  '未收到板端完整播放结果。':'The playback report is incomplete.',
  '板端返回的音色与请求不一致。':'The board returned a different voice.',
  '请选择设备支持的音色。':'Select a voice supported by this device.',
  '数据流中断，请重新合成。':'Stream interrupted. Please try again.',
  '未能完成试听。':'Playback failed.','请点击播放按钮重试。':'Press play to try again.'
};
const ui=s=>lang==='en'?(english[s]??s):s;

// Register the original labels once, before user text, history and results exist.
const staticLabels=[];
for(const el of document.querySelectorAll('title,header *,main *,dialog *,#quickStop')){
  for(const node of el.childNodes){
    if(node.nodeType!==Node.TEXT_NODE)continue;
    const original=node.data.trim();
    if(Object.hasOwn(english,original)){
      staticLabels.push(()=>{node.data=ui(original)});
    }
  }
  for(const key of ['placeholder','aria-label','title']){
    const original=el.getAttribute(key);
    if(Object.hasOwn(english,original))staticLabels.push(()=>el.setAttribute(key,ui(original)));
  }
}
function renderLabels(){
  document.documentElement.lang=lang==='en'?'en':'zh-CN';
  for(const render of staticLabels)render();
  document.getElementById('details').href='https://surdai.com/'+lang+'/blog/spx-tts-preview';
}
renderLabels();
