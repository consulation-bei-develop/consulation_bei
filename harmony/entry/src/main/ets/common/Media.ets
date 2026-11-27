// 鸿蒙腿的系统能力适配（AR-43）：录音、文字识别、图片、复制页输出、模型下载、原声播放
import { audio } from '@kit.AudioKit';
import { media } from '@kit.MediaKit';
import { common, wantAgent, abilityAccessCtrl, Permissions } from '@kit.AbilityKit';
import { backgroundTaskManager } from '@kit.BackgroundTasksKit';
import { textRecognition } from '@kit.CoreVisionKit';
import { image } from '@kit.ImageKit';
import { fileIo as fs } from '@kit.CoreFileKit';
import { picker, fileUri } from '@kit.CoreFileKit';
import { util } from '@kit.ArkTS';
import { photoAccessHelper } from '@kit.MediaLibraryKit';
import { cameraPicker, camera } from '@kit.CameraKit';
import { http } from '@kit.NetworkKit';
import { Core } from './Core';

/** RE-1、AR-58：16 kHz 单声道 PCM，同时供存证和识别；长时任务保证锁屏不断（AR-12 鸿蒙版）。 */
export class Recorder {
  private static capturer: audio.AudioCapturer | null = null;

  // UI-80：已授权就不再请求；只有没拿到时才弹系统授权框
  static async ensurePermission(ctx: common.UIAbilityContext): Promise<boolean> {
    const atm = abilityAccessCtrl.createAtManager();
    const token = ctx.applicationInfo.accessTokenId;
    const st = atm.checkAccessTokenSync(token, 'ohos.permission.MICROPHONE');
    if (st === abilityAccessCtrl.GrantStatus.PERMISSION_GRANTED) return true;
    const perms: Permissions[] = ['ohos.permission.MICROPHONE'];
    const r = await atm.requestPermissionsFromUser(ctx, perms);
    return r.authResults.every((x: number) => x === 0);
  }

  // RE-24：采集被系统中断（来电、被占用）时自动重建，录音开关不变
  static async restart(ctx: common.UIAbilityContext): Promise<void> {
    const c = Recorder.capturer;
    Recorder.capturer = null;
    if (c) {
      try { await c.release(); } catch (e) {}
    }
    await Recorder.start(ctx);
  }

  // DA-36：系统通话音源只作调试对比，默认仍用识别音源
  private static captureSource(): audio.SourceType {
    try {
      const r = Core.call('settings.get');
      if (r.data === undefined) return audio.SourceType.SOURCE_TYPE_VOICE_RECOGNITION;
      const data = r.data as Record<string, Object>;
      const raw = data['audioFront'];
      if (raw === undefined) return audio.SourceType.SOURCE_TYPE_VOICE_RECOGNITION;
      const af = raw as Record<string, Object>;
      if (af['systemNs'] === true) return audio.SourceType.SOURCE_TYPE_VOICE_COMMUNICATION;
    } catch (e) {
    }
    return audio.SourceType.SOURCE_TYPE_VOICE_RECOGNITION;
  }

  static async start(ctx: common.UIAbilityContext): Promise<boolean> {
    if (Recorder.capturer) return true;
    if (!(await Recorder.ensurePermission(ctx))) return false;
    try {
      const want: wantAgent.WantAgentInfo = {
        wants: [{ bundleName: ctx.abilityInfo.bundleName, abilityName: ctx.abilityInfo.name }],
        actionType: wantAgent.OperationType.START_ABILITY, requestCode: 0
      };
      const agent = await wantAgent.getWantAgent(want);
      await backgroundTaskManager.startBackgroundRunning(ctx, backgroundTaskManager.BackgroundMode.AUDIO_RECORDING, agent);
    } catch (e) {
      // 长时任务失败时仍在前台录音
    }
    const options: audio.AudioCapturerOptions = {
      streamInfo: {
        samplingRate: audio.AudioSamplingRate.SAMPLE_RATE_16000,
        channels: audio.AudioChannel.CHANNEL_1,
        sampleFormat: audio.AudioSampleFormat.SAMPLE_FORMAT_S16LE,
        encodingType: audio.AudioEncodingType.ENCODING_TYPE_RAW
      },
      capturerInfo: { source: this.captureSource(), capturerFlags: 0 }
    };
    const c = await audio.createAudioCapturer(options);
    c.on('readData', (buf: ArrayBuffer) => Core.feedAudio(buf));
    c.on('stateChange', (state: audio.AudioState) => {
      // 不是医生关的却停了：1 秒后重建
      if (Recorder.capturer === c && (state === audio.AudioState.STATE_STOPPED || state === audio.AudioState.STATE_RELEASED)) {
        setTimeout(() => { Recorder.restart(ctx); }, 1000);
      }
    });
    await c.start();
    Recorder.capturer = c;
    return true;
  }

