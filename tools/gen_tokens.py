#!/usr/bin/env python3
"""UI-38 / AR-64：data/design-tokens.json → Kotlin 与 ArkTS 常量（两条腿外观一致）。"""
import json, pathlib
root = pathlib.Path(__file__).resolve().parent.parent
t = json.loads((root / 'data/design-tokens.json').read_text(encoding='utf-8'))

def kc(h):  # #RRGGBB → 0xFFRRGGBB
    return '0xFF' + h.lstrip('#').upper()

kt = ['// 自动生成：tools/gen_tokens.py（来源 data/design-tokens.json），勿手改',
      'package com.consulationbei.app.ui.theme', '', 'import androidx.compose.ui.graphics.Color', '', 'object Tokens {']
for k, v in t['color'].items():
    if isinstance(v, list):
        kt.append(f'    val {k} = listOf(' + ', '.join(f'Color({kc(x)})' for x in v) + ')')
    else:
        kt.append(f'    val {k} = Color({kc(v)})')
kt.append('    val green = listOf(' + ', '.join(f'Color({kc(x)})' for x in t['greenScale']) + ')')
kt.append('    val orange = listOf(' + ', '.join(f'Color({kc(x)})' for x in t['orangeScale']) + ')')
for grp in ('radius', 'spacing', 'font', 'motion', 'layout'):
    for k, v in t[grp].items():
        kt.append(f'    const val {grp}{k[0].upper()}{k[1:]} = {v}')
kt.append('}')
out = root / 'android/app/src/main/java/com/consulationbei/app/ui/theme/Tokens.kt'
out.parent.mkdir(parents=True, exist_ok=True)
out.write_text('\n'.join(kt) + '\n', encoding='utf-8')

ets = ['// 自动生成：tools/gen_tokens.py（来源 data/design-tokens.json），勿手改', 'export class Tokens {']
for k, v in t['color'].items():
    if isinstance(v, list):
        ets.append(f'  static readonly {k}: string[] = [' + ', '.join(f"'{x}'" for x in v) + '];')
    else:
        ets.append(f"  static readonly {k}: string = '{v}';")
ets.append('  static readonly green: string[] = [' + ', '.join(f"'{x}'" for x in t['greenScale']) + '];')
ets.append('  static readonly orange: string[] = [' + ', '.join(f"'{x}'" for x in t['orangeScale']) + '];')
for grp in ('radius', 'spacing', 'font', 'motion', 'layout'):
    for k, v in t[grp].items():
        ets.append(f'  static readonly {grp}{k[0].upper()}{k[1:]}: number = {v};')
ets.append('}')
out2 = root / 'harmony/entry/src/main/ets/common/Tokens.ets'
out2.parent.mkdir(parents=True, exist_ok=True)
out2.write_text('\n'.join(ets) + '\n', encoding='utf-8')
print('tokens ->', out.relative_to(root), ',', out2.relative_to(root))
