import type { CompanionPresetDefinitions, CompanionPresetSection, CompanionButtonStepActions } from '@companion-module/base'
import { groupMembers, type Actions } from './actions.js'
import { style } from './feedback.js'
import { named, names, type Kind, type Labels, type Options } from './options.js'
import { hash, type Parameter } from './parameters.js'

export function presets(actions: Actions, t: Labels, params: Parameter[]) {
  const definitions: CompanionPresetDefinitions = {}, sections: CompanionPresetSection[] = []
  const labels = names(t)
  function section(id: string, name: string) {
    const keys: string[] = []
    return (kind: Kind, key: string, title: string, options: Options, text = title) => {
      if (kind !== 'status' && !actions.supports(kind)) return
      if (!keys.length) sections.push({ id, name, definitions: keys })
      keys.push(key)
      const action = (mode?: string) => ({ actionId: kind, options: mode ? { ...options, mode } : options })
      const step: CompanionButtonStepActions = { down: [], up: [] }
      if (kind === 'fx-send' || kind === 'plugin-param-dial') {
        step.rotate_left = [action('down')]
        step.rotate_right = [action('up')]
      } else {
        step.down = [action()]
      }
      definitions[key] = {
        name: title, type: 'simple', style: style(text), steps: [step],
        feedbacks: [{ feedbackId: kind, options }],
      }
    }
  }
  const status = section('status', t.statusAction)
  for (const display of ['connection', 'session', 'audio'] as const) {
    status('status', `status_${display}`, t[display], { display })
  }
  const state = actions.connection.store.snapshot?.state
  if (state) {
    const mics = section('mic', t.micGroup), fx = section('fx', t.fxGroup), aux = section('aux', t.auxGroup)
    const mutes = section('mute', t.mute), groups = section('groups', t.pluginGroup)
    const windows = section('windows', t.pluginWindow), sends = section('send', t.fxSend)
    const toggle = { mode: 'toggle' }
    for (const c of state.channels) {
      const mic = { mic: named(c), nameFallback: true }
      mics('mic', `mic_${c.id}`, c.name, { ...mic, ...toggle })
      for (const { index } of c.pluginGroups) {
        const title = `${c.name} · ${t.group} ${index}`
        const opts = { ...mic, group: index, ...toggle }
        groups('plugin-group', `group_${c.id}_${index}`, title, opts)
        windows('plugin-window', `window_${c.id}_${index}`, title, opts)
      }
      for (const f of state.fx) {
        const options = { ...mic, fx: named(f) }, key = `send_${c.id}_${f.id}`, title = `${c.name} · ${f.name}`
        sends('fx-send', key, `${title} · ${t.fxSend}`, { ...options, step: 1, mode: 'up' }, title)
        for (const [mode, badge] of [['down', '−5%'], ['up', '+5%'], ['set', '50%']] as const) {
          sends('fx-send-step', `${key}_${mode}`, `${title} · ${badge}`, { ...options, mode, step: 5, value: 50 })
        }
        sends('fx-pre-post', `${key}_pre`, `${title} · ${t.prePost}`, options)
      }
    }
    mics('all-mics', 'all_mics', t.allMics, toggle)
    for (const f of state.fx) fx('fx', `fx_${f.id}`, f.name, { fx: named(f), nameFallback: true, ...toggle })
    for (const a of state.auxes) aux('aux', `aux_${a.id}`, a.name, { aux: named(a), nameFallback: true, ...toggle })
    for (const kind of ['mic-mute-all', 'fx-mute-all', 'mic-mute-group', 'fx-mute-group'] as const) {
      mutes(kind, kind, labels[kind], toggle)
    }
    for (let i = 1; i <= 5; i++) {
      const opts = { ...toggle, group: i }
      if (groupMembers(state, i).length) {
        const title = `${t.allMicsShort} · ${t.group} ${i}`
        groups('plugin-group-all', `group_all_${i}`, title, opts)
        windows('plugin-window', `window_all_${i}`, title, { ...opts, mic: 'all', nameFallback: true })
      }
      if (state.master.pluginGroups.some(g => g.index === i)) {
        groups('plugin-group-master', `group_master_${i}`, `${t.master} · ${t.group} ${i}`, opts)
      }
    }
    const plugins = section('params', t.pluginParam)
    for (const { id, origin, key, label, param } of params) {
      const options = { parameter: id, parameterOrigin: origin, nameFallback: true }
      plugins('plugin-param-dial', key, `${label} · ${t.pluginParamDial}`,
        { ...options, mode: 'up', step: 1 }, param.name)
      for (const mode of ['down', 'up', 'set', 'next'] as const) {
        if (mode === 'next' && !param.steps) continue
        const badge = mode === 'next' ? t.nextValue : mode === 'set' ? t.setValue : mode === 'down' ? t.decrease : t.increase
        // Companion replaces linked buttons when a definition reuses their preset ID.
        const presetId = mode === 'set' ? `${key}_set_${hash(String(param.value))}` : `${key}_${mode}`
        plugins('plugin-param', presetId, `${label} · ${badge}`,
          { ...options, mode, step: 1, value: param.value * 100 }, `${param.name}\n${badge}`)
      }
      plugins('plugin-default', `${key}_default`, `${label} · ${t.pressDefault}`, options, `${param.name}\n${t.pressDefault}`)
    }
  }
  return { sections, definitions }
}
