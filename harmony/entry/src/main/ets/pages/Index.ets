// 主界面工作台（UI-1 ~ UI-74）：状态全部来自主干快照，这里只保存“打开了哪个面板”这类界面状态
import { common } from '@kit.AbilityKit';
import { Core } from '../common/Core';
import { Images, Models, Recorder } from '../common/Media';
import { Tokens } from '../common/Tokens';
import { CallResult, PinnedSource, RedFlag, Snap } from '../common/Model';
import { BubblePane, EmrWorkbench, TranscriptPane } from '../components/Parts';

const TARGETS: string[] = ['本人', '监护人', '近亲属', '陪同人']; // UI-70

/** UI-48：每次切到 AI 赋能模式都要勾选“我已知悉”。 */
@CustomDialog
struct AiWarningDialog {
  controller: CustomDialogController;
  @State ack: boolean = false;
  @State target: string = '本人';
  onConfirm: (target: string) => void = () => {};

  build() {
    Column({ space: 8 }) {
      Text('切换到 AI 赋能模式').fontSize(20).fontWeight(FontWeight.Medium)
      Text('1. AI 可能出错，包括遗漏、误判和编造。').fontSize(15)
      Text('2. AI 输出只是参考，医生必须有自己的判断，并对病历和诊疗决定负责。').fontSize(15)
      Text('3. 问诊内容会去标识化后发送到 AI 服务端处理，需已告知患者。').fontSize(15)
      Text('4. 网络中断时自动退回基础模式显示。').fontSize(15)
      Text('告知对象：').fontSize(14).fontWeight(FontWeight.Medium)
      Row({ space: 6 }) {
        ForEach(TARGETS, (t: string) => {
          Button(t).fontSize(13).backgroundColor(this.target === t ? Tokens.accent : Tokens.background)
            .fontColor(this.target === t ? Color.White : Tokens.label).onClick(() => { this.target = t; })
        })
      }
      Row() {
        Checkbox().select(this.ack).onChange((v: boolean) => { this.ack = v; })
        Text('我已知悉').fontWeight(FontWeight.Medium)
      }
      Row({ space: 12 }) {
        Button('取消').backgroundColor(Tokens.background).fontColor(Tokens.label).onClick(() => this.controller.close())
        Button('开启').enabled(this.ack).backgroundColor(Tokens.accentAi).onClick(() => {
          this.onConfirm(this.target);
          this.controller.close();
        })
      }
    }.padding(20).alignItems(HorizontalAlign.Start)
  }
}

/** RE-6、UI-10、UI-70：录音知情提示。 */
@CustomDialog
struct NoticeDialog {
  controller: CustomDialogController;
  @State target: string = '本人';

  build() {
    Column({ space: 8 }) {
      Text('录音提示').fontSize(20).fontWeight(FontWeight.Medium)
      Text('本次问诊正在录音，录音加密保存在本机，用于病历核对和证据留存。').fontSize(15)
      Row({ space: 6 }) {
        ForEach(TARGETS, (t: string) => {
          Button(t).fontSize(13).backgroundColor(this.target === t ? Tokens.accent : Tokens.background)
            .fontColor(this.target === t ? Color.White : Tokens.label).onClick(() => { this.target = t; })
        })
      }
      Button('已告知').onClick(() => {
        Core.send('notice.record', { 'kind': 'recording', 'target': this.target } as Record<string, string>);
        this.controller.close();
      })
    }.padding(20).alignItems(HorizontalAlign.Start)
  }
}

