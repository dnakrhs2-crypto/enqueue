import { test } from 'node:test'
import assert from 'node:assert/strict'
import { setup } from './host.mjs'
import { client, edits, until } from './fake.mjs'
import { strings } from '../dist/generated/ui/strings.js'
import { palette } from '../dist/generated/ui/artwork.js'
import { named } from '../dist/src/options.js'

const rgb = color => parseInt(color.slice(1), 16)

test('hello, Korean and English definitions, presets built from the session, no discovery data exposed', async t => {
  const h = await setup(t)
  const server = h.server
  assert.deepEqual(server.received[0].client, client)
  assert.equal(h.instance.getConfigFields()[0].default, 'ko')
  assert.equal(h.commands.mic.name, strings.ko.action)
  assert.equal(h.feedbacks.fx.name, strings.ko.fxAction)
  assert.equal(h.preset('mic-mute-all').name, strings.ko.micMuteAll)
  assert.equal(Object.keys(h.commands).length, 19)
  assert.equal(Object.keys(h.feedbacks).length, 20)
  assert.equal(Object.keys(h.commands).every(kind => !!h.preset(kind)), true)
  assert.equal(h.commands['plugin-param'].options[0].choices.length, 110)
  assert.ok(h.commands['plugin-param'].options[0].choices.at(-1).label.includes('Master Gain'))
  assert.equal(h.preset('mic').feedbacks[0].options.mic, named(server.snapshot.state.channels[0]))
  const all = h.sections.flatMap(section => section.definitions)
  assert.deepEqual(all.sort(), Object.keys(h.presets).sort())
  const exposed = JSON.stringify([h.config, h.statuses, h.defs, h.values, h.commands, h.feedbacks, h.presets])
  assert.ok(!exposed.includes(server.token) && !exposed.includes('schemaVersion'))
  await h.instance.configUpdated({ ...h.config, language: 'en' })
  await until('English parameter labels', () => h.sections.some(s => s.name === strings.en.pluginParam))
  assert.equal(h.commands.mic.name, strings.en.action)
  assert.equal(h.feedbacks.fx.name, strings.en.fxAction)
  assert.equal(h.preset('mic-mute-all').name, strings.en.micMuteAll)
  assert.equal(server.connections, 1)
})

for (const [kind, toggle, set, target, color] of [
  ['mic', 'toggleChannel', 'setChannelOn', 'channelId', palette.lampOn],
  ['fx', 'toggleFx', 'setFxOn', 'fxId', palette.accent],
  ['aux', 'toggleAux', 'setAuxOn', 'auxId', palette.auxOn],
]) {
  test(`${kind} toggle and explicit ON/OFF use original UUID and update colour`, async t => {
    const h = await setup(t), button = h.button(kind, h.preset(kind))
    const args = { [target]: JSON.parse(button.options[kind])[0] }
    assert.equal(button.style.bgcolor, rgb(color))
    await h.edit(button, toggle, args)
    assert.equal(h.values[`${kind}_1_on`], false)
    assert.equal(button.style.bgcolor, rgb(palette.lampOff))
    for (const on of [true, false]) {
      await h.edit(button, set, { ...args, on }, 'down', { mode: on ? 'on' : 'off' })
      assert.equal(h.values[`${kind}_1_on`], on)
    }
  })
}

test('all microphones toggle mixed → off → on, then explicit off and on', async t => {
  const h = await setup(t), key = h.button('all', h.preset('all-mics'))
  assert.equal(key.style.bgcolor, rgb(palette.warning))
  for (const [mode, on] of [['toggle', false], ['toggle', true], ['off', false], ['on', true]]) {
    await h.edit(key, 'setAllChannelsOn', { on }, 'down', { mode })
    assert.equal(h.values.mic_on_count, on ? 2 : 0)
    assert.match(key.style.text, on ? /2\/2/ : /0\/2/)
  }
})

for (const group of ['mic', 'fx']) {
  test(`${group} mute group, mute all priority, independent switch, empty group`, async t => {
    const h = await setup(t), channel = h.button('channel', h.preset(group))
    const members = h.button('group', h.preset(group + '-mute-group'))
    const all = h.button('all', h.preset(group + '-mute-all'))
    assert.equal(h.values[group + '_group_count'], 1)
    await h.edit(members, 'toggleMuteGroup', { group })
    assert.equal(h.values[group + '_group_muted'], true)
    assert.equal(h.values[group + '_1_mute_cause'], 'group')
    await h.edit(all, 'toggleMuteAll', { group })
    assert.equal(h.values[group + '_mute_all'], true)
    assert.equal(h.values[group + '_1_mute_cause'], 'all')
    assert.equal(h.values[group + '_1_on'], true)
    assert.equal(channel.style.bgcolor, rgb(palette.danger))
    assert.ok(channel.style.text.includes(strings.ko.mutedAll))
    await h.edit(all, 'setMuteAll', { group, muted: false }, 'down', { mode: 'unmute' })
    assert.equal(h.values[group + '_1_mute_cause'], 'group')
    await h.edit(members, 'setMuteGroup', { group, muted: false }, 'down', { mode: 'unmute' })
    h.server.mutate(({ state }) => { (group === 'mic' ? state.channels : state.fx)[0].muteGroup = false })
    await until('empty mute group', () => h.values[group + '_group_count'] === 0)
    await h.edit(members, 'setMuteGroup', { group, muted: true }, 'down', { mode: 'mute' })
    assert.equal(h.values[group + '_1_mute_cause'], '')
  })
}

