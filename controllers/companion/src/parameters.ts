import { createHash } from 'node:crypto'
import type { CompanionMigrationOptionValues } from '@companion-module/base'
import { ConnectionError, type LiveMixConnection } from '../generated/livemix/connection.js'
import { listParams, paramDetail, paramQueueKey, PluginParamWatch } from '../generated/livemix/plugin-params.js'
import {
  isChainRef, isPluginRef, isSlotRef, type ChainRef, type PluginChain, type PluginParam, type PluginRef,
  type PluginTarget, type Snapshot,
} from '../generated/livemix/protocol.js'
import type { Labels, Options } from './options.js'

export interface Parameter {
  id: string
  origin: string
  key: string
  label: string
  param: PluginParam
}

type Chain = ChainRef & { slots: (PluginRef & { params: PluginParam[] })[] }

export const hash = (value: string) => createHash('sha256').update(value).digest('hex').slice(0, 16)
export const variableId = (target: PluginTarget) => 'param_' + hash(paramQueueKey(target))

export async function catalog(connection: LiveMixConnection, t: Labels) {
  const sessionId = connection.store.snapshot!.sessionId
  const parameters: Parameter[] = [], locations: Chain[] = []
  const { result: { chains } } = await connection.command({ command: 'listPluginChains', args: {} })
  const positions = { channel: 0, aux: 0, fx: 0 }
  const labels = { channel: t.microphone, aux: t.auxGroup, fx: t.fxGroup }
  for (const { plugins, kind, id: chainId, name } of chains as PluginChain[]) {
    const chain = { kind, id: chainId, name }
    const slots: Chain['slots'] = []
    locations.push({ ...chain, slots })
    const location = kind === 'master' ? t.master : `${labels[kind]} ${++positions[kind]} · ${name}`
    for (const plugin of plugins) {
      const slot = { id: plugin.slotId, name: plugin.name }
      const { params } = await listParams(connection, { kind, id: chainId }, { id: slot.id })
      slots.push({ ...slot, params })
      for (const param of params) {
        const target = { chain, slot, param: { id: param.id, name: param.name } }
        const key = 'param_' + hash(JSON.stringify(target))
        const id = JSON.stringify(idsOnly(target))
        const origin = JSON.stringify({ ...target, sessionId })
        parameters.push({ id, origin, key, label: `${location} · ${plugin.index} ${slot.name} · ${param.name}`, param })
      }
    }
  }
  return { parameters, locations }
}

type Origin = PluginTarget & { sessionId?: string }

type Selection = {
  id: string
  origin: Origin
  nameFallback: boolean
}

function parseTarget(value: unknown): Origin | undefined {
  if (typeof value !== 'string' || !value) return
  let target
  try { target = JSON.parse(value) } catch { return }
  if (isChainRef(target?.chain) && isSlotRef(target?.slot) && isPluginRef(target?.param)) return target
}

// Existing Copy buttons stored the session and names in the dropdown value itself.
export function upgradeParameter({ options }: { options: CompanionMigrationOptionValues }) {
  const old = options.parameter
  if (!old || old.isExpression) return false
  const target = parseTarget(old.value)
  if (!target?.sessionId) return false
  options.parameterOrigin = old
  options.parameter = { isExpression: false, value: JSON.stringify(idsOnly(target)) }
  return true
}

function selection(options: Options): Selection {
  const target = parseTarget(options.parameter)
  if (!target) throw new ConnectionError('INVALID_SETTINGS')
  const nameFallback = options.nameFallback !== false
  const key = paramQueueKey(target)
  const saved = parseTarget(options.parameterOrigin)
  const origin = saved && paramQueueKey(saved) === key ? saved : target
  return { id: key + (nameFallback ? '' : '/strict'), origin, nameFallback }
}

function idsOnly({ chain, slot, param }: PluginTarget): PluginTarget {
  return { chain: { kind: chain.kind, id: chain.id }, slot: { id: slot.id }, param: { id: param.id } }
}

function find<T extends { id?: string; name?: string }>(items: T[], ref: { id?: string; name?: string }) {
  const exact = items.find(item => item.id === ref.id)
  if (exact || !ref.name) return exact
  const named = items.filter(item => item.name === ref.name)
  return named.length === 1 ? named[0] : undefined
}

function resolve(locations: Chain[], origin: PluginTarget) {
  const chain = find(locations.filter(c => c.kind === origin.chain.kind), origin.chain)
  const slot = chain && find(chain.slots, origin.slot)
  const param = slot && find(slot.params, origin.param)
  if (chain && slot && param) return idsOnly({ chain, slot, param })
}