@Entry
@Component
struct Index {
  @StorageLink('snap') snap: Snap | null = null;
  @StorageLink('toast') toast: string = '';
  @StorageLink('toastAt') toastAt: number = 0;
  @StorageLink('focusSection') focusSection: string = '';
  @StorageLink('initError') initError: string = '';
  @StorageLink('abilityContext') ctx: common.UIAbilityContext | null = null;
  @State view: string = 'transcript';
  @State searchOpen: boolean = false;
  @State query: string = '';
  @State searchUrl: string = '';
  @State pinned: PinnedSource[] = [];
  @State engineUrl: string = '';
  @State input: string = '';
  @State apiBase: string = '';
  @State apiKey: string = '';
  @State apiModel: string = '';
  @State modelProgress: string = '';
  @State records: RecordItem[] = [];
  @State now: number = Date.now();
  @State menuPage: string = '';
  @State focusPane: string = ''; // UI-75
  @State visionBase: string = '';
  @State visionModel: string = '';
  @State visionKey: string = '';
  @State sttBase: string = '';
  @State sttModel: string = '';
  @State sttKey: string = '';
  @State reviewBase: string = '';
  @State reviewModel: string = '';
  @State reviewKey: string = '';
  private webController: WebviewController = new WebviewController();
  private aiDialog: CustomDialogController = new CustomDialogController({
    builder: AiWarningDialog({ onConfirm: (t: string) => {
      Core.send('mode.setAi', { 'on': true, 'acknowledged': true, 'noticeTarget': t } as Record<string, Object>);
    } }),
    autoCancel: false
  });
  private noticeDialog: CustomDialogController = new CustomDialogController({ builder: NoticeDialog(), autoCancel: false });
  private ticker: number = -1;

  aboutToAppear() {
    // RE-21：录音不自动关，重开 App 后接着录
    setTimeout(() => { if (this.snap?.recording.on && this.ctx) Recorder.start(this.ctx); }, 500);
    this.ticker = setInterval(() => {
      this.now = Date.now();
      if (this.snap?.recording.needsNotice) this.noticeDialog.open();
    }, 1000);
  }

  aboutToDisappear() {
    clearInterval(this.ticker);
  }

  modeText(): string {
    const st = this.snap?.mode.state ?? 'basic';
    return st === 'ai' ? 'AI 赋能' : st === 'degraded' ? 'AI 暂不可用' : '基础模式';
  }

  async toggleRecording() {
    if (!this.ctx || !this.snap) return;
    if (this.snap.recording.on) {
      Core.send('recording.set', { 'on': false } as Record<string, boolean>);
      await Recorder.stop(this.ctx);
    } else if (await Recorder.start(this.ctx)) {
      Core.send('recording.set', { 'on': true } as Record<string, boolean>);
    }
  }

  build() {
    Stack({ alignContent: Alignment.Bottom }) {
      if (this.snap === null) {
        Text(this.initError.length > 0 ? '启动失败：' + this.initError : '正在启动……').fontColor(Tokens.secondaryLabel)
          .width('100%').height('100%').textAlign(TextAlign.Center)
      } else {
        Column() {
          this.firstRow()
          if (this.searchOpen) { this.searchBar() } else { this.topBar() }
          this.banners()
          Stack({ alignContent: Alignment.BottomEnd }) {
            if (this.searchOpen && this.searchUrl.length > 0) {
              this.searchPane()
            } else if (this.view === 'emr') {
              EmrWorkbench()
            } else {
              Row({ space: 8 }) {
                TranscriptPane().layoutWeight(this.focusPane === 'bubbles' ? 4.5 : this.focusPane === 'transcript' ? 7 : Tokens.layoutTranscriptWeight)
                  .onTouch(() => { animateTo({ duration: Tokens.motionColorFadeMs }, () => { this.focusPane = 'transcript'; }); })
                if ((this.snap?.mode.active ?? false) || (this.snap?.bubbles.length ?? 0) > 0) {
                  BubblePane().layoutWeight(this.focusPane === 'bubbles' ? 5.5 : this.focusPane === 'transcript' ? 3 : Tokens.layoutBubbleWeight)
                    .onTouch(() => { animateTo({ duration: Tokens.motionColorFadeMs }, () => { this.focusPane = 'bubbles'; }); })
                }
              }.padding({ left: 8, right: 8 }).height('100%')
            }
            if (!(this.searchOpen && this.searchUrl.length > 0)) {
              Button(this.view === 'emr' ? '切换到转录工作台' : '切换到病历工作台').margin(12).height(Tokens.layoutTopButtonMinHeight)
                .onClick(() => {
                  if (this.view === 'emr') { this.view = 'transcript'; } else { this.view = 'emr'; Core.send('emr.open'); }
                })
            }
          }.layoutWeight(1).padding({ top: 6 })
          this.inputBar()
        }.width('100%').height('100%').backgroundColor(Tokens.background)
      }
      if (this.menuPage.length > 0) {
        this.menuPanel()
      }
      if (this.toast.length > 0 && this.now - this.toastAt < Tokens.motionToastMs) {
        Text(this.toast).fontSize(14).fontColor(Color.White).backgroundColor('#E61C1C1E').borderRadius(14)
          .padding({ left: 14, right: 14, top: 10, bottom: 10 }).margin({ bottom: 90 })
      }
    }

  }

