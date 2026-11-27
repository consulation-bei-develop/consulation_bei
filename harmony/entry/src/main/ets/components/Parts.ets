// 工作台各区块（与 Android 腿共用同一份界面规格 UI-*）
import { common } from '@kit.AbilityKit';
import { Core } from '../common/Core';
import { Outbox, Player } from '../common/Media';
import { Tokens } from '../common/Tokens';
import { Bubble, FollowGroup, ImageItem, SECTION_NAMES, Section, Snap, Utterance } from '../common/Model';
import { ConflictGroup as ConflictGroupView, WithRef as WithView, Suspect as SuspectView, Ref as RefView, TimePoint as TimePointView } from '../common/Model';

export function roleColor(label: string, speaker: number): string {
  if (label.startsWith('医')) return Tokens.roleDoctor;
  if (label.startsWith('护')) return Tokens.roleNurse;
  if (label.startsWith('患')) return Tokens.rolePatient;
  if (label.startsWith('家属')) return Tokens.roleFamily;
  if (label.startsWith('外放') || label.startsWith('其他') || label === '未知') return Tokens.roleOther;
  return Tokens.roleNumbered[Math.max(0, speaker - 1) % Tokens.roleNumbered.length];
}

class Piece {
  text: string = '';
  bg: string = '';
}

/** UI-22：把一句话按高亮切成若干段。 */
function pieces(u: Utterance): Piece[] {
  const marks: Piece[] = [];
  let rest = u.text;
  const hl = u.highlights ?? [];
  while (rest.length > 0) {
    let best = -1;
    let bestLen = 0;
    let bg = '';
    for (const h of hl) {
      const i = h.quote.length > 0 ? rest.indexOf(h.quote) : -1;
      if (i >= 0 && (best < 0 || i < best)) {
        best = i;
        bestLen = h.quote.length;
        bg = h.grey ? '#33AEAEB2' : h.orange > 0 ? Tokens.orange[h.orange] : h.green > 0 ? Tokens.green[h.green] : '#1F0A84FF';
      }
    }
    if (best < 0) {
      const p = new Piece();
      p.text = rest;
      marks.push(p);
      break;
    }
    if (best > 0) {
      const p = new Piece();
      p.text = rest.substring(0, best);
      marks.push(p);
    }
    const q = new Piece();
    q.text = rest.substring(best, best + bestLen);
    q.bg = bg;
    marks.push(q);
    rest = rest.substring(best + bestLen);
  }
  return marks;
}

@Component
export struct Tag {
  text: string = '';
  color: string = Tokens.accent;

  build() {
    Text(this.text).fontSize(12).fontColor(this.color).backgroundColor(this.color + '26')
      .borderRadius(6).padding({ left: 6, right: 6, top: 2, bottom: 2 })
  }
}

/** 左侧转录区（UI-18 ~ UI-22、UI-45、UI-47、UI-63 ~ UI-65）。 */
@Component
export struct TranscriptPane {
  @StorageLink('snap') snap: Snap | null = null;
  @StorageLink('partial') partial: string = '';
  @State menuFor: Utterance | null = null;
  @State stickBottom: boolean = true;
  private scroller: Scroller = new Scroller();
  private lastCount: number = -1;
  private lastOffset: number = 0;

  build() {
    Column() {
      List({ space: 6, scroller: this.scroller }) {
        ForEach(this.snap?.utterances ?? [], (u: Utterance) => {
          ListItem() { this.row(u) }
        }, (u: Utterance) => u.id + (u.label ?? '') + (u.highlights?.length ?? 0) + u.text)
        if (this.partial.length > 0) {
          ListItem() { Text(this.partial).fontSize(15).fontColor(Tokens.greyed).fontStyle(FontStyle.Italic) }
        }
      }
      .layoutWeight(1)
      .onAppear(() => this.scroller.scrollEdge(Edge.Bottom))
      .onDidScroll((offset: number, state: ScrollState) => {
        if ((state === ScrollState.Scroll || state === ScrollState.Fling) && offset + 8 < this.lastOffset) this.stickBottom = false
        this.lastOffset = offset
      })
      .onReachEnd(() => { this.stickBottom = true })
    }
    .backgroundColor(Tokens.surface).borderRadius(Tokens.radiusCard).padding(8)
    .bindSheet(this.menuFor !== null, this.menu(), { height: SheetSize.MEDIUM, onDisappear: () => { this.menuFor = null; } })
  }