  static async stop(ctx: common.UIAbilityContext): Promise<void> {
    const c = Recorder.capturer;
    Recorder.capturer = null;
    if (c) {
      await c.stop();
      await c.release();
    }
    try {
      await backgroundTaskManager.stopBackgroundRunning(ctx);
    } catch (e) {
    }
  }
}

/** 本地离线文字识别（PI-24、AR-61）：系统 Core Vision Kit。 */
export class Ocr {
  static async recognize(path: string): Promise<string> {
    try {
      const file = fs.openSync(path, fs.OpenMode.READ_ONLY);
      const src = image.createImageSource(file.fd);
      const pm = await src.createPixelMap();
      const r = await textRecognition.recognizeText({ pixelMap: pm });
      fs.closeSync(file);
      await src.release();
      return r.value;
    } catch (e) {
      return '';
    }
  }
}

/** UI-64：拍照、从相册选（电脑复制进手机的图片也从这里选，CB-6 鸿蒙版）。 */
export class Images {
  static dir(ctx: common.UIAbilityContext): string {
    const d = ctx.filesDir + '/images';
    if (!fs.accessSync(d)) fs.mkdirSync(d);
    return d;
  }

  private static copyIn(ctx: common.UIAbilityContext, uri: string, prefix: string): string {
    const out = `${Images.dir(ctx)}/${prefix}-${Date.now()}.jpg`;
    const src = fs.openSync(uri, fs.OpenMode.READ_ONLY);
    fs.copyFileSync(src.fd, out);
    fs.closeSync(src);
    return out;
  }

  static async fromGallery(ctx: common.UIAbilityContext): Promise<string> {
    const p = new photoAccessHelper.PhotoViewPicker();
    const opts = new photoAccessHelper.PhotoSelectOptions();
    opts.MIMEType = photoAccessHelper.PhotoViewMIMETypes.IMAGE_TYPE;
    opts.maxSelectNumber = 1;
    const r = await p.select(opts);
    if (r.photoUris.length === 0) return '';
    return Images.copyIn(ctx, r.photoUris[0], 'img');
  }

  static async fromCamera(ctx: common.UIAbilityContext): Promise<string> {
    const out = `${Images.dir(ctx)}/cam-${Date.now()}.jpg`;
    const f = fs.openSync(out, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE);
    fs.closeSync(f);
    const profile: cameraPicker.PickerProfile = {
      cameraPosition: camera.CameraPosition.CAMERA_POSITION_BACK,
      saveUri: fs.openSync(out).path
    };
    const r = await cameraPicker.pick(ctx, [cameraPicker.PickerMediaType.PHOTO], profile);
    return r.resultCode === 0 ? out : '';
  }
}

/** CB-20：复制页写进“下载”目录，电脑经“文件传输”打开。 */
export class Outbox {
  static async write(ctx: common.UIAbilityContext, base: string, html: string, text: string): Promise<string> {
    const p = new picker.DocumentViewPicker(ctx);
    const opts = new picker.DocumentSaveOptions();
    opts.pickerMode = picker.DocumentPickerMode.DOWNLOAD; // 直接拿到本应用在“下载”里的目录
    const uris = await p.save(opts);
    if (uris.length === 0) return '';
    const dir = new fileUri.FileUri(uris[0]).path;
    for (const item of [[base + '.html', html], [base + '.txt', text]]) {
      const f = fs.openSync(`${dir}/${item[0]}`, fs.OpenMode.CREATE | fs.OpenMode.WRITE_ONLY | fs.OpenMode.TRUNC);
      fs.writeSync(f.fd, item[1]);
      fs.closeSync(f);
    }
    return `下载/${base}.html`;
  }
}

interface ModelEntry { id: string; name: string; kind: string; repo?: string; url?: string; files: Record<string, string> }
interface ModelManifest { mirrors: string[]; models: ModelEntry[] }

/** AR-60：识别模型下载到私有目录 models/，下载完由主干加载。 */
export class Models {
  static progress: string = '';