  // 第一行：左 AI 开关，右 ⋯（UI-3、UI-5、UI-12）
  @Builder
  firstRow() {
    Row({ space: 8 }) {
      Toggle({ type: ToggleType.Switch, isOn: this.snap?.mode.aiEnabled ?? false })
        .onChange((on: boolean) => {
          if (on && !(this.snap?.mode.aiEnabled ?? false)) this.aiDialog.open();
          else if (!on) Core.send('mode.setAi', { 'on': false } as Record<string, boolean>);
        })
      Text(this.modeText()).fontWeight(FontWeight.Medium).fontColor(this.snap?.mode.state === 'ai' ? Tokens.accentAi : Tokens.label)
      if (this.snap?.recording.on) {
        Circle({ width: 10, height: 10 }).fill(Tokens.recording)
        Text(this.elapsed()).fontSize(13).fontColor(Tokens.recording)
      }
      Blank()
      Text(this.snap?.encounter.title ?? `病患${this.snap?.encounter.seq ?? 0}`).fontSize(14).fontWeight(FontWeight.Medium)
        .fontColor(Tokens.secondaryLabel) // UI-77
      Text('⋯').fontSize(24).padding(8).onClick(() => { this.menuPage = 'root'; }) // UI-78：打开大面板，不弹窗
    }.width('100%').padding({ left: 12, right: 12, top: 6, bottom: 6 })
  }

  elapsed(): string {
    const sec = Math.max(0, Math.floor((this.now - (this.snap?.recording.since ?? this.now)) / 1000));
    const m = Math.floor(sec / 60);
    const s = sec % 60;
    return `${m < 10 ? '0' : ''}${m}:${s < 10 ? '0' : ''}${s}`;
  }

  // 顶栏：四个按钮（UI-6 ~ UI-11）
  @Builder
  topBar() {
    Row({ space: 8 }) {
      Button('不保存并新建病患').layoutWeight(1).height(Tokens.layoutTopButtonMinHeight).backgroundColor(Tokens.newDiscard).fontSize(14)
        .onClick(() => {
          AlertDialog.show({
            title: '不保存并新建病患？', message: '当前病患的病历草稿、气泡和图片会被丢弃。录音和原始转写照常封存进证据库。',
            primaryButton: { value: '取消', action: () => {} },
            secondaryButton: { value: '丢弃并新建', fontColor: Tokens.danger, action: () => {
              Core.send('encounter.new', { 'save': false } as Record<string, boolean>); this.view = 'transcript';
            } }
          });
        })
      Button('保存并新建病患').layoutWeight(1).height(Tokens.layoutTopButtonMinHeight).backgroundColor(Tokens.newSave).fontSize(14)
        .onClick(() => { Core.send('encounter.new', { 'save': true } as Record<string, boolean>); this.view = 'transcript'; })
      Button(this.snap?.recording.on ? '● 录音中' : '○ 录音').layoutWeight(1).height(Tokens.layoutTopButtonMinHeight).fontSize(14)
        .backgroundColor(this.snap?.recording.on ? Tokens.recording : Tokens.surface)
        .fontColor(this.snap?.recording.on ? Color.White : Tokens.label)
        .onClick(() => { this.toggleRecording(); })
        .gesture(LongPressGesture().onAction(() => { Core.send('mark.add'); Core.toast('已标记此刻'); })) // UI-63
      Button('🔍').layoutWeight(0.7).height(Tokens.layoutTopButtonMinHeight).backgroundColor(Tokens.surface).fontColor(Tokens.label)
        .onClick(() => { this.searchOpen = true; })
    }.width('100%').padding({ left: 12, right: 12 })
  }