  aboutToUpdate(): void {
    const n = (this.snap?.utterances?.length ?? 0) + (this.partial.length > 0 ? 1 : 0)
    if (this.lastCount >= 0 && n !== this.lastCount && this.stickBottom) this.scroller.scrollEdge(Edge.Bottom)
    this.lastCount = n
  }

  @Builder
  row(u: Utterance) {
    if (u.kind === 'mark') {
      Tag({ text: `⚑ 标记 ${new Date(u.start).toLocaleTimeString()}`, color: Tokens.danger })
    } else if (u.kind === 'image') {
      ImageRow({ imageId: u.id })
    } else {
      Row({ space: 6 }) {
        if ((u.label ?? '').length > 0) { // DA-29：基础模式不显示角色
          Tag({ text: u.label ?? '', color: u.labelGrey ? Tokens.greyed : roleColor(u.label ?? '', u.speaker ?? 0) }).width(54)
        }
        Column() {
          Text() {
            ForEach(pieces(u), (p: Piece) => {
              Span(p.text).textBackgroundStyle({ color: p.bg.length > 0 ? p.bg : Color.Transparent, radius: 4 })
            })
          }.fontSize(16).fontColor(u.low ? Tokens.greyed : Tokens.label)
          if (u.review === 'timeout') { Tag({ text: '待核', color: Tokens.greyed }) }
          if (u.low) { Tag({ text: '听不清', color: Tokens.greyed }) }
        }.alignItems(HorizontalAlign.Start).layoutWeight(1)
      }
      .width('100%').alignItems(VerticalAlign.Top)
      .onClick(() => {
        const clip: Record<string, Object> = { 'utteranceId': u.uid ?? u.id };
        if (u.part) { clip['from'] = u.start; clip['to'] = u.end; } // DA-30：拆开的段只播这一段
        const r = Core.send('audio.clip', clip);
        if (r.ok && r.path) Player.play(r.path);
      })
      .gesture(LongPressGesture().onAction(() => { this.menuFor = u; }))
    }
  }

  @Builder
  menu() {
    Column({ space: 4 }) {
      if (this.menuFor !== null) {
        Text(this.menuFor.text).fontSize(14).fontColor(Tokens.secondaryLabel).maxLines(2)
        Text('加入病历段落：').fontSize(14).fontWeight(FontWeight.Medium)
        Flex({ wrap: FlexWrap.Wrap }) {
          ForEach(Object.keys(SECTION_NAMES), (k: string) => {
            Button(SECTION_NAMES[k]).fontSize(13).margin(3).backgroundColor(Tokens.background).fontColor(Tokens.label)
              .onClick(() => { Core.send('utterance.toEmr', { 'id': this.menuFor?.uid ?? this.menuFor?.id ?? '', 'section': k } as Record<string, string>); this.menuFor = null; })
          })
        }
        if (this.snap?.mode.active) { // DA-29：基础模式不分角色
          Text('角色改名（对该角色全部条目生效）：').fontSize(14).fontWeight(FontWeight.Medium)
          Row({ space: 6 }) {
            ForEach(['医1', '护1', '患1', '家属1'], (l: string) => {
              Button(l).fontSize(13).onClick(() => {
                Core.send('role.rename', { 'speaker': this.menuFor?.speaker ?? 0, 'label': l } as Record<string, Object>);
                this.menuFor = null;
              })
            })
          }
        }
        Button('从这一句开始属于新病患').fontSize(14).onClick(() => {
          Core.send('split.at', { 'utteranceId': this.menuFor?.uid ?? this.menuFor?.id ?? '' } as Record<string, string>); this.menuFor = null;
        })
      }
    }.padding(16).alignItems(HorizontalAlign.Start)
  }
}

@Component
struct ImageRow {
  @StorageLink('snap') snap: Snap | null = null;
  @StorageLink('abilityContext') ctx: common.UIAbilityContext | null = null;
  imageId: string = '';

  img(): ImageItem | undefined {
    return (this.snap?.images ?? []).find((i: ImageItem) => i.id === this.imageId);
  }

