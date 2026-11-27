// 腿与主干之间的唯一通道（AR-63）：命令、快照、HTTPS 代发（AR-59）、本地 OCR（AR-61）、数据库密钥（AR-57）
import bei from 'libbei.so';
import { http } from '@kit.NetworkKit';
import { common } from '@kit.AbilityKit';
import { fileIo as fs } from '@kit.CoreFileKit';
import { huks } from '@kit.UniversalKeystoreKit';
import { preferences } from '@kit.ArkData';
import { util } from '@kit.ArkTS';
import { cryptoFramework } from '@kit.CryptoArchitectureKit';
import { vibrator } from '@kit.SensorServiceKit';
import { CallResult, CoreEvent, Snap } from './Model';
import { Ocr, Recorder } from './Media';

interface FormPart { name: string; value?: string; filePath?: string; filename?: string; contentType?: string }
interface HttpReq { url: string; method: string; headers: Record<string, string>; body: string; timeoutMs: number; multipart?: FormPart[] }

export class Core {
  static handle: number = 0;
  static initError: string = '';
  static ctx: common.UIAbilityContext | null = null;

  static async init(ctx: common.UIAbilityContext): Promise<void> {
    Core.ctx = ctx;
    if (Core.handle !== 0) return;
    try {
      const assetsDir = ctx.filesDir + '/assets';
      Core.copyRawfiles(ctx, assetsDir);
      const bundle = Core.rawText(ctx, 'agent.js');
      const key = await DbKey.get(ctx);
      const cfg: Record<string, string> = {
        'dataDir': ctx.filesDir, 'cacheDir': ctx.cacheDir, 'assetsDir': assetsDir, 'dbKeyHex': key, 'agentBundleJs': bundle
      };
      Core.handle = bei.create(JSON.stringify(cfg), Core.onEvent, Core.onHttp, Core.onOcr);
      Core.refresh();
    } catch (e) {
      Core.initError = `${e}`;
      AppStorage.setOrCreate('initError', Core.initError);
    }
  }

  private static rawText(ctx: common.UIAbilityContext, name: string): string {
    try {
      const bytes = ctx.resourceManager.getRawFileContentSync(name);
      return util.TextDecoder.create('utf-8').decodeToString(bytes);
    } catch (e) {
      return '';
    }
  }

  // 主干读普通文件：首次启动把模板、医学小库、搜索来源从 rawfile 复制到私有目录
  private static copyRawfiles(ctx: common.UIAbilityContext, dir: string): void {
    const files = ['emr-templates/emergency-default.json', 'emr-templates/emergency-brief.json', 'meddb/icd10-common.json',
      'meddb/phrases-default.json', 'search-sources.json', 'asr-models.json'];
    for (const f of files) {
      const out = dir + '/' + f;
      const parent = out.substring(0, out.lastIndexOf('/'));
      if (!fs.accessSync(parent)) fs.mkdirSync(parent, true);
      try {
        const bytes = ctx.resourceManager.getRawFileContentSync(f);
        const file = fs.openSync(out, fs.OpenMode.CREATE | fs.OpenMode.WRITE_ONLY | fs.OpenMode.TRUNC);
        fs.writeSync(file.fd, bytes.buffer);
        fs.closeSync(file);
      } catch (e) {
        // 缺文件时主干用内置默认值
      }
    }
  }

  static call(method: string, params: object = new Object()): CallResult {
    if (Core.handle === 0) {
      const r: CallResult = { ok: false, error: Core.initError || '主干未就绪' };
      return r;
    }
    const req: Record<string, Object> = { 'method': method, 'params': params };
    return JSON.parse(bei.call(Core.handle, JSON.stringify(req))) as CallResult;
  }

  /** 发命令；失败时提示。 */
  static send(method: string, params: object = new Object(), quiet: boolean = false): CallResult {
    const r = Core.call(method, params);
    if (!r.ok && !quiet && r.error && r.error !== 'need_warning' && r.error !== 'model_no_vision') {
      Core.toast(r.error);
    }
    return r;
  }

  static refresh(): void {
    const r = Core.call('snapshot');
    if (r.ok && r.data) AppStorage.setOrCreate('snap', r.data as Snap);
  }

  static toast(text: string): void {
    AppStorage.setOrCreate('toast', text);
    AppStorage.setOrCreate('toastAt', Date.now());
  }

  private static onEvent = (json: string): void => {
    const ev = JSON.parse(json) as CoreEvent;
    if (ev.type === 'snapshot' && ev.data) {
      AppStorage.setOrCreate('snap', ev.data);
      AppStorage.setOrCreate('partial', ev.data.partial);
    } else if (ev.type === 'partial') {
      AppStorage.setOrCreate('partial', ev.text ?? '');
    } else if (ev.type === 'toast') {
      Core.toast(ev.text ?? '');
    } else if (ev.type === 'recordingAlarm') {
      Core.toast('录音中断！正在自动恢复。录音开关仍是开着的。');
      if (Core.ctx) Recorder.restart(Core.ctx);
    } else if (ev.type === 'vibrate') {
      try {
        vibrator.startVibration({ type: 'time', duration: 400 }, { id: 0, usage: 'alarm' });
      } catch (e) {
      }
    }
  }

