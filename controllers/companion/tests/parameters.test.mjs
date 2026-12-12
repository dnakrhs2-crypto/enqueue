import { test } from 'node:test'
import assert from 'node:assert/strict'
import { setup } from './host.mjs'
import { edits, until } from './fake.mjs'
import { palette } from '../dist/generated/ui/artwork.js'
import { UpgradeScripts } from '../dist/src/main.js'
import { variableId } from '../dist/src/parameters.js'

const param = name => o => JSON.parse(o.parameter).param.id === name
const choice = (id, mode) => o => param(id)(o) && o.mode === mode
const watchList = h => h.server.received.filter(m => m.command === 'watchPluginParams').at(-1)?.args.params
const rgb = color => parseInt(color.slice(1), 16)
const variableKeys = h => Object.keys(h.defs).filter(k => k.startsWith('param_'))
function ids(button) {
  const { chain, slot, param } = JSON.parse(button.options.parameter)
  return { chain: { kind: chain.kind, ...(chain.id && { id: chain.id }) }, slot: { id: slot.id }, param: { id: param.id } }
}

test('reopening a file keeps the saved selection in all seven parameter dropdowns', async t => {
  const h = await setup(t)
  const saved = structuredClone(h.preset('plugin-param', choice('retune', 'up')))
  const button = h.button('copy', saved)
  const value = saved.steps[0].down[0].options.parameter
  const fields = () => [...Object.values(h.commands), ...Object.values(h.feedbacks)]
    .flatMap(d => d.options.filter(f => f.id === 'parameter'))
  const selectedLabels = () => fields().map(f => f.choices.find(c => c.id === value)?.label)
  const labels = selectedLabels()
  assert.equal(labels.length, 7)
  for (const label of labels) assert.match(label, /Retune Speed$/)
  const key = 'param_5a448926ab03b4d5'
  const presetIds = ['', '_up', '_down', '_set_44896b09365746b5', '_default'].map(suffix => key + suffix)
  const pct = 'param_faa79338060591f9_pct'
  await until('original watch', () => h.values[pct] === 20)
  const session = 'cccccccccccc4ccc8ccccccccccccccc'
  h.server.mutate(s => { s.sessionId = session }, true)
  await until('reopened watch', () => h.server.received.some(m =>
    m.command === 'watchPluginParams' && m.sessionId === session && m.args.params.length))
  assert.deepEqual(selectedLabels(), labels)
  for (const id of presetIds) assert.equal(h.presets[id].feedbacks[0].options.parameter, value)
  h.server.mutate(s => { s.state.channels[0].name = 'Lead' })
  await until('renamed channel in list', () => fields()[0].choices.some(c => c.label.includes('Lead')))
  for (const label of selectedLabels()) assert.match(label, /Lead.*Retune Speed$/)
  await h.edit(button, 'stepPluginParam', { ...ids(button), count: 1, size: 0.01 })
  assert.equal(h.values[pct], 21)
})

test('a saved Copy can reconnect by name when Companion starts in a different session', async t => {
  const h = await setup(t)
  const saved = structuredClone(h.preset('plugin-param', choice('retune', 'up')))
  const original = h.button('copy', saved)
  const pct = variableId(ids(original)) + '_pct'
  await until('saved parameter', () => h.values[pct] === 20)
  await h.instance.destroy()
  const next = await setup(t, { prepare(server) {
    server.snapshot.sessionId = 'cccccccccccc4ccc8ccccccccccccccc'
    const mic = server.snapshot.state.channels[0], slots = server.pluginSlots.get(mic.id)
    server.pluginSlots.delete(mic.id)
    mic.id = 'd'.repeat(32)
    slots[0].id = 'e'.repeat(32)
    slots[0].params[0].id = 'other-speed'
    slots[0].params[0].value = 0.34
    server.pluginSlots.set(mic.id, slots)
  } })
  const restored = next.button('copy', saved)
  await until('new parameter after restart', () => next.values[pct] === 34)
  await next.edit(restored, 'stepPluginParam', {
    chain: { kind: 'channel', id: 'd'.repeat(32) }, slot: { id: 'e'.repeat(32) },
    param: { id: 'other-speed' }, count: 1, size: 0.01,
  })
})