  private static manifest(ctx: common.UIAbilityContext): ModelManifest {
    const f = fs.openSync(ctx.filesDir + '/assets/asr-models.json', fs.OpenMode.READ_ONLY);
    const st = fs.statSync(f.fd);
    const buf = new ArrayBuffer(st.size);
    fs.readSync(f.fd, buf);
    fs.closeSync(f);
    const text = util.TextDecoder.create('utf-8').decodeToString(new Uint8Array(buf));
    return JSON.parse(text) as ModelManifest;
  }

  static present(ctx: common.UIAbilityContext): boolean {
    try {
      const m = Models.manifest(ctx);
      // 识别模型齐了就算就绪；分角色模型（DA-30）有就一起加载
      return m.models.filter((e: ModelEntry) => e.kind === 'online-paraformer').every((e: ModelEntry) => Models.has(ctx, e));
    } catch (e) {
      return false;
    }
  }

  static has(ctx: common.UIAbilityContext, e: ModelEntry): boolean {
    return Object.keys(e.files).every((k: string) => fs.accessSync(`${ctx.filesDir}/models/${e.id}/${e.files[k]}`));
  }

  static loadIfPresent(ctx: common.UIAbilityContext): void {
    if (!Models.present(ctx)) return;
    const cfg: Record<string, Object> = { 'name': 'paraformer-trilingual', 'threads': 2 };
    for (const e of Models.manifest(ctx).models) {
      if (!Models.has(ctx, e)) continue;
      const d = `${ctx.filesDir}/models/${e.id}`;
      if (e.kind === 'online-paraformer') {
        cfg['encoder'] = `${d}/${e.files['encoder']}`;
        cfg['decoder'] = `${d}/${e.files['decoder']}`;
        cfg['tokens'] = `${d}/${e.files['tokens']}`;
      } else if (e.kind === 'speaker-embedding') {
        cfg['speakerModel'] = `${d}/${e.files['model']}`;
      } else if (e.kind === 'speaker-segmentation') {
        cfg['segmentationModel'] = `${d}/${e.files['model']}`; // DA-30
      }
    }
    Core.send('asr.load', cfg);
  }

  static async download(ctx: common.UIAbilityContext, onProgress: (s: string) => void): Promise<void> {
    const m = Models.manifest(ctx);
    for (const e of m.models) {
      const d = `${ctx.filesDir}/models/${e.id}`;
      if (!fs.accessSync(d)) fs.mkdirSync(d, true);
      for (const k of Object.keys(e.files)) {
        const name = e.files[k];
        const out = `${d}/${name}`;
        if (fs.accessSync(out)) continue;
        const urls = e.url ? [e.url] : m.mirrors.map((mi: string) => `${mi}/${e.repo}/resolve/main/${name}`);
        let ok = false;
        for (const u of urls) {
          onProgress(`${e.name}：${name}`);
          try {
            const client = http.createHttp();
            const r = await client.request(u, { expectDataType: http.HttpDataType.ARRAY_BUFFER, readTimeout: 600000, connectTimeout: 15000 });
            client.destroy();
            if (r.responseCode === 200) {
              const f = fs.openSync(out, fs.OpenMode.CREATE | fs.OpenMode.WRITE_ONLY | fs.OpenMode.TRUNC);
              fs.writeSync(f.fd, r.result as ArrayBuffer);
              fs.closeSync(f);
              ok = true;
              break;
            }
          } catch (err) {
          }
        }
        if (!ok) throw new Error(`下载失败：${name}`);
      }
    }
    onProgress('下载完成');
    Models.loadIfPresent(ctx);
  }
}

/** UI-47：单击转录只播这一句；播完删除临时文件（RE-20）。 */
export class Player {
  private static player: media.AVPlayer | null = null;

  static async play(path: string): Promise<void> {
    await Player.stop();
    const p = await media.createAVPlayer();
    Player.player = p;
    p.on('stateChange', async (state: string) => {
      if (state === 'initialized') p.prepare();
      else if (state === 'prepared') p.play();
      else if (state === 'completed') {
        await Player.stop();
        try { fs.unlinkSync(path); } catch (e) {}
      }
    });
    const f = fs.openSync(path, fs.OpenMode.READ_ONLY);
    p.fdSrc = { fd: f.fd };
  }

  static async stop(): Promise<void> {
    const p = Player.player;
    Player.player = null;
    if (p) await p.release();
  }
}