  private static onHttp = (id: number, request: string): void => {
    const r = JSON.parse(request) as HttpReq;
    const client = http.createHttp();
    const form: http.MultiFormData[] = [];
    if (r.multipart) { // DA-34：语音转文字按表单上传
      r.headers['content-type'] = 'multipart/form-data';
      for (const p of r.multipart) {
        if (p.filePath) form.push({ name: p.name, contentType: p.contentType ?? 'application/octet-stream', remoteFileName: p.filename ?? 'audio.wav', filePath: p.filePath });
        else form.push({ name: p.name, contentType: 'text/plain', data: p.value ?? '' });
      }
    }
    client.request(r.url, {
      method: r.method === 'GET' ? http.RequestMethod.GET : http.RequestMethod.POST,
      header: r.headers,
      extraData: r.multipart ? undefined : r.body,
      multiFormDataList: r.multipart ? form : undefined,
      expectDataType: http.HttpDataType.STRING,
      connectTimeout: 15000,
      readTimeout: r.timeoutMs
    }).then((resp: http.HttpResponse) => {
      bei.httpDone(Core.handle, id, resp.responseCode, `${resp.result}`);
      client.destroy();
    }).catch((e: Error) => {
      bei.httpDone(Core.handle, id, 0, e.message);
      client.destroy();
    });
  }

  private static onOcr = (id: number, path: string): void => {
    Ocr.recognize(path).then((text: string) => bei.ocrDone(Core.handle, id, text));
  }

  static feedAudio(buf: ArrayBuffer): void {
    if (Core.handle !== 0) bei.feedAudio(Core.handle, buf);
  }
}

/** 数据库密钥（AR-57）：随机 32 字节，用 HUKS 里不可导出的 AES-GCM 密钥包裹后存本地。 */
class DbKey {
  private static ALIAS = 'bei_db_wrap';

  private static props(): huks.HuksParam[] {
    return [
      { tag: huks.HuksTag.HUKS_TAG_ALGORITHM, value: huks.HuksKeyAlg.HUKS_ALG_AES },
      { tag: huks.HuksTag.HUKS_TAG_KEY_SIZE, value: huks.HuksKeySize.HUKS_AES_KEY_SIZE_256 },
      { tag: huks.HuksTag.HUKS_TAG_PURPOSE, value: huks.HuksKeyPurpose.HUKS_KEY_PURPOSE_ENCRYPT | huks.HuksKeyPurpose.HUKS_KEY_PURPOSE_DECRYPT },
      { tag: huks.HuksTag.HUKS_TAG_PADDING, value: huks.HuksKeyPadding.HUKS_PADDING_NONE },
      { tag: huks.HuksTag.HUKS_TAG_BLOCK_MODE, value: huks.HuksCipherMode.HUKS_MODE_GCM }
    ];
  }

  private static async ensureKey(): Promise<void> {
    let exists = false;
    try {
      exists = await huks.isKeyItemExist(DbKey.ALIAS, { properties: [] });
    } catch (e) {
      exists = false;
    }
    if (!exists) await huks.generateKeyItem(DbKey.ALIAS, { properties: DbKey.props() });
  }

  private static hex(b: Uint8Array): string {
    let s = '';
    b.forEach((x: number) => { s += (x < 16 ? '0' : '') + x.toString(16); });
    return s;
  }

  private static async crypt(encrypt: boolean, data: Uint8Array, nonce: Uint8Array, tag?: Uint8Array): Promise<Uint8Array> {
    const props = DbKey.props();
    props.push({ tag: huks.HuksTag.HUKS_TAG_PURPOSE, value: encrypt ? huks.HuksKeyPurpose.HUKS_KEY_PURPOSE_ENCRYPT : huks.HuksKeyPurpose.HUKS_KEY_PURPOSE_DECRYPT });
    props.push({ tag: huks.HuksTag.HUKS_TAG_NONCE, value: nonce });
    props.push({ tag: huks.HuksTag.HUKS_TAG_ASSOCIATED_DATA, value: new Uint8Array([98, 101, 105]) });
    if (tag) props.push({ tag: huks.HuksTag.HUKS_TAG_AE_TAG, value: tag });
    const session = await huks.initSession(DbKey.ALIAS, { properties: props });
    const out = await huks.finishSession(session.handle, { properties: props, inData: data });
    return out.outData ?? new Uint8Array();
  }

  static async get(ctx: common.UIAbilityContext): Promise<string> {
    await DbKey.ensureKey();
    const pref = await preferences.getPreferences(ctx, 'bei_key');
    const stored = (await pref.get('wrapped', '')) as string;
    const b64 = new util.Base64Helper();
    if (stored.length > 0) {
      const raw = b64.decodeSync(stored);
      const nonce = raw.subarray(0, 12);
      const tag = raw.subarray(raw.length - 16);
      const ct = raw.subarray(12, raw.length - 16);
      return DbKey.hex(await DbKey.crypt(false, ct, nonce, tag));
    }
    const rand = cryptoFramework.createRandom();
    const db = rand.generateRandomSync(32).data;
    const nonce = rand.generateRandomSync(12).data;
    const sealed = await DbKey.crypt(true, db, nonce); // 密文 + 16 字节认证标签
    const all = new Uint8Array(12 + sealed.length);
    all.set(nonce, 0);
    all.set(sealed, 12);
    await pref.put('wrapped', b64.encodeToStringSync(all));
    await pref.flush();
    return DbKey.hex(db);
  }
}