  build() {
    Column({ space: 4 }) {
      Row({ space: 8 }) {
        Image(this.img()?.path ? 'file://' + this.img()?.path : '').width(72).height(72).objectFit(ImageFit.Cover).borderRadius(8)
        Column({ space: 4 }) {
          Button(this.img()?.ocrStatus === 'running' ? '识字中…' : '本地识字').fontSize(13)
            .onClick(() => Core.send('image.ocr', { 'id': this.imageId } as Record<string, string>))
          if (this.snap?.mode.active) {
            Button(this.img()?.aiStatus === 'running' ? '识图中…' : 'AI 识图').fontSize(13).onClick(() => this.vision())
          }
        }
      }
      if ((this.img()?.ocr ?? '').length > 0) { Text('识别文字：' + this.img()?.ocr).fontSize(14) }
      if ((this.img()?.ai ?? '').length > 0) { Text('AI 识图：' + this.img()?.ai).fontSize(14) }
    }.padding(8).backgroundColor(Tokens.background).borderRadius(12).alignItems(HorizontalAlign.Start)
  }

  // UI-72、UI-73
  vision() {
    const r = Core.send('image.vision', { 'id': this.imageId } as Record<string, string>, true);
    if (r.error === 'need_warning') {
      AlertDialog.show({
        title: 'AI 识图', message: '图片会发送到 AI 服务处理，请不要上传包含患者姓名、证件号、电话等个人隐私的图片。',
        primaryButton: { value: '取消', action: () => {} },
        secondaryButton: { value: '我已知悉，继续', action: () => { Core.send('image.visionAck'); this.vision(); } }
      });
    } else if (r.error === 'model_no_vision') {
      AlertDialog.show({ title: '当前模型不支持识图', message: '可以在 ⋯ → API 换成支持识图的模型，或配置视觉插件。', confirm: { value: '知道了', action: () => {} } });
    }
  }
}

/** 右侧关键词气泡区（UI-23 ~ UI-27、UI-41、UI-42）。 */
@Component
export struct BubblePane {
  @StorageLink('snap') snap: Snap | null = null;
  @State followFor: string = '';
  @State flow: number = 0;
  @State showAccepted: boolean = false;
  private timer: number = -1;

  aboutToAppear() {
    // 两色流动（约 3 秒一圈）
    this.timer = setInterval(() => { animateTo({ duration: Tokens.motionFlowCycleMs / 2 }, () => { this.flow = this.flow === 0 ? 1 : 0; }); }, Tokens.motionFlowCycleMs / 2);
  }

  aboutToDisappear() {
    clearInterval(this.timer);
  }

  list(kind: string): Bubble[] {
    const all = this.snap?.bubbles ?? [];
    if (kind === 'accepted') return all.filter((b: Bubble) => b.status === 'accepted');
    return all.filter((b: Bubble) => b.status === 'pending' && (kind === 'other' ? (b.kind !== 'suspect' && b.kind !== 'exam') : b.kind === kind));
  }

  build() {
    Stack({ alignContent: Alignment.Bottom }) {
      List({ space: 6 }) {
        if (!(this.snap?.coloringActive ?? false)) {
          ListItem() { Text('关键词超过 3 个后开始上色').fontSize(12).fontColor(Tokens.secondaryLabel) }
        }
        if ((this.snap?.mode.active ?? false) && this.list('suspect').length + this.list('exam').length + this.list('other').length === 0) {
          ListItem() { this.standby() } // UI-84：没有待处理气泡时留“待命中”
        }
        ForEach(this.list('suspect').concat(this.list('exam')).concat(this.list('other')), (b: Bubble) => {
          ListItem() { this.chip(b) }
        }, (b: Bubble) => `${b.id}-${b.green}-${b.orange}-${b.grey}-${b.status}`)
        ListItem() {
          Text(`已加入病历（${this.list('accepted').length}）${this.showAccepted ? '▲' : '▼'}`).fontSize(13).fontColor(Tokens.secondaryLabel)
            .onClick(() => { this.showAccepted = !this.showAccepted; })
        }
        if (this.showAccepted) {
          ForEach(this.list('accepted'), (b: Bubble) => { ListItem() { this.chip(b) } }, (b: Bubble) => b.id + 'a')
        }
      }.width('100%').height('100%')
      if (this.followFor.length > 0) {
        this.followPanel()
      }
    }.backgroundColor(Tokens.surface).borderRadius(Tokens.radiusCard).padding(8)
  }