  // QS-2、QS-3：搜索框盖住整个顶栏，最右侧 ✕，回车搜索
  @Builder
  searchBar() {
    Row({ space: 8 }) {
      TextInput({ text: this.query, placeholder: '输入关键词，回车搜索（请勿输入患者身份信息）' })
        .layoutWeight(1).height(Tokens.layoutTopButtonMinHeight).enterKeyType(EnterKeyType.Search)
        .defaultFocus(true)
        .onChange((v: string) => { this.query = v; })
        .onSubmit(() => {
          if (this.query.trim().length === 0) return;
          const r: CallResult = Core.send('search.build', { 'q': this.query.trim() } as Record<string, string>);
          if (r.ok) {
            this.engineUrl = r.engineUrl ?? '';
            this.searchUrl = this.engineUrl;
            this.pinned = r.pinned ?? [];
            this.webController.loadUrl(this.searchUrl);
          }
        })
      Text('✕').fontSize(20).padding(10).onClick(() => { this.searchOpen = false; })
    }.width('100%').padding({ left: 12, right: 12 })
  }

  @Builder
  searchPane() {
    Column() {
      Scroll() {
        Row({ space: 6 }) {
          Text('置顶：').fontSize(13).fontColor(Tokens.secondaryLabel)
          ForEach(this.pinned, (p: PinnedSource) => {
            Button((p.tier === 1 ? '★ ' : '') + p.name).fontSize(13).height(32)
              .backgroundColor(this.searchUrl === p.url ? Tokens.accent : Tokens.surface)
              .fontColor(this.searchUrl === p.url ? Color.White : Tokens.label)
              .onClick(() => { this.searchUrl = p.url; this.webController.loadUrl(p.url); })
          })
          Button('全部结果').fontSize(13).height(32).onClick(() => { this.searchUrl = this.engineUrl; this.webController.loadUrl(this.engineUrl); })
        }.padding({ left: 12, right: 12 })
      }.scrollable(ScrollDirection.Horizontal).height(44)
      Web({ src: this.searchUrl, controller: this.webController }).javaScriptAccess(true).domStorageAccess(true).layoutWeight(1)
    }.width('100%').height('100%')
  }

