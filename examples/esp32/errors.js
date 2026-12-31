'use strict';

// Server errors arrive in both JSON responses and streaming events.
const backendErrors = {
  '仅允许在指定的 S3 上点击 E01 或 TW02 进行升级。': 'Only E01 and TW02 on the designated S3 can start an update.',
  '未通过 S3 升级检查，未写入固件。请检查设备和本机升级文件。': 'S3 preflight failed. No firmware was written. Check the device and update files.',
  'S3 原固件备份或校验失败，未写入固件。请保持连接并检查升级日志。': 'S3 backup or verification failed. No write was started. Keep USB connected and check the log.',
  'S3 升级未通过校验。请保持 USB 连接，保留备份，检查升级日志。': 'S3 update verification failed. Keep the device connected, keep the backup and check the update log.',
  'S3 写入已校验，尚未收到新版固件确认。请重新连接设备后刷新。': 'The S3 image was verified but the new firmware has not responded. Reconnect the device and refresh.',
  '切换音色只需指定设备和音色。': 'Send only the device and voice to switch voices.',
  '所选设备不支持此音色。': 'This voice is unavailable on the selected device.',
  '所选设备不支持此音色。若没有音色选项，请刷新网页。': 'The device does not support this voice. Refresh the page if voice options are missing.',
  '请重新选择已连接的 ESP32-S3 或 ESP32-P4。': 'Select a connected ESP32-S3 or ESP32-P4 again.',
  '请输入要合成的文字。': 'Enter text to synthesize.',
  '请输入 1 至 240 个字符。': 'Enter 1 to 240 characters.',
  '请加入可朗读的中文、英文或数字。': 'Include Chinese or English words or numbers.',
  '请检查音量和重复次数。': 'Check the volume and repeat count.',
  '音色或精度无效。': 'Choose a valid voice and precision.',
  '仅限本机访问。': 'Only local connections are allowed.',
  '没有此资源。': 'Resource not found.',
  '本地文件缺失。': 'A local file is missing.',
  '没有生成有效的音频，请调整文本。': 'No audio was generated. Try editing the text.',
  '无法合成这段文字，请缩短句子或更换精度。': 'Synthesis failed. Try a shorter passage or a different precision.',
  '无效的播放编号。': 'Invalid playback ID.',
  '这次播放已经结束。': 'Playback has already ended.',
  '无法访问串口，请检查设备和占用情况。': 'Cannot open the serial port. Check the device and close other serial monitors.',
  '请从本机试听页面发起请求。': 'Send this request from the local listening page.',
  '请求长度无效。': 'Invalid request length.',
  '输入内容无法解析。': 'Could not read the input.',
  '设备或合成服务正忙，请稍后重试。': 'The device or speech service is busy. Try again shortly.',

  '这段文字展开后太长，请分成短句再试。': 'The expanded text is too long. Split it into shorter sentences.',
  '没有可朗读的内容，请输入中文或英文。': 'Enter some Chinese or English text to read aloud.',
  '无法加载本机模型，请检查权重和前端安装。': 'Cannot load the local model. Check the weights and SPX TTS Frontend Lite installation.',
  '请选择有效的音色和合成模式。': 'Choose a valid voice and synthesis mode.',
  '每次最多输入 240 个字。': 'Enter up to 240 characters at a time.',
  '请检查语速、音高和语调起伏。': 'Check the speed, pitch and intonation settings.',
  '合成超时，请缩短文字后重试。': 'Synthesis timed out. Try a shorter passage.',
  '合成失败，请减少文字或检查中英文输入。': 'Synthesis failed. Shorten the text or check the Chinese and English input.',

  '设备返回数据过长，请确认已使用配套试听固件。': 'The device response is too long. Check the listening firmware version.',
  '设备无法载入所选音色，请检查固件与权重。': 'The device could not load this voice. Check the firmware and weights.',
  '板端合成失败，请缩短文本并确认含有可朗读的内容。': 'On-device synthesis failed. Try a shorter passage with words or numbers.',
  '板载音频设置失败，请检查 ES8311 和功放接线。': 'Audio setup failed. Check the ES8311 and amplifier wiring.',
  '板端程序异常，请等待设备重启后重试。': 'The firmware encountered an error. Wait for the device to restart, then try again.',
  '设备固件不匹配或刚刚重启，请确认已刷入配套 W8A8 固件。': 'The device may have restarted. Check that it runs the matching W8A8 firmware.',
  '板端状态不完整，请确认已刷入配套 W8A8 固件。': 'Incomplete device status. Check that the matching W8A8 firmware is installed.',
  '板端返回的数值格式有误，请检查配套固件。': 'The board returned an invalid number. Check the firmware version.',
  '板端实际播放音色与所选音色不一致，已停止后续播放。': 'The board played a different voice. Remaining repeats were cancelled.',
  '板端未完整播放音频，无法确认本次测试结果。': 'Playback ended early. The result could not be verified.',
  '板载音频未就绪，请检查 ES8311 和功放接线。': 'Board audio is unavailable. Check the ES8311 and amplifier wiring.',
  '设备未运行配套 W8A8 试听固件，未发送文本。': 'This device requires the matching W8A8 firmware. No text was sent.',
  '当前固件不支持语速和语调调节。': 'This firmware does not support speed or intonation controls.',
  '板端音色缓存信息不匹配，未发送文本。': 'The voice cache reported by the board is inconsistent. No text was sent.',
  '设备请求的音色或长度不正确。': 'The device requested an unexpected voice or file size.',
  '设备的传输设置不匹配。': 'The device transfer settings do not match.',
  '当前板载固件仅支持 K01 和 E06，未发送文本。': 'This firmware supports only K01 and E06. No text was sent.',
  '设备未确认切换到所选音色，未发送文本。': 'The device did not confirm the voice change. No text was sent.',
  '未找到所选的 USB 设备，请检查连接并刷新设备列表。': 'USB device not found. Check the connection and refresh the device list.',
  '设备正忙，请稍后重试。': 'The device is busy. Try again shortly.',
  '向设备发送数据超时，请检查 USB 连接。': 'The transfer timed out. Check the USB connection.',
  '串口不可用，请检查设备连接和访问权限，并关闭其他串口监视器。': 'Serial port unavailable. Check the connection and permissions, then close other serial monitors.',
  '设备未确认所选音量，未发送文本。': 'The device did not confirm the volume. No text was sent.',
  '请输入可朗读的文本。': 'Enter some text to read aloud.',
  '输入中含有无法编码的字符。': 'The text contains characters that cannot be encoded.',
  '板端文本不能超过 1280 个 UTF-8 字节。': 'Board input is limited to 1280 UTF-8 bytes.',
  '音量必须为 0 到 100 之间的整数。': 'Volume must be a whole number from 0 to 100.',
  '请选择播放 1 次或 3 次。': 'Choose one or three plays.',
  '停播后音色核验失败。': 'Voice verification failed after playback stopped.',
  '设备返回的语速或语调与设置不一致，已停止重复播放。': 'The board reported different speech settings. Remaining repeats were cancelled.'
};