type Subscription = Selection & {
  key: string
  variable: string
  owners: Set<string>
}

// A watch belongs to a target. Buttons, feedbacks and both directions of a dial share it.
export class Parameters {
  private readonly watch: PluginParamWatch
  private readonly byOwner = new Map<string, Subscription>()
  private readonly bindings = new Map<string, PluginTarget>()
  private sessionId?: string
  private locations?: Chain[]
  readonly active = new Map<string, Subscription>()
  private sequence = 0

  constructor(private readonly connection: LiveMixConnection, private readonly changed: () => void,
    private readonly manualOrigin: (id: string) => string | undefined) {
    this.watch = new PluginParamWatch(connection)
  }

  refresh({ sessionId, state }: Snapshot) {
    if (sessionId !== this.sessionId) {
      this.sessionId = sessionId
      this.locations = undefined
      this.bindings.clear()
      for (const sub of this.active.values()) this.watch.remove(sub.key)
    }
    // Match against the last name seen for the original UUID in the next session.
    for (const sub of this.active.values()) {
      const { chain } = sub.origin
      if (chain.name === undefined || chain.kind === 'master') continue
      const items = chain.kind === 'fx' ? state.fx : chain.kind === 'aux' ? state.auxes : state.channels
      const origin = items.find(c => c.id === chain.id)
      if (origin) chain.name = origin.name
    }
  }

  setCatalog(locations: Chain[]) {
    this.locations = locations
    for (const sub of this.active.values()) this.configure(sub)
    this.changed()
  }

  // A failed name match is final for this session too. Refreshes and new owners must
  // never pick up a different slot when one of two equally named plugins disappears.
  private bound({ id, origin, nameFallback }: Selection) {
    if (!this.locations) return
    const bound = this.bindings.get(id)
    const byName = nameFallback && origin.sessionId && origin.sessionId !== this.sessionId
    const target = resolve(this.locations, bound ?? (byName ? origin : idsOnly(origin)))
    if (!bound) this.bindings.set(id, target ?? idsOnly(origin))
    return target
  }

  private rememberOrigin(selected: Selection) {
    if (selected.origin.sessionId) return
    const saved = parseTarget(this.manualOrigin(JSON.stringify(idsOnly(selected.origin))))
    if (saved && paramQueueKey(saved) === paramQueueKey(selected.origin)) selected.origin = saved
  }

  private configure(sub: Subscription) {
    this.rememberOrigin(sub)
    this.watch.configure(sub.key, this.bound(sub), this.changed)
  }

  subscribe(owner: string, options: Options) {
    let selected: Selection
    try {
      selected = selection(options)
    } catch {
      this.remove(owner)
      return
    }
    const { id, origin } = selected
    let sub = this.active.get(id)
    if (sub && this.byOwner.get(owner) === sub) return
    this.remove(owner)
    // Remember a manual selection even when it shares another button's watch.
    this.rememberOrigin(selected)
    if (!sub) {
      sub = { ...selected, key: `p${++this.sequence}`, variable: variableId(origin), owners: new Set() }
      this.active.set(id, sub)
      if (this.connection.store.snapshot) this.refresh(this.connection.store.snapshot)
      this.configure(sub)
    }
    sub.owners.add(owner)
    this.byOwner.set(owner, sub)
  }

  remove(owner: string) {
    const sub = this.byOwner.get(owner)
    if (!sub) return
    this.byOwner.delete(owner)
    sub.owners.delete(owner)
    if (!sub.owners.size) {
      this.active.delete(sub.id)
      this.watch.remove(sub.key)
      this.changed()
    }
  }

  value(sub: Subscription) {
    const value = this.watch.value(sub.key)
    return value?.found ? value : undefined
  }

  current(options: Options) {
    const sub = this.active.get(selection(options).id)
    return sub && this.value(sub)
  }

  target(options: Options) {
    const selected = selection(options)
    const sub = this.active.get(selected.id)
    if (!sub) this.rememberOrigin(selected)
    const target = this.bound(sub ?? selected)
    if (!target || (sub && this.watch.value(sub.key)?.found === false)) throw new ConnectionError('missing')
    return target
  }

  async read(options: Options) {
    const sub = this.active.get(selection(options).id)
    if (sub) return this.watch.read(sub.key)
    return (await paramDetail(this.connection, this.target(options))).param
  }
}

export function matches(p: Pick<PluginParam, 'steps' | 'value'>, target: number) {
  const step = (v: number) => Math.round(v * (p.steps - 1))
  return p.steps ? step(p.value) === step(target) : Math.abs(p.value - target) < 0.005
}