  // UI-84、UI-85：两行式气泡；级别只靠颜色，级数放大成同色相底纹；右上角保留色弱图标
  line2(b: Bubble): string {
    let t = '';
    if (b.status === 'accepted') t = `已加入病历 · ${SECTION_NAMES[b.section ?? ''] ?? ''}`;
    else if (b.kind === 'exam') t = (b.basis ?? '').length > 0 ? `依据：${b.basis}` : '建议完善';
    else if (b.kind === 'suspect') t = (b.basis ?? '').length > 0 ? `支撑：${b.basis}` : '点选后推出检查建议';
    else if (b.orange > 0 && b.conflictsWith.length > 0) {
      const other = (this.snap?.bubbles ?? []).find((x: Bubble) => x.id === b.conflictsWith[0].id);
      t = `与“${other?.text ?? ''}”说法不一`;
    } else t = SECTION_NAMES[b.section ?? ''] ?? '';
    return b.mustExclude ? `治疗前须排除 · ${t}` : t;
  }

  digitColor(hex: string, n: number): string {
    const v = parseInt(hex.substring(1), 16);
    const k = n >= 8 ? 0.22 : -0.16;
    const ch = (c: number): number => Math.round(k > 0 ? c + (255 - c) * k : c * (1 + k));
    const r = ch((v >> 16) & 255), g = ch((v >> 8) & 255), bl = ch(v & 255);
    return '#' + ((1 << 24) + (r << 16) + (g << 8) + bl).toString(16).substring(1);
  }

  @Builder
  chip(b: Bubble) {
    Stack({ alignContent: Alignment.End }) {
      if (!b.grey && b.kind !== 'suspect' && b.kind !== 'exam' && (b.green > 0 || b.orange > 0)) {
        Row() {
          if (b.green > 0 && b.orange > 0) {
            Text(`${b.green}`).fontSize(54).fontWeight(FontWeight.Bold).fontColor(this.digitColor(Tokens.green[b.green], b.green))
              .layoutWeight(1).textAlign(TextAlign.End)
          }
          Text(`${b.orange > 0 ? b.orange : b.green}`).fontSize(54).fontWeight(FontWeight.Bold)
            .fontColor(b.orange > 0 ? this.digitColor(Tokens.orange[b.orange], b.orange) : this.digitColor(Tokens.green[b.green], b.green))
            .layoutWeight(1).textAlign(TextAlign.End)
        }.width('100%').padding({ right: 4 })
      }
      Row() {
        Column({ space: 2 }) {
          Text((b.kind === 'suspect' ? '◇ ' : b.kind === 'exam' ? '⚗ ' : b.kind === 'manual' ? '✎ ' : '') + b.text)
            .fontSize(15).fontWeight(FontWeight.Medium).maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
            .fontColor(b.grey ? Tokens.secondaryLabel : (Math.max(b.green, b.orange) >= 8 ? '#FFFFFF' : (b.kind === 'suspect' ? Tokens.accentAi : Tokens.label)))
          Text(this.line2(b)).fontSize(12).maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
            .fontColor(!b.grey && Math.max(b.green, b.orange) >= 8 ? '#D9FFFFFF' : Tokens.secondaryLabel)
        }.layoutWeight(1).alignItems(HorizontalAlign.Start)
        Column() {
          Row({ space: 2 }) {
            if (b.orange > 0) { Text('⚠').fontSize(11).fontColor(b.grey ? Tokens.greyed : '#B34700') }
            else if (b.green > 0) { Text('◆').fontSize(11).fontColor(b.grey ? Tokens.greyed : '#1E8536') }
            if (b.status !== 'accepted') {
              Text('✕').fontSize(13).fontColor(Tokens.secondaryLabel).padding(4)
                .onClick(() => Core.send('bubble.reject', { 'id': b.id } as Record<string, string>))
            }
          }
        }.height('100%').justifyContent(FlexAlign.Start).margin({ right: 30 })
      }.width('100%').height('100%').padding({ left: 10, top: 6 })
    }
    .width('100%').height(58).clip(true).borderRadius(Tokens.radiusBubble)
    .border(b.kind === 'suspect' ? { width: 1.5, color: Tokens.accentAi, style: BorderStyle.Dashed } : { width: 0 })
    .linearGradient({
      angle: 90,
      colors: b.green > 0 && b.orange > 0 && !b.grey
        ? [[Tokens.green[b.green], 0.0], [Tokens.orange[b.orange], 0.35 + 0.3 * this.flow], [Tokens.green[b.green], 1.0]]
        : [[this.fill(b), 0.0], [this.fill(b), 1.0]]
    })
    .onClick(() => {
      if (b.status === 'accepted') return;
      if (b.orange > 0 && !b.grey) {
        this.followFor = b.id; // UI-41：点橘色只弹追问方向（OQ-31）
        Core.send('bubble.followups', { 'id': b.id } as Record<string, string>);
      } else {
        Core.send('bubble.accept', { 'id': b.id } as Record<string, string>);
      }
    })
  }

