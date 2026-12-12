import type { CompanionAdvancedFeedbackResult, CompanionButtonStyleProps } from '@companion-module/base'
import { palette, paramBar, splitUnit } from '../generated/ui/artwork.js'
import { fxMuteCause, micMuteCause, sendMuteCause } from '../generated/livemix/muted.js'
import { sendTarget } from '../generated/livemix/protocol.js'
import { groupMembers, required, type Actions } from './actions.js'
import type { Kind, Labels, Options } from './options.js'
import { matches, type Parameter } from './parameters.js'

export const rgb = (hex: string) => parseInt(hex.slice(1), 16)
type Color = typeof palette[keyof typeof palette]
const short = (text: string) => {
  const chars = Array.from(text.replace(/[\u0000-\u001f\u007f-\u009f]/g, ' ').trim())
  return chars.length > 10 ? chars.slice(0, 9).join('') + '…' : chars.join('')
}

// Companion 5 lays the text over the whole key and draws image buffers on top of it, so a fourth line of
// auto-sized text ran under the value bar. Parameter keys use 13 px text from the top instead, four lines
// above the bar. The lines are broken here, so Companion never wraps one again and pushes the last off the
// key: the value and the press badge keep their lines and the name gets what is left, at most two.
const PARAM_TEXT = { size: 13, alignment: 'center:top' } as const
// Companion re-wraps a line wider than about 5 em of this text (a 4.96 em line stays, a 5.17 em one wraps).
const LINE = 4.9
// Advance widths of Arimo Regular, the font Companion 5.1.4 draws key text in (Companion-sans), for ' '..'~'
// in 1/100 em, rounded up.
const ASCII = [
  28, 28, 36, 56, 56, 89, 67, 20, 34, 34, 39, 59, 28, 34, 28, 28, 56, 56, 56, 56, 56, 56, 56, 56, 56, 56, 28, 28, 59, 59, 59, 56,
  102, 67, 67, 73, 73, 67, 62, 78, 73, 28, 50, 67, 56, 84, 73, 78, 67, 78, 73, 67, 62, 73, 67, 95, 67, 67, 62, 28, 28, 28, 47, 56,
  34, 56, 56, 50, 56, 56, 28, 56, 56, 23, 23, 50, 23, 84, 56, 56, 56, 56, 34, 50, 28, 56, 50, 73, 50, 50, 50, 34, 26, 34, 59,
]
const em = (ch: string) => {
  const code = ch.codePointAt(0)!
  if (code >= 32 && code < 127) return ASCII[code - 32]! / 100
  if (code >= 0x1100 && code <= 0x11ff || code >= 0x3130 && code <= 0x318f || code >= 0xac00 && code <= 0xd7a3) return 0.92
  return 1   // Hangul comes from Noto Sans KR at 0.92 em; '…', CJK and full-width forms take 1 em, other letters less
}
const glyphs = (text: string) => Array.from(text.replace(/[\u0000-\u001f\u007f-\u009f\s]+/g, ' ').trim())
/** Cut text to `budget` em of the key font, ending in '…' when cut. */
function fit(text: string, budget = LINE) {
  const chars = glyphs(text)
  if (chars.reduce((sum, c) => sum + em(c), 0) <= budget) return chars.join('')
  const kept: string[] = []
  let used = em('…')
  for (const ch of chars) {
    if (used + em(ch) > budget) break
    kept.push(ch)
    used += em(ch)
  }
  return kept.join('').trimEnd() + '…'
}
/** Break text into at most `max` lines of the key, at spaces (inside a word longer than a line); the last line ends in '…' when text is left. */
function lines(text: string, max: number) {
  const out: string[] = []
  let rest = glyphs(text)
  while (rest.length && out.length < max) {
    let end = 0, used = 0
    while (end < rest.length && used + em(rest[end]!) <= LINE) used += em(rest[end++]!)
    if (end === rest.length || out.length === max - 1) {
      out.push(fit(rest.join('')))
      break
    }
    const space = rest.lastIndexOf(' ', end)
    const cut = space > 0 ? space : Math.max(1, end)
    out.push(rest.slice(0, cut).join('').trimEnd())
    rest = glyphs(rest.slice(cut).join(''))
  }
  return out
}

export function style(text: string, bg: Color = palette.lampOff): CompanionButtonStyleProps {
  const dark = bg === palette.lampOff || bg === palette.background || bg === palette.card2
  return { text, color: rgb(dark ? palette.text : palette.background), bgcolor: rgb(bg), size: 'auto', show_topbar: false }
}

function level(value: number, steps: number, image?: { width: number; height: number }, onAccent = false): CompanionAdvancedFeedbackResult {
  if (!image) return {}
  const width = Math.floor(image.width * 108 / 144), height = Math.max(1, Math.round(image.height * 7 / 144))
  const pixels = Buffer.alloc(width * height * 3, Buffer.from(palette.background.slice(1), 'hex'))
  paramBar(value, steps, 0, 0, width, height, (x, _y, w, _h, _r, color) => {
    // On a key lit in the accent colour the accent fill would vanish into the key, so it is drawn white there.
    const fill = onAccent && color === palette.accent ? palette.white : color
    for (let y = 0; y < height; y++) {
      for (let i = Math.round(x); i < Math.min(width, Math.round(x + w)); i++) {
        pixels.writeUIntBE(rgb(fill), (y * width + i) * 3, 3)
      }
    }
    return ''
  })
  return {
    imageBuffer: pixels.toString('base64'), imageBufferEncoding: { pixelFormat: 'RGB' },
    imageBufferPosition: { x: Math.floor((image.width - width) / 2), y: image.height - height - 1, width, height },
  }
}