test('existing Copy actions and feedbacks keep their original session outside the dropdown', async t => {
  const h = await setup(t)
  const mic = h.server.snapshot.state.channels[0]
  const slot = h.server.pluginSlots.get(mic.id)[0]
  const oldValue = JSON.stringify({
    chain: { kind: 'channel', id: mic.id, name: mic.name }, slot: { id: slot.id, name: slot.name },
    param: { id: 'retune', name: 'Retune Speed' }, sessionId: 'a'.repeat(32),
  })
  const oldOptions = () => ({ parameter: { isExpression: false, value: oldValue } })
  const result = UpgradeScripts[0]({}, {
    actions: [{ actionId: 'plugin-param', options: oldOptions() }],
    feedbacks: [{ feedbackId: 'param-match', options: oldOptions() }],
  })
  const updated = [...result.updatedActions, ...result.updatedFeedbacks]
  assert.equal(updated.length, 2)
  const choice = h.feedbacks['param-match'].options[0].choices.find(c => c.label.endsWith('Retune Speed'))
  for (const { options } of updated) {
    assert.equal(options.parameter.value, choice.id)
    assert.equal(options.parameterOrigin.value, oldValue)
  }
})

test('manually changing a Copy dropdown reconnects the new parameter after restart', async t => {
  const h = await setup(t)
  const saved = structuredClone(h.preset('plugin-param', choice('retune', 'up')))
  const trim = h.preset('plugin-param-dial', param('trim'))
  const other = h.button('trim', trim)
  const selected = trim.feedbacks[0].options.parameter
  saved.steps[0].down[0].options.parameter = selected
  saved.feedbacks[0].options.parameter = selected
  const edited = h.button('copy', saved)
  const pct = variableId(ids(edited)) + '_pct'
  await until('selected trim', () => h.values[pct] === 30)
  other.remove()
  await h.instance.configUpdated({ discovery: h.config.discovery, language: 'en' })
  await h.instance.destroy()
  const next = await setup(t, { config: { parameterOrigins: h.config.parameterOrigins }, prepare(server) {
    server.snapshot.sessionId = 'c'.repeat(32)
    server.pluginSlots.get('master')[0].params[1].id = 'new-trim'
  } })
  const restored = next.button('copy', saved)
  await until('restored manual selection', () => next.values[pct] === 30)
  await restored.run()
  assert.equal(edits(next.server)[0].args.param.id, 'new-trim')
  assert.equal(next.values[pct], 31)
})

test('deleted second EQ never controls the remaining EQ in the same session', async t => {
  const slots = [0.75, 0.2].map((value, i) => ({
    id: String(i + 3).repeat(32), name: 'EQ', index: i + 1,
    params: [{ id: 'gain', name: 'Gain', value, steps: 0, label: '%', defaultValue: 0.5 }],
  }))
  const h = await setup(t, { prepare(server) {
    server.pluginSlots.set(server.snapshot.state.channels[0].id, slots)
  } })
  const second = o => JSON.parse(o.parameter).slot.id === slots[1].id
  const up = h.button('up', h.preset('plugin-param', o => second(o) && o.mode === 'up'))
  const set = h.button('set', h.preset('plugin-param', o => second(o) && o.mode === 'set'))
  const dial = h.button('dial', h.preset('plugin-param-dial', second))
  const reset = h.button('reset', h.preset('plugin-default', second))
  const match = value => h.feedbacks['param-match'].callback({ id: 'match', options: { ...up.options, value } })
  await until('second EQ', () => match(20))
  const keys = variableKeys(h)
  assert.equal(keys.length, 6)
  slots.pop()
  await until('deletion feedback', () => !match(20))
  const before = h.server.received.length
  await up.run()
  assert.equal(slots[0].params[0].value, 0.75)
  await set.run()
  await dial.run('rotate_right')
  await reset.run()
  assert.equal(await h.commands['plugin-param'].learn(up), undefined)
  assert.equal(h.server.received.slice(before).some(m => m.command === 'getPluginParam'), false)
  assert.equal(edits(h.server).length, 0)
  assert.equal(match(75), false)
  for (const button of [up, set, dial, reset]) assert.equal(button.style.text, '?')
  for (const key of keys) assert.equal(h.values[key], undefined)
})

