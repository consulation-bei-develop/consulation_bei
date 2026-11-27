// 主干 C 接口的 ArkTS 声明（AR-56）
export const create: (config: string, onEvent: (json: string) => void,
  onHttp: (id: number, request: string) => void, onOcr: (id: number, path: string) => void) => number;
export const call: (handle: number, request: string) => string;
export const feedAudio: (handle: number, pcm: ArrayBuffer) => void;
export const httpDone: (handle: number, id: number, status: number, body: string) => void;
export const ocrDone: (handle: number, id: number, text: string) => void;
