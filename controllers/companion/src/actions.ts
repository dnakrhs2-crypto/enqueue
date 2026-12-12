import { CommandQueue } from '../generated/livemix/command-queue.js'
import { ConnectionError, type LiveMixConnection } from '../generated/livemix/connection.js'
import { paramDetail, paramQueueKey } from '../generated/livemix/plugin-params.js'
import { isFraction, sendTarget, type Projection } from '../generated/livemix/protocol.js'
import { Bindings, capabilities, type Kind, type Options } from './options.js'
import { Parameters } from './parameters.js'

export function groupMembers(state: Projection, index: number, channelId?: string) {
  return state.channels.flatMap(c => !channelId || c.id === channelId
    ? c.pluginGroups.filter(g => g.index === index) : [])
}

export function required<T>(value: T | undefined): T {
  if (value === undefined) throw new ConnectionError('missing')
  return value
}

function percent(o: Options) {
  const value = Number(o.value) / 100
  if (!isFraction(value)) throw new ConnectionError('INVALID_SETTINGS')
  return value
}

export class Actions {
  readonly bindings = new Bindings()
  readonly queue: CommandQueue
  readonly params: Parameters

  constructor(readonly connection: LiveMixConnection, changed: () => void, manualOrigin: (id: string) => string | undefined) {
    this.queue = new CommandQueue(connection)
    this.params = new Parameters(connection, changed, manualOrigin)
  }

  supports(kind: Kind) {
    const capability = capabilities[kind]
    return !capability || this.connection.capabilities.includes(capability)
  }

  snapshot(kind: Kind) {
    const s = this.connection.store.snapshot
    if (!s || !this.connection.ready) throw new ConnectionError('DISCONNECTED')
    if (!this.supports(kind)) throw new ConnectionError('unsupported')
    return s
  }

  async learn(o: Options) {
    this.snapshot('plugin-param')
    const { param } = await paramDetail(this.connection, this.params.target(o))
    return { mode: 'set', value: param.value * 100 }
  }

  async run(kind: Kind, o: Options, owner: string) {
    const s = this.snapshot(kind)
    const b = this.bindings, queue = this.queue
    const mode = o.mode ?? 'toggle', toggle = mode === 'toggle', on = mode === 'on'
    const index = Number(o.group)
    const direction = mode === 'down' ? -1 : 1
    const step = Number(o.step)
    switch (kind) {
      case 'status':
        await this.connection.command({ command: 'requestState', args: {} })
        return
      case 'mic': {
        const channelId = b.mic(o, s).id
        return queue.enqueue(`mic/${channelId}`, owner, () => toggle
          ? { command: 'toggleChannel', args: { channelId } } : { command: 'setChannelOn', args: { channelId, on } })
      }
      case 'fx': {
        const fxId = b.fx(o, s).id
        return queue.enqueue(`fx/${fxId}`, owner, () => toggle
          ? { command: 'toggleFx', args: { fxId } } : { command: 'setFxOn', args: { fxId, on } })
      }
      case 'aux': {
        const auxId = b.aux(o, s).id
        return queue.enqueue(`aux/${auxId}`, owner, () => toggle
          ? { command: 'toggleAux', args: { auxId } } : { command: 'setAuxOn', args: { auxId, on } })
      }
      case 'all-mics':
        return queue.enqueue(kind, owner, ({ state }) => {
          required(state.channels[0])
          return { command: 'setAllChannelsOn', args: { on: toggle ? !state.channels.some(c => c.on) : on } }
        }, true, 2)
      case 'mic-mute-all':
      case 'fx-mute-all':
      case 'mic-mute-group':
      case 'fx-mute-group': {
        const group = kind.startsWith('mic') ? 'mic' : 'fx'
        const all = kind.endsWith('all')
        return queue.enqueue(kind, owner, () => toggle
          ? { command: all ? 'toggleMuteAll' : 'toggleMuteGroup', args: { group } }
          : { command: all ? 'setMuteAll' : 'setMuteGroup', args: { group, muted: mode === 'mute' } })
      }
      case 'plugin-window': {
        const channelId = o.mic === 'all' ? undefined : b.mic(o, s).id
        const args = channelId ? { channelId, index } : { index }
        return queue.enqueue(`plugin-window/${channelId ?? 'all'}/${index}`, owner, ({ state }) => {
          required(groupMembers(state, index, channelId)[0])
          return toggle ? { command: 'togglePluginGroupWindows', args }
            : { command: 'setPluginGroupWindows', args: { ...args, open: mode === 'open' } }
        })
      }
      case 'plugin-group':
      case 'plugin-group-all':
      case 'plugin-group-master': {
        const channelId = kind === 'plugin-group' ? b.mic(o, s).id : undefined
        return queue.enqueue(`${kind}/${channelId ?? ''}/${index}`, owner, ({ state }) => {
          const groups = kind === 'plugin-group-master' ? state.master.pluginGroups.filter(g => g.index === index)
            : groupMembers(state, index, channelId)
          required(groups[0])
          const off = toggle ? groups.some(g => !g.off) : mode === 'off'
          if (channelId) return { command: 'setPluginGroupOff', args: { channelId, index, off } }
          return { command: kind === 'plugin-group-all' ? 'setPluginGroupOffEverywhere' : 'setMasterPluginGroupOff',
            args: { index, off } }
        }, true, 2)
      }
      case 'fx-send':
      case 'fx-send-step':
      case 'fx-pre-post': {
        const channelId = b.mic(o, s).id, fxId = b.fx(o, s).id
        const key = `send/${s.instanceId}/${s.sessionId}/${channelId}/${fxId}`
        if (kind === 'fx-send') return queue.rotate(key, owner, channelId, fxId, direction, step)
        return queue.enqueue(key, owner, current => {
          const { send } = required(sendTarget(current, channelId, fxId))
          if (kind === 'fx-pre-post') return { command: 'setSend', args: { channelId, fxId, pre: !send.pre } }
          const amount = mode === 'set' ? percent(o) : Math.min(1, Math.max(0, send.amount + direction * step / 100))
          return { command: 'setSend', args: { channelId, fxId, amount } }
        }, true, kind === 'fx-send-step' ? 1 : 0)
      }
      case 'plugin-param':
      case 'plugin-param-dial':
      case 'plugin-default': {
        const target = this.params.target(o), key = paramQueueKey(target)
        if (kind === 'plugin-param-dial') {
          const p = await this.params.read(o)
          return queue.rotateParam(key, owner, target, direction, p.steps ? undefined : step / 100)
        }
        return queue.enqueue(key, owner, async () => {
          if (kind === 'plugin-param' && mode === 'set') {
            return { command: 'setPluginParam', args: { ...target, value: percent(o) } }
          }
          const p = await this.params.read(o)
          if (kind === 'plugin-default') {
            if (p.defaultValue === undefined) throw new ConnectionError('INVALID_SETTINGS')
            return { command: 'setPluginParam', args: { ...target, value: p.defaultValue } }
          }
          if (mode === 'next' && !p.steps) throw new ConnectionError('INVALID_SETTINGS')
          const change = mode === 'next' ? { wrap: true } : p.steps ? {} : { size: step / 100 }
          return { command: 'stepPluginParam', args: { ...target, count: direction, ...change } }
        })
      }
    }
  }
}