test('set preset keeps a distinct target when the parameter list is rebuilt', async t => {
  const h = await setup(t)
  const preset = () => h.preset('plugin-param', choice('retune', 'set'))
  const id = p => Object.keys(h.presets).find(k => h.presets[k] === p)
  const placed = preset(), originalId = id(placed)
  assert.equal(placed.steps[0].down[0].options.value, 20)
  h.server.pluginSlots.get(h.server.snapshot.state.channels[0].id)[0].params[0].value = 0.75
  await h.instance.configUpdated({ ...h.config, language: 'en' })
  await until('rebuilt parameter presets', () => h.sections.some(s => s.id === 'params'))
  const updated = preset()
  assert.equal(updated.steps[0].down[0].options.value, 75)
  assert.notEqual(id(updated), originalId)
  assert.equal(h.presets[originalId], undefined)
  assert.equal(placed.feedbacks[0].options.value, 20)
})

test('parameter variables survive removal of an earlier button and restart in another order', async t => {
  const h = await setup(t)
  const first = h.button('first', h.preset('plugin-param-dial', param('retune')))
  await until('first value', () => first.style.text.includes('20 ms'))
  const firstKeys = variableKeys(h)
  const saved = h.preset('plugin-param-dial', param('gain'))
  const second = h.button('second', saved)
  await until('second value', () => second.style.text.includes('50'))
  const keys = variableKeys(h).filter(k => !firstKeys.includes(k))
  assert.equal(keys.length, 6)
  const read = host => Object.fromEntries(keys.map(k => [k, host.values[k]]))
  const expected = read(h)
  first.remove()
  assert.deepEqual(read(h), expected)
  await h.instance.destroy()
  const restarted = await setup(t)
  const restored = restarted.button('second', saved)
  await until('restored gain', () => restored.style.text.includes('50'))
  assert.deepEqual(read(restarted), expected)
  const extra = restarted.button('extra', restarted.preset('plugin-param-dial', param('trim')))
  await until('added trim', () => extra.style.text.includes('30'))
  assert.deepEqual(read(restarted), expected)
})

test('plugin value Learn, set with a target match, +/- and reset, edit from the mixer', async t => {
  const h = await setup(t)
  const up = h.button('up', h.preset('plugin-param', choice('retune', 'up')))
  const reset = h.button('default', h.preset('plugin-default', param('retune')))
  const target = ids(up), variable = variableId(target)
  await until('parameter initialized', () => h.values[variable + '_text'] === '20 ms')
  assert.equal(h.values[variable + '_unit'], 'ms')
  assert.equal(h.values[variable + '_default'], true)
  assert.match(up.style.text, /20 ms/)
  const learned = await h.commands['plugin-param'].learn(up)
  assert.deepEqual(h.server.received.find(m => m.command === 'getPluginParam').args, target)
  assert.deepEqual(learned, { mode: 'set', value: 20 })
  const match = h.feedbacks['param-match']
  const event = { id: 'match', options: { ...up.options, ...learned } }
  assert.ok(match.callback(event))
  await h.edit(up, 'stepPluginParam', { ...target, count: 1, size: 0.01 })
  assert.equal(h.values[variable + '_pct'], 21)
  assert.equal(match.callback(event), false)
  await h.edit(up, 'stepPluginParam', { ...target, count: -1, size: 0.05 }, 'down', { mode: 'down', step: 5 })
  assert.equal(h.values[variable + '_pct'], 16)
  await h.edit(up, 'setPluginParam', { ...target, value: 0.2 }, 'down', learned)
  assert.ok(match.callback(event))
  await h.edit(reset, 'setPluginParam', { ...target, value: 0.5 })
  assert.equal(h.values[variable + '_pct'], 50)
  assert.equal(reset.style.bgcolor, rgb(palette.accent))
  h.server.pluginSlots.get(target.chain.id)[0].params[0].value = 0.76
  await until('external value', () => h.values[variable + '_pct'] === 76 && up.style.text.includes('76 ms'))
})

