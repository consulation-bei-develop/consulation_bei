// 主干推送的工作台快照（AR-63），字段与 Android 腿 Snapshot.kt 一致
export interface Highlight { quote: string; bubbleId: string; green: number; orange: number; grey: boolean }

export interface Utterance {
  id: string; kind: string; text: string; label?: string; labelSource?: string; labelGrey?: boolean;
  speaker?: number; low: boolean; revised: boolean; start: number; end: number; highlights?: Highlight[]; uid?: string; part?: boolean;
  review?: string;
}

export interface ConflictRef { id: string; conflictId: string; level: number; reason: string }
export interface Detail { disease: string; level: number; reason: string }

export interface Bubble {
  id: string; text: string; kind: string; status: string; source: string; section?: string;
  green: number; orange: number; grey: boolean; conflictsWith: ConflictRef[]; detail?: Detail[];
  credibility?: string; basis?: string; mustExclude?: boolean; reappeared?: boolean; disease?: string; level?: number;
}

export interface Ref { id: string; text: string }
export interface Suspect { bubbleId?: string; disease: string; accepted: boolean; level?: number; supporting: Ref[]; grey: boolean; fromSummary?: boolean }
export interface WithRef { id: string; text: string; level: number; conflictId: string }
export interface ConflictGroup { bubbleId: string; text: string; orange: number; with: WithRef[]; grey: boolean }
export interface FollowGroup { conflictId: string; directions: string[] }
export interface Section { key: string; title: string; required: boolean; text: string; source: string; confirmed: boolean; locked: boolean; aiPending?: string; lines?: number }
export interface RedFlag { text: string; level: string; ack: boolean }
export interface TimePoint { label: string; value: string; conflicting: boolean }
export interface ImageItem { id: string; path: string; ocr: string; ocrStatus?: string; ai: string; aiStatus?: string }
export interface Brief { chief?: string; dx?: string }
export interface LinkRef { id: string; seq: number; startedAt: number; brief: Brief }
export interface Doc { title: string; text: string; source: string }
export interface Instruction { text: string; status: string; reply?: string }

export interface Mode { aiEnabled: boolean; degraded: boolean; active: boolean; state: string; agent: boolean; configured: boolean; hasKey?: boolean }
export interface Recording { on: boolean; since: number; needsNotice: boolean; healthy?: boolean; gaps?: object[] }
export interface Asr { ready: boolean; error: string; gaps?: object[] }
export interface Encounter { id: string; seq: number; title?: string; startedAt: number; links: LinkRef[] }
export interface Emr { template: string; templateName: string; sections: Section[] }
export interface SplitSuggestion { decision: string; atUtteranceId: string; targetSeq: number; confidence: number }
export interface Split { suggestion?: SplitSuggestion | null; last?: object | null }
export interface SnapSettings { visionWarned: boolean; autoSplit: boolean; devTools: boolean; visionSource: string }

export interface Snap {
  mode: Mode; recording: Recording; asr: Asr; partial: string; encounter: Encounter;
  utterances: Utterance[]; coloringActive: boolean; keywordCount: number; bubbles: Bubble[];
  followups: Record<string, FollowGroup[]>; suspects: Suspect[]; unassigned: Ref[]; conflictGroups: ConflictGroup[];
  redFlags: RedFlag[]; timePoints: TimePoint[]; images: ImageItem[]; emr: Emr; split: Split;
  busy: Record<string, boolean>; settings: SnapSettings; documents: Record<string, Doc>; instructionLog: Instruction[];
}

export interface CoreEvent { type: string; data?: Snap; text?: string }

export interface CallResult {
  ok: boolean; error?: string; data?: object; items?: object[]; path?: string; html?: string; text?: string;
  fileBase?: string; engineUrl?: string; pinned?: PinnedSource[]; issues?: Issue[]; score?: number; versions?: object[];
  needCapture?: boolean; // UI-83
}
export interface PinnedSource { tier: number; name: string; url: string }
export interface Issue { key: string; issue: string }

export const SECTION_NAMES: Record<string, string> = {
  'chiefComplaint': '主诉', 'presentIllness': '现病史', 'pastHistory': '既往史', 'allergy': '过敏史',
  'personalHistory': '个人史', 'physicalExam': '体格检查', 'auxExam': '辅助检查', 'diagnosis': '初步诊断',
  'plan': '处理意见', 'communication': '医患沟通', 'informant': '陈述者'
};