  // 危险信号横幅（UI-66）、模式状态（UI-74）、分病患建议（UI-59）
  @Builder
  banners() {
    Column({ space: 4 }) {
      if (this.snap?.recording.on && this.snap?.recording.healthy === false) {
        Text('⚠ 录音中断，正在自动恢复。录音开关仍开着；中断时段会在时间线上标出。').fontColor(Color.White)
          .fontWeight(FontWeight.Medium).padding(10).borderRadius(10).backgroundColor(Tokens.recording).width('100%')
      }
      if ((this.snap?.asr.gaps?.length ?? 0) > 0) {
        Text(`有 ${this.snap?.asr.gaps?.length} 段音频没来得及转写（录音原件完好）`).fontSize(13).fontColor(Tokens.danger)
      }
      ForEach(this.snap?.redFlags ?? [], (f: RedFlag, i: number) => {
        if (!f.ack) {
          Row() {
            Text('⚠ ' + f.text).fontColor(Color.White).fontWeight(FontWeight.Medium).layoutWeight(1)
            Button('已知悉').fontSize(13).backgroundColor('#33FFFFFF').onClick(() => Core.send('redflag.ack', { 'index': i } as Record<string, number>))
          }.width('100%').padding(10).borderRadius(10).backgroundColor(this.snap?.mode.active ? Tokens.danger : Tokens.greyed)
        }
      })
      if (this.snap?.mode.state === 'degraded') {
        Row() {
          Text('AI 暂不可用：已有 AI 内容保留并灰显。').fontSize(13).fontColor(Tokens.secondaryLabel).layoutWeight(1)
          Button('重试').fontSize(13).onClick(() => Core.send('mode.retry'))
        }.width('100%')
      }
      if (this.snap?.recording.on && !this.snap?.asr.ready) {
        Text('语音识别未就绪（⋯ → 下载识别模型）。录音照常保存。').fontSize(13).fontColor(Tokens.secondaryLabel)
      }
      if (this.snap?.split.suggestion) {
        Row({ space: 6 }) {
          Text(this.snap?.split.suggestion?.decision === 'back' ? `像是回到了病患 #${this.snap?.split.suggestion?.targetSeq}，并回去？` : '是否从这一句开始算新病患？')
            .fontSize(14).layoutWeight(1)
          Button('确认').fontSize(13).onClick(() => Core.send('split.accept'))
          Button('不用').fontSize(13).backgroundColor(Tokens.background).fontColor(Tokens.label).onClick(() => Core.send('split.dismiss'))
        }.width('100%').padding(10).backgroundColor(Tokens.surface).borderRadius(10)
      }
    }.width('100%').padding({ left: 12, right: 12, top: 4 })
  }

  // 底栏（UI-82、UI-64）：基础模式不能打字；图片按钮保留
  private canType(): boolean {
    const m = this.snap?.mode;
    return m?.active === true && m?.hasKey === true;
  }

  @State voice: boolean = false;
  @State voiceCancel: boolean = false;
  private voiceUsed: boolean = false;
  private voiceOwnMic: boolean = false;
  private voiceDownY: number = 0;
  private voiceTimer: number = -1;

  private inputHint(): string {
    const m = this.snap?.mode;
    if (this.canType()) return '指挥AI工作  按住向AI口述指令';
    if (m?.aiEnabled === true && m?.hasKey === false && m?.degraded !== true) return '先配置 API';
    return '开启 AI 赋能后可用';
  }

  @Builder
  inputBar() {
    Row({ space: 8 }) {
      Text('图片').fontSize(14).fontColor(Tokens.accent).padding(8).bindMenu([
        { value: '拍照', action: () => this.addImage(true) },
        { value: '从相册选', action: () => this.addImage(false) }
      ])
      TextInput({ text: this.input, placeholder: this.inputHint() })
        .layoutWeight(1).enterKeyType(EnterKeyType.Send).enabled(this.canType())
        .onChange((v: string) => { if (this.canType()) this.input = v; })
        .onSubmit(() => this.submit())
      Text(this.voice ? (this.voiceCancel ? '松开取消' : '松开发送') : '发送')
        .fontColor(this.voice ? '#FFFFFF' : (this.canType() ? Tokens.accent : Tokens.secondaryLabel))
        .backgroundColor(this.voice ? (this.voiceCancel ? Tokens.danger : Tokens.accentAi) : Color.Transparent)
        .borderRadius(14).padding(8)
        .onClick(() => { if (!this.voiceUsed) this.submit(); this.voiceUsed = false; })
        .onTouch((e: TouchEvent) => this.voiceTouch(e))
    }.width('100%').padding(8).backgroundColor(Tokens.surface)
  }