test('same parameter shares one watch across buttons, dial turns coalesce, last removal unsubscribes', async t => {
  const h = await setup(t)
  const dial = h.button('dial', h.preset('plugin-param-dial'))
  const key = h.button('key', h.preset('plugin-param', choice('retune', 'up')))
  const target = ids(key), variable = variableId(target)
  await until('shared watch', () => h.values[variable + '_name'] === 'Retune Speed' && h.values[variable + '_pct'] === 20)
  assert.deepEqual(watchList(h).map(({ key, ...address }) => address), [target])
  assert.equal(variableKeys(h).length, 6)
  await Promise.all([dial.run('rotate_right'), dial.run('rotate_right'), dial.run('rotate_right')])
  assert.equal(edits(h.server).length, 1)
  assert.deepEqual(edits(h.server)[0].args, { ...target, count: 3, size: 0.01 })
  assert.match(key.style.text, /23 ms/)
  const pixels = dial.style.imageBuffer
  await h.edit(dial, 'stepPluginParam', { ...target, count: -1, size: 0.05 }, 'rotate_left', { step: 5 })
  assert.notEqual(dial.style.imageBuffer, pixels)
  dial.remove()
  h.server.pluginSlots.get(target.chain.id)[0].params[0].value = 0.7
  await until('remaining button', () => key.style.text.includes('70 ms'))
  assert.equal(watchList(h).length, 1)
  key.remove()
  await until('watch removed', () => watchList(h)?.length === 0)
  assert.equal(h.values[variable + '_pct'], undefined)
})

test('stepped values use one step, next wraps, choices use the nearest step', async t => {
  const h = await setup(t)
  const next = h.button('next', h.preset('plugin-param', choice('scale', 'next')))
  const dial = h.button('dial', h.preset('plugin-param-dial', param('scale')))
  const target = ids(next), variable = variableId(target)
  await until('discrete parameter', () => h.values[variable + '_steps'] === 3)
  await h.edit(dial, 'stepPluginParam', { ...target, count: 1 }, 'rotate_right', { step: 5 })
  assert.equal(h.values[variable + '_text'], 'Minor')
  assert.equal(h.feedbacks['param-match'].callback({ id: 'match', options: { ...next.options, value: 55 } }), true)
  for (const text of ['Chromatic', 'Major']) {
    await h.edit(next, 'stepPluginParam', { ...target, count: 1, wrap: true })
    assert.equal(h.values[variable + '_text'], text)
  }
})

test('master parameter without default never sends a reset', async t => {
  const h = await setup(t)
  const key = h.button('trim', h.preset('plugin-default', param('trim')))
  const variable = variableId(ids(key))
  await until('master parameter', () => h.values[variable + '_pct'] === 30)
  assert.equal(h.values[variable + '_default'], false)
  assert.equal(key.style.bgcolor, rgb(palette.warning))
  await key.run()
  assert.equal(h.status[0], 'unknown_warning')
  assert.equal(edits(h.server).length, 0)
})

