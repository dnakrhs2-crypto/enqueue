import assert from 'node:assert/strict'
import LiveMix from '../dist/src/main.js'
import { FakeLiveMix, full, until, edits } from './fake.mjs'

class Host {
  _isInstanceContext = true
  id = 'lm'
  label = 'LM'
  values = {}
  controls = new Map()
  active = new Map()
  statuses = []
  instance = new LiveMix(this)

  setActionDefinitions(commands) { this.commands = commands }
  setFeedbackDefinitions(feedbacks) { this.feedbacks = feedbacks }
  setPresetDefinitions(sections, presets) { this.sections = sections; this.presets = presets }
  setVariableDefinitions(defs) { this.defs = defs }
  setVariableValues(values) { Object.assign(this.values, values) }
  saveConfig(config) { this.config = config }
  updateStatus(status, message) { this.statuses.push([status, message]) }
  get status() { return this.statuses.at(-1) }

  checkAllFeedbacks() {
    for (const control of this.controls.values()) control.draw()
  }
  checkFeedbacks(kinds) {
    for (const c of this.controls.values()) if (kinds.includes(c.kind)) c.draw()
  }
  subscribeActions() {
    for (const event of this.active.values()) this.commands[event.actionId].subscribe?.(event)
  }

  preset(kind, test = () => true) {
    const item = Object.values(this.presets).find(p => p.feedbacks[0].feedbackId === kind && test(p.feedbacks[0].options))
    assert.ok(item, `Missing preset ${kind}`)
    return item
  }

  button(key, preset) {
    const { feedbackId: kind, options } = preset.feedbacks[0]
    const feedback = { id: key, controlId: key, feedbackId: kind, options, image: { width: 72, height: 72 } }
    const actions = {}
    for (const [event, entries] of Object.entries(preset.steps[0])) {
      for (const entry of entries) {
        const a = { ...entry, id: key + event, controlId: key }
        this.commands[a.actionId].subscribe?.(a)
        this.active.set(a.id, a)
        actions[event] = a
      }
    }
    const button = {
      kind, options,
      draw: () => { button.style = this.feedbacks[kind].callback(feedback) },
      run: (event = 'down', overrides) => {
        const a = actions[event]
        return this.commands[a.actionId].callback({ ...a, options: { ...a.options, ...overrides } })
      },
      remove: () => {
        this.controls.delete(key)
        this.feedbacks[kind].unsubscribe?.(feedback)
        for (const a of Object.values(actions)) {
          this.commands[a.actionId].unsubscribe?.(a)
          this.active.delete(a.id)
        }
      },
    }
    this.controls.set(key, button)
    button.draw()
    return button
  }

  async edit(button, name, args, event, overrides) {
    const count = edits(this.server).length
    await button.run(event, overrides)
    assert.deepEqual(edits(this.server).slice(count).map(m => [m.command, m.args]), [[name, args]])
  }
}

export async function setup(t, options = {}) {
  const server = new FakeLiveMix(options.capabilities ?? full)
  const host = new Host()
  host.server = server
  t.after(async () => {
    await host.instance.destroy()
    await server.close()
  })
  await server.start()
  const mic = server.snapshot.state.channels[0]
  mic.muteGroup = true
  mic.pluginGroups = [{ index: 1, off: false }, { index: 5, off: true }]
  server.snapshot.state.fx[0].muteGroup = true
  server.snapshot.state.channels.push({
    ...mic, id: '44444444444444448444444444444444', name: '보컬', on: false, muteGroup: false,
    pluginGroups: [{ index: 1, off: true }], sends: [],
  })
  await options.prepare?.(server)
  host.config = { discovery: server.discoveryPath, ...options.config }
  await host.instance.init(host.config)
  if (!options.offline) {
    await until('ready', () => host.status[0] === 'ok')
    if (server.pluginParams) await until('parameter presets', () => host.presets && host.sections.some(s => s.id === 'params'))
  }
  return host
}