  @Builder
  standby() {
    Column({ space: 2 }) {
      Text('待命中').fontSize(15).fontWeight(FontWeight.Medium).fontColor(Tokens.greyed)
      Text('听到症状后在这里出现').fontSize(12).fontColor(Tokens.greyed)
    }.width('100%').height(58).padding({ left: 10, top: 6 }).alignItems(HorizontalAlign.Start)
    .borderRadius(Tokens.radiusBubble).border({ width: 1, color: Tokens.greyed, style: BorderStyle.Dashed })
  }

  fill(b: Bubble): string {
    if (b.grey) return Tokens.background;
    if (b.orange > 0) return Tokens.orange[b.orange];
    if (b.green > 0) return Tokens.green[b.green];
    return Tokens.background;
  }

  @Builder
  followPanel() {
    Column({ space: 6 }) {
      Text('建议追问方向').fontSize(16).fontWeight(FontWeight.Medium)
      if (this.snap?.followups[this.followFor] === undefined) {
        Text('AI 生成中……').fontColor(Tokens.secondaryLabel)
      }
      ForEach(this.snap?.followups[this.followFor] ?? [], (g: FollowGroup) => {
        Column({ space: 4 }) {
          ForEach(g.directions, (d: string) => { Text('• ' + d).fontSize(15) })
          Button('已问').fontSize(13).onClick(() => Core.send('conflict.asked', { 'id': g.conflictId } as Record<string, string>))
        }.alignItems(HorizontalAlign.Start).padding(8).backgroundColor(Tokens.background).borderRadius(12).width('100%')
      })
      Button('收起').fontSize(13).backgroundColor(Tokens.background).fontColor(Tokens.label).onClick(() => { this.followFor = ''; })
    }
    .width('100%').padding(12).backgroundColor(Tokens.surface).borderRadius({ topLeft: 20, topRight: 20 })
    .shadow({ radius: 12, color: '#33000000' }).alignItems(HorizontalAlign.Start)
  }
}

/** 病历工作台（UI-49 ~ UI-57、UI-62）。 */
@Component
export struct EmrWorkbench {
  @StorageLink('snap') snap: Snap | null = null;
  @StorageLink('focusSection') focusSection: string = '';
  @StorageLink('abilityContext') ctx: common.UIAbilityContext | null = null;
  @State tool: string = '';
  @State toolbarOpen: boolean = false;
  @State focusHalf: string = ''; // UI-75：正在操作的半区适当放大

  hasAiArea(): boolean {
    const s = this.snap;
    return s !== null && (s.mode.active || s.suspects.length > 0 || s.conflictGroups.length > 0);
  }