  // UI-83：长按“发送”直接说话，松开发送，上滑取消
  voiceTouch(e: TouchEvent) {
    const y = e.touches.length > 0 ? e.touches[0].y : 0;
    if (e.type === TouchType.Down) {
      this.voiceDownY = y;
      this.voiceUsed = false;
      this.voiceTimer = setTimeout(() => this.voiceStart(), 500);
    } else if (e.type === TouchType.Move) {
      if (this.voice) this.voiceCancel = this.voiceDownY - y > 80;
    } else if (e.type === TouchType.Up || e.type === TouchType.Cancel) {
      clearTimeout(this.voiceTimer);
      if (this.voice) this.voiceStop();
    }
  }

  async voiceStart() {
    if (!this.canType()) { Core.toast(this.inputHint()); return; }
    if (!this.ctx || !(await Recorder.ensurePermission(this.ctx))) { Core.toast('需要麦克风权限才能语音输入'); return; }
    const r = Core.send('voice.begin');
    if (!r.ok) return;
    this.voice = true;
    this.voiceUsed = true;
    this.voiceCancel = false;
    this.voiceOwnMic = r.needCapture === true;
    if (this.voiceOwnMic) await Recorder.start(this.ctx);
  }

  async voiceStop() {
    this.voice = false;
    if (this.voiceOwnMic && this.ctx) await Recorder.stop(this.ctx);
    this.voiceOwnMic = false;
    Core.send('voice.end', { 'cancel': this.voiceCancel } as Record<string, boolean>);
  }

  submit() {
    const t = this.input.trim();
    if (!this.canType() || t.length === 0) return;
    Core.send('input.submit', { 'text': t, 'focusSection': this.view === 'emr' ? this.focusSection : '' } as Record<string, string>);
    this.input = '';
  }

  async addImage(camera: boolean) {
    if (!this.ctx) return;
    try {
      const path = camera ? await Images.fromCamera(this.ctx) : await Images.fromGallery(this.ctx);
      if (path.length > 0) Core.send('image.add', { 'path': path, 'source': camera ? 'camera' : 'gallery' } as Record<string, string>);
    } catch (e) {
      Core.toast(`取图失败：${e}`);
    }
  }

  openApi() {
    const r = Core.call('settings.get');
    const data = r.data as SettingsView;
    this.apiBase = data?.api?.baseUrl ?? '';
    this.apiModel = data?.api?.model ?? '';
    this.apiKey = '';
    const routes = data?.api?.vision?.routes ?? [];
    this.visionBase = routes.length > 0 ? routes[0].baseUrl ?? '' : '';
    this.visionModel = routes.length > 0 ? routes[0].model ?? '' : '';
    this.visionKey = '';
    this.sttBase = data?.api?.stt?.baseUrl ?? '';
    this.sttModel = data?.api?.stt?.model ?? '';
    this.sttKey = '';
    this.reviewBase = data?.api?.sttReview?.baseUrl ?? '';
    this.reviewModel = data?.api?.sttReview?.model ?? '';
    this.reviewKey = '';
    this.menuPage = 'api';
  }