const lamp = (on: boolean, color: Color = palette.lampOn) => on ? color : palette.lampOff
const onOff = (on: boolean) => on ? 'ON' : 'OFF'

export function feedback(actions: Actions, kind: Kind, o: Options, t: Labels,
  preview?: Parameter[], image?: { width: number; height: number }): CompanionAdvancedFeedbackResult {
  const { connection, bindings } = actions
  const s = connection.store.snapshot
  if (!s || !connection.ready) return style('LiveMix\nOFF', palette.background)
  if (!actions.supports(kind)) return style('LiveMix\n!', palette.warning)
  const state = s.state, index = Number(o.group)
  const switchStyle = (c: { name: string; on: boolean }, muted?: string, color?: Color) =>
    style(`${short(c.name)}\n${onOff(c.on)}` + (muted ? `\n${muted === 'all' ? t.mutedAll : t.muted}` : ''),
      muted ? palette.danger : lamp(c.on, color))
  try {
    switch (kind) {
      case 'mic': {
        const c = bindings.mic(o, s)
        return switchStyle(c, micMuteCause(state, c))
      }
      case 'fx': {
        const f = bindings.fx(o, s)
        return switchStyle(f, fxMuteCause(state, f), palette.accent)
      }
      case 'aux':
        return switchStyle(bindings.aux(o, s), undefined, palette.auxOn)
      case 'all-mics': {
        const count = state.channels.filter(c => c.on).length, total = state.channels.length
        return style(`${t.allMicsShort}\n${count}/${total}`, count && count < total ? palette.warning : lamp(!!count))
      }
      case 'mic-mute-all':
      case 'fx-mute-all':
      case 'mic-mute-group':
      case 'fx-mute-group': {
        const all = kind.endsWith('all'), mic = kind.startsWith('mic')
        const channels = mic ? state.channels : state.fx
        const count = all ? channels.length : channels.filter(c => c.muteGroup).length
        const muted = (all ? state.muteAll : state.muteGroups)[mic ? 'mic' : 'fx']
        return style(`${mic ? t.micGroup : 'FX'} ${all ? t.mutedAll : t.muted}\n${count} · ${muted ? 'MUTE' : 'OFF'}`,
          muted ? palette.danger : palette.lampOn)
      }
      case 'plugin-group':
      case 'plugin-group-all':
      case 'plugin-group-master':
      case 'plugin-window': {
        const master = kind === 'plugin-group-master'
        const c = kind === 'plugin-group' || (kind === 'plugin-window' && o.mic !== 'all') ? bindings.mic(o, s) : undefined
        const groups = master ? state.master.pluginGroups.filter(g => g.index === index) : groupMembers(state, index, c?.id)
        required(groups[0])
        const title = `${master ? t.master : c ? short(c.name) : t.allMicsShort} · ${index}`
        if (kind === 'plugin-window') {
          const mode = o.mode === 'open' ? t.windowOpen : o.mode === 'close' ? t.windowClose : t.windowToggle
          return style(`${title}\n${mode}`, palette.card2)
        }
        const count = groups.filter(g => !g.off).length
        const text = kind === 'plugin-group-all' ? `${count}/${groups.length}` : onOff(!!count)
        return style(`${title}\n${text}`, !count ? palette.danger : count < groups.length ? palette.warning : palette.accent)
      }
      case 'fx-send':
      case 'fx-send-step':
      case 'fx-pre-post': {
        const { send, channel, fx } = required(sendTarget(s, bindings.mic(o, s).id, bindings.fx(o, s).id))
        const pct = Math.round(send.amount * 100)
        const badge = kind === 'fx-pre-post' ? (send.pre ? 'PRE' : 'POST') : kind === 'fx-send' ? '' :
          o.mode === 'set' ? `=${o.value}%` : `${o.mode === 'up' ? '+' : '−'}${o.step}%`
        const muted = sendMuteCause(state, channel, fx)
        const color = muted ? palette.danger : lamp(kind === 'fx-pre-post' ? send.pre : pct > 0)
        return style(`${short(channel.name)}\n${short(fx.name)}\n${pct}% ${badge}`.trim(), color)
      }
      case 'plugin-param':
      case 'plugin-param-dial':
      case 'plugin-default': {
        const p = actions.params.current(o) ?? preview?.find(item => item.id === o.parameter)?.param
        if (!p) return style('?', palette.warning)
        const reset = kind === 'plugin-default', dial = kind === 'plugin-param-dial'
        const target = reset ? ('defaultValue' in p ? p.defaultValue : undefined) : o.mode === 'set' ? Number(o.value) / 100 : undefined
        const active = typeof target === 'number' && matches(p, target)
        const badge = dial ? '' : reset ? t.pressDefault : o.mode === 'next' ? t.nextValue : o.mode === 'set'
          ? `=${Math.round(Number(o.value))}%` : (o.mode === 'up' ? '+' : '−') + (p.steps ? '1' : `${o.step}%`)
        const color = reset && target === undefined && !preview ? palette.warning : active ? palette.accent : palette.card2
        const value = p.text ? splitUnit(p.text, p.label).join(' ').trim() : Math.round(p.value * 100) + '%'
        const press = badge ? lines(badge, 2) : []
        const text = [...lines(p.name, Math.min(2, 3 - press.length)), fit(value), ...press].join('\n')
        return { ...style(text, color), ...PARAM_TEXT, ...level(p.value, p.steps, image, color === palette.accent) }
      }
      case 'status':
        if (o.display === 'session') return style(short(state.session.name) + (state.session.dirty ? ' *' : ''), palette.lampOn)
        if (o.display === 'audio') return style(`${t.audio}\n${onOff(state.audio.running)}`, lamp(state.audio.running))
        return style('LiveMix\nON', palette.lampOn)
    }
  } catch {
    return style('?', palette.warning)
  }
}
