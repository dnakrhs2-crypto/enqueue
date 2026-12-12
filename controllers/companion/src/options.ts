import type { CompanionOptionValues, DropdownChoice, SomeCompanionFeedbackInputField } from '@companion-module/base'
import { strings } from '../generated/ui/strings.js'
import type { Projection, Snapshot } from '../generated/livemix/protocol.js'
import { AuxBinding, FxBinding, MicBinding } from '../generated/livemix/bindings.js'
import { ConnectionError } from '../generated/livemix/connection.js'
import type { Parameter } from './parameters.js'

export type Labels = typeof strings.ko | typeof strings.en
export type Options = CompanionOptionValues
export type Field = SomeCompanionFeedbackInputField
export const capabilities = {
  mic: 'mic', fx: 'fxOn', aux: 'auxOn', 'all-mics': 'mic',
  'mic-mute-group': 'muteGroups', 'fx-mute-group': 'muteGroups',
  'mic-mute-all': 'muteAll', 'fx-mute-all': 'muteAll',
  'plugin-group': 'pluginGroups', 'plugin-group-master': 'masterPluginGroups',
  'plugin-group-all': 'pluginGroupsEverywhere', 'plugin-window': 'pluginGroupWindows',
  'plugin-param': 'pluginParams', 'plugin-param-dial': 'pluginParams', 'plugin-default': 'pluginParams',
  'fx-send': 'sends', 'fx-send-step': 'sends', 'fx-pre-post': 'sends', status: '',
} as const
export type Kind = keyof typeof capabilities
export const kinds = Object.keys(capabilities) as Kind[]

export function names(t: Labels): Record<Kind, string> {
  return {
    mic: t.action, fx: t.fxAction, aux: t.auxAction, 'all-mics': t.allMics,
    'mic-mute-group': t.micMuteGroup, 'fx-mute-group': t.fxMuteGroup,
    'mic-mute-all': t.micMuteAll, 'fx-mute-all': t.fxMuteAll,
    'plugin-group': t.pluginGroup, 'plugin-group-master': t.pluginGroupMaster,
    'plugin-group-all': t.pluginGroupAll, 'plugin-window': t.pluginWindow,
    'plugin-param': t.pluginParam, 'plugin-param-dial': t.pluginParamDial,
    'plugin-default': `${t.pluginParam} · ${t.pressDefault}`,
    'fx-send': t.fxSend, 'fx-send-step': t.fxSendStep, 'fx-pre-post': `FX · ${t.prePost}`,
    status: t.statusAction,
  }
}

// A dropdown saves only its choice id. Keep the original name with the UUID across host restarts.
export const named = ({ id, name }: { id: string; name: string }) => JSON.stringify([id, name])

function origin(value: unknown): [string, string] {
  if (typeof value === 'string' && value) {
    const pair = JSON.parse(value)
    if (Array.isArray(pair) && typeof pair[0] === 'string' && typeof pair[1] === 'string') return [pair[0], pair[1]]
  }
  throw new ConnectionError('INVALID_SETTINGS')
}

function missing(status: 'duplicate' | 'missing'): never {
  throw new ConnectionError(status)
}

export class Bindings {
  private readonly mics = new Map<string, MicBinding>()
  private readonly effects = new Map<string, FxBinding>()
  private readonly auxes = new Map<string, AuxBinding>()
  private readonly pending = new Map<string, Options>()

  // Actions can be placed without any feedback, including before the first snapshot.
  subscribe(id: string, o: Options, s?: Snapshot) {
    if (!s) {
      this.pending.set(id, o)
      return
    }
    this.pending.delete(id)
    for (const kind of ['mic', 'fx', 'aux'] as const) {
      if (!o[kind] || o[kind] === 'all') continue
      try { this[kind](o, s) } catch { /* Report unresolved targets on use. */ }
    }
  }

  unsubscribe(id: string) { this.pending.delete(id) }

  // Resolve even when a button isn't pressed. A same-name replacement is eligible only at a session boundary.
  refresh(s: Snapshot) {
    for (const [id, o] of this.pending) this.subscribe(id, o, s)
    for (const bindings of [this.mics, this.effects, this.auxes]) {
      for (const b of bindings.values()) b.resolve(s)
    }
  }

  mic(o: Options, s: Snapshot) {
    const [channelId, channelName] = origin(o.mic), nameFallback = o.nameFallback !== false
    const key = JSON.stringify([o.mic, nameFallback])
    if (!this.mics.has(key)) this.mics.set(key, new MicBinding({ channelId, channelName, nameFallback }))
    const r = this.mics.get(key)!.resolve(s)
    return r.status === 'bound' ? r.channel : missing(r.status)
  }