  @Builder
  apiSheet() {
    Column({ space: 10 }) {
      Text('API（OpenAI 兼容接口）').fontSize(18).fontWeight(FontWeight.Medium)
      TextInput({ text: this.apiBase, placeholder: '服务地址，如 https://api.example.com/v1' }).onChange((v: string) => { this.apiBase = v; })
      TextInput({ text: this.apiKey, placeholder: '密钥（留空不修改）' }).type(InputType.Password).onChange((v: string) => { this.apiKey = v; })
      TextInput({ text: this.apiModel, placeholder: '模型' }).onChange((v: string) => { this.apiModel = v; })
      Text('语音转文字（AI 赋能模式优先用它，失败回退本地，DA-34）').fontSize(14).fontWeight(FontWeight.Medium)
      TextInput({ text: this.sttBase, placeholder: '服务地址，如 https://api.siliconflow.cn/v1' }).onChange((v: string) => { this.sttBase = v; })
      TextInput({ text: this.sttKey, placeholder: '密钥（留空不修改）' }).type(InputType.Password).onChange((v: string) => { this.sttKey = v; })
      TextInput({ text: this.sttModel, placeholder: '模型，如 FunAudioLLM/SenseVoiceSmall' }).onChange((v: string) => { this.sttModel = v; })
      Text('复核转写（8 秒内回填同一句，留空则不复核）').fontSize(14).fontWeight(FontWeight.Medium)
      TextInput({ text: this.reviewBase, placeholder: '复核服务地址' }).onChange((v: string) => { this.reviewBase = v; })
      TextInput({ text: this.reviewKey, placeholder: '复核密钥（留空不修改）' }).type(InputType.Password).onChange((v: string) => { this.reviewKey = v; })
      TextInput({ text: this.reviewModel, placeholder: '复核模型' }).onChange((v: string) => { this.reviewModel = v; })
      Text('视觉桥识图通道（主模型只认文字时用它读图，AG-46）').fontSize(14).fontWeight(FontWeight.Medium)
      TextInput({ text: this.visionBase, placeholder: '识图服务地址' }).onChange((v: string) => { this.visionBase = v; })
      TextInput({ text: this.visionModel, placeholder: '识图模型' }).onChange((v: string) => { this.visionModel = v; })
      TextInput({ text: this.visionKey, placeholder: '识图密钥（留空 = 用主模型密钥）' }).type(InputType.Password).onChange((v: string) => { this.visionKey = v; })
      Button('保存').onClick(() => {
        const route: Record<string, Object> = { 'name': this.visionModel, 'baseUrl': this.visionBase.trim(), 'model': this.visionModel.trim(),
          'apiKey': this.visionKey.trim(), 'useMainKey': true };
        const vision: Record<string, Object> = { 'routes': this.visionBase.trim().length > 0 ? [route] : [] };
        const stt: Record<string, string> = { 'baseUrl': this.sttBase.trim(), 'model': this.sttModel.trim(), 'apiKey': this.sttKey.trim() };
        const sttReview: Record<string, string> = { 'baseUrl': this.reviewBase.trim(), 'model': this.reviewModel.trim(), 'apiKey': this.reviewKey.trim() };
        const api: Record<string, Object> = { 'baseUrl': this.apiBase.trim(), 'apiKey': this.apiKey.trim(), 'model': this.apiModel.trim(), 'vision': vision, 'stt': stt, 'sttReview': sttReview };
        const patch: Record<string, Object> = { 'api': api };
        Core.send('settings.set', { 'patch': patch } as Record<string, Object>);
        this.menuPage = 'root';
      })
      if (this.modelProgress.length > 0) { Text(this.modelProgress).fontSize(13).fontColor(Tokens.secondaryLabel) }
    }.padding(20).alignItems(HorizontalAlign.Start)
  }

  openRecords() {
    const r = Core.call('encounter.list');
    this.records = (r.items ?? []) as RecordItem[];
    this.menuPage = 'records';
  }

  @Builder
  recordsSheet() {
    List({ space: 8 }) {
      ForEach(this.records, (e: RecordItem) => {
        ListItem() {
          Column({ space: 4 }) {
            Text(`#${e.seq} ${e.brief?.name ?? ''}  ${new Date(e.startedAt).toLocaleString()}`).fontWeight(FontWeight.Medium)
            Text(`主诉：${e.brief?.chief ?? ''}　诊断：${e.brief?.dx ?? ''}`).fontSize(14)
            Row({ space: 8 }) {
              Button('继续记录').fontSize(13).onClick(() => { Core.send('encounter.resume', { 'id': e.id } as Record<string, string>); this.menuPage = ''; })
              Button('关联到当前').fontSize(13).onClick(() => Core.send('link.add', { 'id': e.id } as Record<string, string>))
            }
          }.alignItems(HorizontalAlign.Start).padding(10).backgroundColor(Tokens.background).borderRadius(12).width('100%')
        }
      })
    }.padding(16)
  }