test('parameter rebind across sessions uses chain, plugin and parameter names unless disabled', async t => {
  const h = await setup(t)
  const preset = h.preset('plugin-param', choice('retune', 'up'))
  const key = h.button('key', preset)
  const strict = structuredClone(preset)
  strict.feedbacks[0].options.nameFallback = false
  strict.steps[0].down[0].options.nameFallback = false
  const exact = h.button('exact', strict)
  const pct = variableId(ids(key)) + '_pct'
  await until('both watches', () => key.style.text.includes('20 ms') && exact.style.text.includes('20 ms'))
  h.server.mutate(s => { s.state.channels[0].name = 'Lead' })
  await until('original renamed', () => h.values.mic_1_name === 'Lead')
  h.server.mutate(s => {
    s.sessionId = 'cccccccccccc4ccc8ccccccccccccccc'
    const c = s.state.channels[0], slots = h.server.pluginSlots.get(c.id)
    h.server.pluginSlots.delete(c.id)
    c.id = 'dddddddddddd4ddd8ddddddddddddddd'
    slots[0].id = 'eeeeeeeeeeee4eee8eeeeeeeeeeeeeee'
    slots[0].params[0].id = 'new-retune'
    slots[0].params[0].value = 0.34
    h.server.pluginSlots.set(c.id, slots)
  }, true)
  await until('rebound watch', () => h.values[pct] === 34 && exact.style.text === '?')
  const target = {
    chain: { kind: 'channel', id: 'dddddddddddd4ddd8ddddddddddddddd' },
    slot: { id: 'eeeeeeeeeeee4eee8eeeeeeeeeeeeeee' }, param: { id: 'new-retune' },
  }
  await h.edit(key, 'stepPluginParam', { ...target, count: 1, size: 0.01 })
  assert.equal(h.values[pct], 35)
  await exact.run()
  assert.equal(edits(h.server).length, 1)
  assert.equal(h.status[0], 'unknown_warning')
  const slots = h.server.pluginSlots.get(target.chain.id)
  slots[0].id = 'ffffffffffffffffffffffffffffffff'
  await until('rebound slot replaced', () => key.style.text === '?' && h.values[pct] === undefined)
  await key.run()
  assert.equal(edits(h.server).length, 1)
})

test('an ambiguous plugin name in a new session stays unbound after a list refresh', async t => {
  const h = await setup(t)
  const button = h.button('up', h.preset('plugin-param', choice('retune', 'up')))
  const status = h.button('status', h.presets.status_connection)
  const slots = h.server.pluginSlots.get(ids(button).chain.id)
  await until('original parameter', () => button.style.text.includes('20 ms'))
  h.server.mutate(s => {
    s.sessionId = 'bbbbbbbbbbbb4bbb8bbbbbbbbbbbbbbb'
    slots[0].id = '3'.repeat(32)
    slots.push({ ...structuredClone(slots[0]), index: 2, id: '4'.repeat(32) })
  }, true)
  const retuneSlots = () => h.commands['plugin-param'].options[0].choices
    .map(c => JSON.parse(c.id)).filter(t => t.param.id === 'retune').map(t => t.slot.id)
  await until('two matching slots', () => retuneSlots().length === 2)
  await button.run()
  assert.equal(button.style.text, '?')
  assert.equal(edits(h.server).length, 0)
  slots.pop()
  await status.run()
  await until('one remaining slot', () => retuneSlots().length === 1)
  await button.run()
  assert.equal(button.style.text, '?')
  assert.deepEqual(edits(h.server).map(m => m.command), ['requestState'])
})

test('status refresh includes plugins loaded after the connection opened', async t => {
  const h = await setup(t)
  const status = h.button('status', h.presets.status_connection)
  const slots = h.server.pluginSlots.get('master')
  const extra = structuredClone(slots[0])
  extra.id = 'ffffffffffffffffffffffffffffffff'
  extra.index = 3
  extra.name = 'Limiter'
  slots.push(extra)
  await status.run()
  await until('refreshed plugin list', () => h.commands['plugin-param'].options[0].choices.some(c => c.label.includes('Limiter')))
  assert.ok(Object.values(h.presets).some(p => p.name.includes('Limiter')))
})