  build() {
    Stack({ alignContent: Alignment.Start }) {
      Column({ space: 8 }) {
        if (this.hasAiArea()) {
          Scroll() {
            Column({ space: 6 }) {
              if ((this.snap?.conflictGroups.length ?? 0) > 0) {
                Text('⚠ 未消解的冲突').fontColor('#B34700').fontWeight(FontWeight.Medium)
                ForEach(this.snap?.conflictGroups ?? [], (g: ConflictGroupView) => {
                  Text(`${g.text}（橘${g.orange}） ↔ ` + g.with.map((w: WithView) => `${w.text}（橘${w.level}）`).join('、')).fontSize(14)
                })
              }
              Text('疑似疾病').fontWeight(FontWeight.Medium)
              ForEach(this.snap?.suspects ?? [], (sp: SuspectView) => {
                Column() {
                  Text(`${sp.accepted ? '●' : '○'} 疑似 ${sp.disease}${sp.fromSummary ? '（AI 汇总）' : ''}`).fontSize(15)
                    .fontColor(sp.grey ? Tokens.secondaryLabel : Tokens.label)
                  if (sp.supporting.length > 0) {
                    Text('支撑症状：' + sp.supporting.map((r: RefView) => r.text).join('、')).fontSize(13).fontColor(Tokens.secondaryLabel)
                  }
                }.alignItems(HorizontalAlign.Start)
              })
              if ((this.snap?.unassigned.length ?? 0) > 0) {
                Text('未归属 / 弱归属症状').fontWeight(FontWeight.Medium)
                Text((this.snap?.unassigned ?? []).map((r: RefView) => r.text).join('、')).fontSize(14).fontColor(Tokens.secondaryLabel)
              }
              ForEach(this.snap?.timePoints ?? [], (t: TimePointView) => {
                Text(`${t.label}：${t.value}`).fontSize(14).fontColor(t.conflicting ? '#B34700' : Tokens.label)
              })
            }.alignItems(HorizontalAlign.Start).width('100%')
          }.layoutWeight(this.focusHalf === 'upper' ? 1.4 : this.focusHalf === 'lower' ? 0.7 : 1)
          .backgroundColor(Tokens.surface).borderRadius(Tokens.radiusCard).padding(10)
          .onTouch(() => { animateTo({ duration: Tokens.motionColorFadeMs }, () => { this.focusHalf = 'upper'; }); })
        }
        List({ space: 10 }) {
          ListItem() { Text(`病历（${this.snap?.emr.templateName ?? ''}）`).fontWeight(FontWeight.Medium) }
          ForEach(this.snap?.emr.sections ?? [], (sec: Section) => {
            ListItem() { SectionEditor({ sec: sec }) }
          }, (sec: Section) => sec.key + sec.text.length + sec.locked + (sec.aiPending ?? ''))
          ListItem() { Blank().height(80) }
        }.layoutWeight(1).backgroundColor(Tokens.surface).borderRadius(Tokens.radiusCard).padding(10)
        .onTouch(() => { animateTo({ duration: Tokens.motionColorFadeMs }, () => { this.focusHalf = 'lower'; }); })
      }.padding({ left: 41, right: 8 })
      // UI-54：左侧中段贴边的工具栏
      Row() {
        Text(this.toolbarOpen ? '◀' : '▶\n工\n具').fontSize(11).fontColor(Color.White).textAlign(TextAlign.Center)
          .width(33).height(67).backgroundColor(Tokens.accent).borderRadius({ topRight: 10, bottomRight: 10 }) // UI-79
          .onClick(() => { this.toolbarOpen = !this.toolbarOpen; })
        if (this.toolbarOpen) {
          Column() {
            ForEach(TOOLS, (t: ToolItem) => {
              Text(t.name).fontSize(15).padding({ left: 10, right: 10, top: 8, bottom: 8 })
                .onClick(() => { this.tool = t.id; this.toolbarOpen = false; this.runTool(t.id); })
            })
          }.backgroundColor(Tokens.surface).borderRadius(12).border({ width: 1, color: Tokens.separator }).padding(6)
        }
      }.alignItems(VerticalAlign.Center) // 展开收起时按钮位置不动
    }.width('100%').height('100%')
  }

  insert(fallback: string, add: string) {
    const key = this.focusSection.length > 0 ? this.focusSection : fallback;
    const sec = (this.snap?.emr.sections ?? []).find((x: Section) => x.key === key);
    if (!sec) return;
    if (sec.locked) { Core.toast(`“${sec.title}”已确认锁定，先解锁`); return; }
    const t = sec.text.length === 0 ? add : sec.text + (sec.text.endsWith('。') ? '' : '。') + add;
    Core.send('emr.setSection', { 'key': key, 'text': t } as Record<string, string>);
  }

  runTool(id: string) {
    if (id === 'time') {
      const d = new Date();
      const p = (n: number) => (n < 10 ? '0' : '') + n;
      this.insert('presentIllness', `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`);
    } else if (id === 'output') {
      this.output();
    } else if (id === 'check') {
      const r = Core.send('emr.check');
      const issues = r.issues ?? [];
      AlertDialog.show({ title: '完整性检查', message: issues.length === 0 ? '必填项都已填写。' : issues.map((i) => '• ' + i.issue).join('\n'), confirm: { value: '好', action: () => {} } });
    } else if (id === 'template') {
      const cur = this.snap?.emr.template ?? '';
      Core.send('emr.setTemplate', { 'id': cur === 'emergency-default' ? 'emergency-brief' : 'emergency-default' } as Record<string, string>);
    } else if (id === 'notice' || id === 'handover') {
      Core.send('doc.draft', { 'kind': id } as Record<string, string>);
      Core.toast('已开始起草，完成后在“医患沟通 / 处理意见”旁查看');
    }
  }