  fx(o: Options, s: Snapshot) {
    const [fxId, fxName] = origin(o.fx), nameFallback = o.nameFallback !== false
    const key = JSON.stringify([o.fx, nameFallback])
    if (!this.effects.has(key)) this.effects.set(key, new FxBinding({ fxId, fxName, nameFallback }))
    const r = this.effects.get(key)!.resolve(s)
    return r.status === 'bound' ? r.fx : missing(r.status)
  }

  aux(o: Options, s: Snapshot) {
    const [auxId, auxName] = origin(o.aux), nameFallback = o.nameFallback !== false
    const key = JSON.stringify([o.aux, nameFallback])
    if (!this.auxes.has(key)) this.auxes.set(key, new AuxBinding({ auxId, auxName, nameFallback }))
    const r = this.auxes.get(key)!.resolve(s)
    return r.status === 'bound' ? r.aux : missing(r.status)
  }
}

function dropdown(id: string, label: string, choices: DropdownChoice[], fallback: string | number = ''): Field {
  return { id, label, type: 'dropdown', choices, default: choices[0]?.id ?? fallback, disableAutoExpression: true }
}

export function fields(t: Labels, state: Projection | undefined, params: Parameter[]) {
  const targets = (items?: { id: string; name: string }[]) =>
    items?.map((c, i) => ({ id: named(c), label: `${i + 1} · ${c.name}` })) ?? []
  const mic = dropdown('mic', t.microphone, targets(state?.channels))
  const fx = dropdown('fx', t.fxChannel, targets(state?.fx))
  const aux = dropdown('aux', t.auxChannel, targets(state?.auxes))
  const parameter = dropdown('parameter', t.paramLabel, params.map(p => ({ id: p.id, label: p.label })))
  for (const field of [mic, fx, aux, parameter]) field.allowInvalidValues = true
  const group = dropdown('group', t.group, [1, 2, 3, 4, 5].map(id => ({ id, label: String(id) })))
  const fallback: Field = { type: 'checkbox', id: 'nameFallback', label: t.fallback, default: true }
  const mode = (...pairs: [string, string][]) => dropdown('mode', t.mode, pairs.map(([id, label]) => ({ id, label })))
  const toggle = mode(['toggle', t.toggle], ['on', t.on], ['off', t.off])
  const mute = mode(['toggle', t.toggle], ['mute', t.mute], ['unmute', t.unmute])
  const window = mode(['toggle', t.windowToggle], ['open', t.windowOpen], ['close', t.windowClose])
  const direction = mode(['up', t.increase], ['down', t.decrease])
  const step = (dial: boolean) => dropdown('step', t.step,
    (dial ? [1, 5] : [5, 1, 10]).map(id => ({ id, label: `${id}%` })))
  const value: Field = { type: 'number', id: 'value', label: t.targetValue, min: 0, max: 100,
    default: 50, step: 0.01, isVisibleExpression: '$(options:mode) == "set"' }
  const adjust = (param: boolean): Field[] => {
    const modes: [string, string][] = [['up', t.increase], ['down', t.decrease], ['set', t.setValue]]
    if (param) modes.push(['next', t.nextValue])
    const by = step(param)
    by.isVisibleExpression = '$(options:mode) == "up" || $(options:mode) == "down"'
    return [mode(...modes), by, value]
  }
  const send = [mic, fx, fallback]
  const origin: Field = { type: 'textinput', id: 'parameterOrigin', label: t.paramLabel,
    default: '', disableAutoExpression: true, isVisibleExpression: 'false' }
  const plugin = [parameter, fallback, origin]
  const windowMic = dropdown('mic', t.microphone, [{ id: 'all', label: t.allMicsShort }, ...targets(state?.channels)])
  windowMic.allowInvalidValues = true
  const options: Record<Kind, Field[]> = {
    mic: [mic, fallback, toggle], fx: [fx, fallback, toggle], aux: [aux, fallback, toggle],
    'all-mics': [toggle], 'mic-mute-group': [mute], 'fx-mute-group': [mute],
    'mic-mute-all': [mute], 'fx-mute-all': [mute],
    'plugin-group': [mic, fallback, group, toggle], 'plugin-group-master': [group, toggle],
    'plugin-group-all': [group, toggle],
    'plugin-window': [windowMic, fallback, group, window],
    'fx-send': [...send, direction, step(true)], 'fx-send-step': [...send, ...adjust(false)],
    'fx-pre-post': send,
    'plugin-param': [...plugin, ...adjust(true)], 'plugin-param-dial': [...plugin, direction, step(true)],
    'plugin-default': plugin,
    status: [dropdown('display', t.display, [
      { id: 'connection', label: t.connection }, { id: 'session', label: t.session }, { id: 'audio', label: t.audio },
    ])],
  }
  return options
}