function englishError(message) {
  if (typeof message !== 'string' || !/\p{Script=Han}/u.test(message)) return message;
  if (backendErrors[message]) return backendErrors[message];
  const range = message.match(/^(语速百分比|音高半音数|语调起伏百分比)应为 (-?\d+) 到 (-?\d+) 的整数。$/);
  if (range) {
    const name = {'语速百分比':'Speed (%)', '音高半音数':'Pitch (semitones)', '语调起伏百分比':'Intonation (%)'}[range[1]];
    return name + ' must be a whole number from ' + range[2] + ' to ' + range[3] + '.';
  }
  if (message.endsWith('超时，请确认设备已启动试听固件，且 USB 串口未被占用。')) {
    const steps = {
      '等待设备响应':'Waiting for the device', '切换音色':'Voice switching', '设置音量':'Volume adjustment',
      '等待 P4 接收音色':'P4 upload preparation', '等待 S3 接收音色':'S3 upload preparation',
      '取消载入':'Upload cancellation', '校验音色':'Voice verification',
      '等待停播后设备重新就绪':'Device recovery', '等待播放完成':'Playback',
      '等待 P4 停止':'Stopping P4 playback', '等待 S3 停止':'Stopping S3 playback'
    };
    return (steps[message.split('超时')[0]] || 'Device communication') +
      ' timed out. Check that the listening firmware is running and the USB serial port is free.';
  }
  const patterns = [
    [/^设备与 (ESP32-[A-Z0-9]+) 试听配置不匹配，未发送文本。$/, 'This device does not match the $1 configuration. No text was sent.'],
    [/^(P4|S3) 音色传输在 (\d+) 字节中断，请重试。$/, '$1 voice transfer stopped at byte $2. Try again.'],
    [/^(P4|S3) 音色校验未通过。$/, '$1 voice verification failed.'],
    [/^请检查本机的 ([A-Z0-9]+) W8A8 权重文件。$/, 'Check the local $1 W8A8 weights file.'],
    [/^([A-Z0-9]+) W8A8 权重校验失败，未向设备传输。$/, 'The $1 W8A8 weights failed verification. No data was sent.']
  ];
  for (const [pattern, text] of patterns) {
    if (pattern.test(message)) return message.replace(pattern, text);
  }
  return 'Request failed. Check the local speech service and device connection, then try again.';
}