  /** CB-20：只能输出已确认段落。 */
  output() {
    const keys = (this.snap?.emr.sections ?? []).filter((s: Section) => s.text.length > 0).map((s: Section) => s.key);
    const r = Core.send('output.copyPage', { 'keys': keys } as Record<string, Object>);
    if (!r.ok || !this.ctx) return;
    Outbox.write(this.ctx, r.fileBase ?? 'bei', r.html ?? '', r.text ?? '').then((p: string) => {
      AlertDialog.show({
        title: '已生成复制页', message: `${p}\n1. 数据线连电脑，手机选“传输文件”。\n2. 在电脑上打开手机“下载”里的这份网页。\n3. 每段点“复制”，到 HIS 里粘贴，用完点“清空剪贴板”。`,
        confirm: { value: '好', action: () => {} }
      });
    });
  }
}


class ToolItem {
  id: string = '';
  name: string = '';
  constructor(id: string, name: string) { this.id = id; this.name = name; }
}

const TOOLS: ToolItem[] = [
  new ToolItem('template', '切换模板'), new ToolItem('output', '输出到电脑'), new ToolItem('time', '插入时间'),
  new ToolItem('check', '完整性检查'), new ToolItem('notice', '告知记录'), new ToolItem('handover', '交接摘要')
];

@Component
struct SectionEditor {
  @Prop sec: Section;
  @StorageLink('focusSection') focusSection: string = '';
  @State text: string = '';
  private timer: number = -1;

  aboutToAppear() {
    this.text = this.sec.text;
  }

  build() {
    Column({ space: 4 }) {
      Row({ space: 6 }) {
        Text(this.sec.title + (this.sec.required ? ' *' : '')).fontSize(15).fontWeight(FontWeight.Medium)
        if (this.sec.source === 'ai') { Tag({ text: 'AI', color: Tokens.greyed }) }
        if (this.sec.locked) { Tag({ text: '已确认', color: Tokens.newSave }) }
        Blank()
        Button(this.sec.locked ? '解锁' : '确认').fontSize(13).height(28)
          .onClick(() => Core.send(this.sec.locked ? 'emr.unlock' : 'emr.confirm', { 'key': this.sec.key } as Record<string, string>))
      }.width('100%')
      TextArea({ text: this.text })
        .fontSize(16).enabled(!this.sec.locked)
        .constraintSize({ minHeight: (this.sec.lines ?? 3) * 24 + 20 }) // UI-76：按段落内容多少给默认行高
        .borderRadius(10).backgroundColor(this.sec.locked ? Tokens.background : Tokens.surface)
        .border({ width: 1, color: this.focusSection === this.sec.key ? Tokens.accent : Tokens.separator })
        .onChange((v: string) => {
          this.text = v;
          clearTimeout(this.timer);
          this.timer = setTimeout(() => Core.send('emr.setSection', { 'key': this.sec.key, 'text': v } as Record<string, string>), 800);
        })
        .onFocus(() => { this.focusSection = this.sec.key; })
      if (this.sec.aiPending !== undefined) {
        Column({ space: 4 }) {
          Text('AI 建议改为：').fontSize(13).fontColor(Tokens.accentAi)
          Text(this.sec.aiPending).fontSize(15)
          Row({ space: 8 }) {
            Button('采用').fontSize(13).onClick(() => Core.send('emr.acceptAi', { 'key': this.sec.key } as Record<string, string>))
            Button('忽略').fontSize(13).backgroundColor(Tokens.background).fontColor(Tokens.label)
              .onClick(() => Core.send('emr.dismissAi', { 'key': this.sec.key } as Record<string, string>))
          }
        }.padding(8).backgroundColor('#145E5CE6').borderRadius(10).alignItems(HorizontalAlign.Start).width('100%')
      }
    }.alignItems(HorizontalAlign.Start)
  }
}