  // UI-78：⋯ 打开占约九成宽度的大面板；首页是两列大按钮，子页面在面板里打开
  @Builder
  menuPanel() {
    Row() {
      Column().layoutWeight(1).height('100%').backgroundColor('#55000000').onClick(() => { this.menuPage = ''; })
      Column({ space: 10 }) {
        Row({ space: 12 }) {
          Text(this.menuPage === 'root' ? '✕ 关闭' : '‹ 返回').fontColor(Tokens.accent)
            .onClick(() => { this.menuPage = this.menuPage === 'root' ? '' : 'root'; })
          Text(this.menuPage === 'api' ? 'API' : this.menuPage === 'records' ? '病患记录' : '更多').fontSize(20).fontWeight(FontWeight.Medium)
        }.width('100%')
        if (this.menuPage === 'root') {
          Grid() {
            ForEach(MENU_ITEMS, (m: MenuItem) => {
              GridItem() {
                Column({ space: 4 }) {
                  Text(m.name).fontSize(17).fontWeight(FontWeight.Medium)
                  Text(m.sub).fontSize(13).fontColor(Tokens.secondaryLabel)
                }.alignItems(HorizontalAlign.Start).padding(14).width('100%').height(96)
                .backgroundColor(Tokens.background).borderRadius(Tokens.radiusCard)
                .onClick(() => this.openMenu(m.id))
              }
            })
          }.columnsTemplate('1fr 1fr').rowsGap(10).columnsGap(10).layoutWeight(1)
        } else if (this.menuPage === 'api') {
          Scroll() { this.apiSheet() }.layoutWeight(1)
        } else if (this.menuPage === 'records') {
          this.recordsSheet()
        }
      }.width('90%').height('100%').padding({ left: 16, right: 16, top: 36, bottom: 16 }).backgroundColor(Tokens.surface)
    }.width('100%').height('100%')
  }

  openMenu(id: string) {
    if (id === 'records') this.openRecords();
    else if (id === 'api') this.openApi();
    else if (id === 'models') this.downloadModels();
    else if (id === 'evidence') this.verify();
    else Core.toast('辅助医学影像学模式暂未开放（PI-22）');
  }

  downloadModels() {
    if (!this.ctx) return;
    Core.toast('开始下载识别模型（约 280 MB，建议连 Wi-Fi）');
    Models.download(this.ctx, (s: string) => { this.modelProgress = s; Core.toast(s); }).catch((e: Error) => Core.toast(e.message));
  }

  verify() {
    const r = Core.call('evidence.verify');
    const d = r.data as VerifyView;
    AlertDialog.show({
      title: '录音证据校验',
      message: d?.ok ? `完整：共 ${d.segments} 段，哈希链连续。` : `发现异常分段：${JSON.stringify(d?.badSegments ?? [])}`,
      confirm: { value: '好', action: () => {} }
    });
  }
}

class MenuItem {
  id: string = '';
  name: string = '';
  sub: string = '';
  constructor(id: string, name: string, sub: string) { this.id = id; this.name = name; this.sub = sub; }
}
const MENU_ITEMS: MenuItem[] = [
  new MenuItem('records', '管理详情', '病患记录、继续记录、关联'), new MenuItem('api', 'API', '主模型与视觉桥识图通道'),
  new MenuItem('models', '本地缓存', '下载识别模型'), new MenuItem('evidence', '录音证据校验', '重算哈希链'),
  new MenuItem('imaging', '辅助医学影像学模式', '暂未开放')
];
interface RecordBrief { chief?: string; dx?: string; name?: string }
interface RecordItem { id: string; seq: number; startedAt: number; brief?: RecordBrief }
interface RouteView { baseUrl?: string; model?: string }
interface VisionView { routes?: RouteView[] }
interface SttView { baseUrl?: string; model?: string }
interface ApiView { baseUrl?: string; model?: string; vision?: VisionView; stt?: SttView; sttReview?: SttView }
interface SettingsView { api?: ApiView }
interface VerifyView { ok: boolean; segments: number; badSegments?: number[] }