test('plugin group 1–5, master and all microphones affect only existing slots', async t => {
  const h = await setup(t)
  const group = h.button('mic', h.preset('plugin-group', o => o.group === 5))
  const all = h.button('all', h.preset('plugin-group-all'))
  const master = h.button('master', h.preset('plugin-group-master'))
  assert.equal(all.style.bgcolor, rgb(palette.warning))
  await h.edit(group, 'setPluginGroupOff', { channelId: h.server.snapshot.state.channels[0].id, index: 5, off: false })
  assert.equal(h.values.mic_1_group_5_on, true)
  assert.equal(h.values.group_5_count, 1)
  await h.edit(all, 'setPluginGroupOffEverywhere', { index: 1, off: true })
  assert.equal(h.values.group_1_on_count, 0)
  assert.equal(h.values.master_group_1_on, true)
  await h.edit(master, 'setMasterPluginGroupOff', { index: 1, off: true })
  assert.equal(h.values.master_group_1_on, false)
  await h.edit(all, 'setPluginGroupOffEverywhere', { index: 1, off: false }, 'down', { mode: 'on' })
  assert.equal(h.values.group_1_on_count, 2)
  assert.equal(h.values.master_group_1_on, false)
})

test('plugin windows toggle one, open/close all, no inferred open flag', async t => {
  const h = await setup(t)
  const one = h.button('win', h.preset('plugin-window'))
  const all = h.button('all', h.preset('plugin-window', o => o.mic === 'all'))
  const channelId = h.server.snapshot.state.channels[0].id
  const original = one.style
  await h.edit(one, 'togglePluginGroupWindows', { index: 1, channelId })
  assert.equal(h.server.pluginWindows.get(channelId + '/1').open, 1)
  assert.deepEqual(one.style, original)
  for (const open of [true, false]) {
    await h.edit(all, 'setPluginGroupWindows', { index: 1, open }, 'down', { mode: open ? 'open' : 'close' })
    assert.deepEqual([...h.server.pluginWindows.values()].map(g => g.open), [Number(open), Number(open)])
  }
  h.server.behavior.sessionLoading = true
  await one.run()
  assert.equal(h.status[0], 'unknown_warning')
  assert.equal(one.style.text, '!')
  h.server.behavior.sessionLoading = false
  await one.run()
  assert.deepEqual(one.style, original)
})

test('send dial coalesces rotation, keys preserve PRE, clamp, and work for absent sends', async t => {
  const h = await setup(t), s = h.server.snapshot.state
  const mic = s.channels[1]
  const ofMic = o => o.mic === named(mic)
  const dial = h.button('dial', h.preset('fx-send', ofMic))
  const pre = h.button('pre', h.preset('fx-pre-post', ofMic))
  const step = h.button('step', h.preset('fx-send-step', o => ofMic(o) && o.mode === 'up'))
  const args = { channelId: mic.id, fxId: s.fx[0].id }
  assert.equal(h.values.send_2_1_pct, 0)
  await h.edit(pre, 'setSend', { ...args, pre: true })
  assert.equal(h.values.send_2_1_pre, true)
  await Promise.all([dial.run('rotate_right'), dial.run('rotate_right'), dial.run('rotate_left')])
  assert.equal(edits(h.server).length, 2)
  assert.equal(h.values.send_2_1_pct, 1)
  await h.edit(step, 'setSend', { ...args, amount: 0.5 }, 'down', { mode: 'set' })
  await h.edit(step, 'setSend', { ...args, amount: 0.55 })
  await h.edit(step, 'setSend', { ...args, amount: 0.5 }, 'down', { mode: 'down' })
  await h.edit(step, 'setSend', { ...args, amount: 0.99 }, 'down', { mode: 'set', value: 99 })
  await h.edit(dial, 'setSend', { ...args, amount: 1 }, 'rotate_right', { step: 5 })
  assert.equal(h.values.send_2_1_pre, true)
  assert.match(dial.style.text, /100%/)
  assert.match(pre.style.text, /PRE/)
})

test('status requests state and shows external session and audio changes', async t => {
  const h = await setup(t)
  const session = h.button('session', h.presets.status_session)
  const audio = h.button('audio', h.presets.status_audio)
  h.server.snapshot.state.session = { name: '공연', dirty: false }
  h.server.snapshot.state.audio.running = true
  h.server.snapshot.revision++
  await h.edit(session, 'requestState', {})
  await until('requested state', () => h.values.session_name === '공연')
  assert.equal(h.values.session_dirty, false)
  assert.equal(h.values.audio_running, true)
  assert.match(audio.style.text, /ON/)
  assert.equal(session.style.text, '공연')
})
