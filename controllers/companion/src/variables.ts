import type { CompanionVariableDefinitions, CompanionVariableValues, InstanceBase } from '@companion-module/base'
import { fxMuteCause, micMuteCause } from '../generated/livemix/muted.js'
import type { Actions } from './actions.js'
import type { Labels } from './options.js'

export class Variables {
  private previous: CompanionVariableValues = {}
  private definitions: CompanionVariableDefinitions = {}

  update(host: InstanceBase, actions: Actions, t: Labels) {
    const values: CompanionVariableValues = {}, defs: CompanionVariableDefinitions = {}
    const add = (id: string, name: string, value: string | boolean | number | undefined) => {
      defs[id] = { name }
      values[id] = value
    }
    const { connection, params } = actions
    const s = connection.ready ? connection.store.snapshot?.state : undefined
    add('connected', t.connected, !!s)
    add('session_name', t.session, s?.session.name ?? '')
    add('session_dirty', t.session + ' *', s?.session.dirty ?? false)
    add('audio_running', t.audioRunning, s?.audio.running ?? false)
    if (s) {
      add('mic_count', t.micGroup, s.channels.length)
      add('mic_on_count', t.allMics + ' ON', s.channels.filter(c => c.on).length)
      for (const group of ['mic', 'fx'] as const) {
        const mic = group === 'mic', label = mic ? t.micMuteGroup : t.fxMuteGroup
        const items = mic ? s.channels : s.fx
        add(`${group}_group_count`, label + ' #', items.filter(c => c.muteGroup).length)
        add(`${group}_group_muted`, label, s.muteGroups[group])
        add(`${group}_mute_all`, mic ? t.micMuteAll : t.fxMuteAll, s.muteAll[group])
      }
      const counts = new Map<number, { on: number; total: number }>()
      s.channels.forEach((c, i) => {
        const base = `mic_${i + 1}`
        add(base + '_name', c.name, c.name)
        add(base + '_on', c.name + ' ON', c.on)
        add(base + '_mute_cause', c.name + ' MUTE', micMuteCause(s, c) ?? '')
        for (const g of c.pluginGroups) {
          add(`${base}_group_${g.index}_on`, `${c.name} · ${t.group} ${g.index}`, !g.off)
          const count = counts.get(g.index) ?? { on: 0, total: 0 }
          if (!g.off) count.on++
          count.total++
          counts.set(g.index, count)
        }
        for (const [j, fx] of s.fx.entries()) {
          const send = c.sends.find(item => item.fxId === fx.id) ?? { amount: 0, pre: false }
          const key = `send_${i + 1}_${j + 1}`, name = `${c.name} · ${fx.name}`
          add(key + '_pct', name + ' %', Math.round(send.amount * 100))
          add(key + '_pre', name + ' PRE', send.pre)
        }
      })
      for (const [index, count] of counts) {
        add(`group_${index}_on_count`, `${t.group} ${index} ON`, count.on)
        add(`group_${index}_count`, `${t.group} ${index} #`, count.total)
      }
      for (const g of s.master.pluginGroups) {
        add(`master_group_${g.index}_on`, `${t.master} · ${t.group} ${g.index}`, !g.off)
      }
      s.fx.forEach((f, i) => {
        add(`fx_${i + 1}_name`, f.name, f.name)
        add(`fx_${i + 1}_on`, f.name + ' ON', f.on)
        add(`fx_${i + 1}_mute_cause`, f.name + ' MUTE', fxMuteCause(s, f) ?? '')
      })
      s.auxes.forEach((a, i) => {
        add(`aux_${i + 1}_name`, a.name, a.name)
        add(`aux_${i + 1}_on`, a.name + ' ON', a.on)
      })
      for (const sub of params.active.values()) {
        const p = params.value(sub)
        if (!p) continue
        const key = sub.variable, name = p.name
        add(key + '_name', name, name)
        add(key + '_text', name + ' · ' + t.valueLabel, p.text)
        add(key + '_pct', name + ' %', Math.round(p.value * 100))
        add(key + '_unit', name + ' · ' + p.label, p.label)
        add(key + '_steps', name + ' · ' + t.step, p.steps)
        add(key + '_default', name + ' · ' + t.pressDefault, p.defaultValue !== undefined)
      }
    }
    const changed: CompanionVariableValues = {}
    for (const key of Object.keys(this.previous)) if (!(key in defs)) changed[key] = undefined
    for (const [key, value] of Object.entries(values)) if (value !== this.previous[key]) changed[key] = value
    if (JSON.stringify(defs) !== JSON.stringify(this.definitions)) host.setVariableDefinitions(defs)
    if (Object.keys(changed).length) host.setVariableValues(changed)
    this.previous = values
    this.definitions = defs
  }
}
