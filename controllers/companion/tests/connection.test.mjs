import { test } from 'node:test'
import assert from 'node:assert/strict'
import { join } from 'node:path'
import { execFile } from 'node:child_process'
import { promisify } from 'node:util'
import { setup } from './host.mjs'
import { edits, until } from './fake.mjs'
import { discoveryPaths, selectFile } from '../dist/src/discovery.js'
import { variableId } from '../dist/src/parameters.js'
import { strings } from '../dist/generated/ui/strings.js'

const id = char => char.repeat(32)

test('Node filesystem denial reports InsufficientPermissions without exposing the file', async t => {
  const h = await setup(t, { capabilities: {} })
  const { stdout } = await promisify(execFile)(process.execPath, [
    '--permission', '--allow-fs-read=' + process.cwd(), '--input-type=module', '-e',
    `import LiveMix from './dist/src/main.js'
     const ignore = () => {}
     const instance = new LiveMix({
       id: 'denied', _isInstanceContext: true, setActionDefinitions: ignore, setFeedbackDefinitions: ignore,
       setVariableValues: ignore, setVariableDefinitions: ignore, checkAllFeedbacks: ignore,
       setPresetDefinitions: ignore, updateStatus: (status, message) => console.log(status, message)
     })
     await instance.init({ discovery: process.argv[1] })
     await instance.destroy()`,
    h.server.discoveryPath,
  ], { windowsHide: true, timeout: 5000 })
  assert.match(stdout, /insufficient_permissions 파일 권한 없음/)
  assert.ok(!stdout.includes(h.server.token) && !stdout.includes('schemaVersion'))
})

test('explicit discovery is exclusive, automatic search tries APPDATA then USERPROFILE', async t => {
  const h = await setup(t, { capabilities: {} })
  const file = h.server.discoveryPath, profile = join(h.server.appdata, 'profile')
  const env = { APPDATA: h.server.appdata, USERPROFILE: profile }
  const auto = join(profile, 'AppData', 'Roaming', 'LiveMix', 'control', 'discovery.json')
  const wrong = join(h.server.appdata, 'missing.json')
  assert.deepEqual(discoveryPaths(' ', env), [file, auto])
  assert.deepEqual(discoveryPaths('', { USERPROFILE: profile }), [auto])
  assert.deepEqual(discoveryPaths(wrong, env), [wrong])
  assert.equal((await selectFile([wrong, file])).path, file)
  await h.instance.configUpdated({ discovery: wrong })
  assert.equal(h.status[0], 'disconnected')
  assert.equal(h.values.connected, false)
  await h.instance.configUpdated({ discovery: file })
  await until('explicit reconfiguration', () => h.values.connected)
  assert.equal(h.server.connections, 2)
})

test('stale discovery and rejected credentials never publish a connected session', async t => {
  const h = await setup(t, {
    capabilities: {}, offline: true,
    prepare: server => server.publishDiscovery({ updatedAt: new Date(Date.now() - 60000).toISOString() }),
  })
  const { server } = h
  await until('checking expired file', () => h.status[0] === 'connecting')
  assert.equal(server.connections, 0)
  server.behavior.rejectAuth = true
  await server.publishDiscovery()
  await until('authentication rejected', () => server.sent.some(m => m.code === 'AUTH_FAILED'))
  assert.equal(h.values.connected, false)
  assert.ok(!h.statuses.some(([status]) => status === 'ok'))
  assert.ok(!JSON.stringify([h.values, h.statuses]).includes(server.token))
  server.behavior.rejectAuth = false
  await server.publishDiscovery()
  await until('valid discovery', () => h.values.connected)
})

test('status for disabled control, no edits offline, new port, refreshed variables and watch', async t => {
  const h = await setup(t)
  const mic = h.button('mic', h.preset('mic'))
  const param = h.button('param', h.preset('plugin-param-dial'))
  const key = variableId(JSON.parse(param.options.parameter))
  await until('watch', () => h.values[key + '_pct'] === 20)
  await h.server.setStatus('disabled')
  await until('disabled', () => h.status[1] === strings.ko.disabled)
  assert.equal(h.values.connected, false)
  assert.equal(h.values.mic_1_on, undefined)
  assert.equal(h.values[key + '_text'], undefined)
  assert.match(mic.style.text, /OFF/)
  await mic.run()
  await param.run('rotate_left')
  assert.equal(edits(h.server).length, 0)
  h.server.discoveryState = 'ready'
  await h.server.publishDiscovery()
  await until('reconnect', () => h.values.connected && h.values[key + '_pct'] === 20)
  const connections = h.server.connections
  await h.server.changePort()
  await until('port change', () => h.server.connections > connections && h.values[key + '_pct'] === 20)
  await mic.run()
  assert.equal(h.values.mic_1_on, false)
  assert.equal(edits(h.server).length, 1)
  assert.equal(h.server.clients.size, 1)
})

test('session replacement rebinds all three channel types, disabled fallback and ambiguous names stay unbound', async t => {
  const h = await setup(t)
  const mic = h.button('mic', h.preset('mic'))
  const fx = h.button('fx', h.preset('fx'))
  const aux = h.button('aux', h.preset('aux'))
  const send = h.button('send', h.preset('fx-send'))
  h.server.mutate(s => {
    s.sessionId = id('c')
    s.state.session.name = 'B'
    s.state.channels[0].id = id('1')
    s.state.fx[0].id = id('2')
    s.state.channels[0].sends[0].fxId = id('2')
    s.state.auxes[0].id = id('3')
    s.state.channels.reverse()
  }, true)
  await until('new session', () => h.values.session_name === 'B')
  await h.edit(mic, 'toggleChannel', { channelId: id('1') })
  assert.equal(h.values.mic_2_on, false)
  await h.edit(fx, 'toggleFx', { fxId: id('2') })
  await h.edit(aux, 'toggleAux', { auxId: id('3') })
  await h.edit(send, 'setSend', { channelId: id('1'), fxId: id('2'), amount: 0.01 }, 'rotate_right')
  await mic.run('down', { nameFallback: false })
  assert.equal(edits(h.server).length, 4)
  h.server.mutate(s => {
    s.sessionId = id('d')
    s.state.session.name = 'C'
    s.state.channels[0].name = s.state.channels[1].name
  }, true)
  await until('ambiguous session', () => h.values.session_name === 'C')
  await mic.run()
  assert.equal(h.status[1], strings.ko.duplicate)
  assert.equal(edits(h.server).length, 4)
})

test('rename follows UUID, deletion cannot silently retarget within the same session', async t => {
  const h = await setup(t, { capabilities: {} })
  const mic = h.button('mic', h.preset('mic'))
  h.server.mutate(s => { s.state.channels[0].name = 'Lead' })
  await until('rename', () => mic.style.text.includes('Lead'))
  assert.equal(h.preset('mic').name, 'Lead')
  h.server.mutate(s => { s.state.channels[0].id = id('3') }, true)
  await until('missing channel', () => mic.style.text === '?')
  await mic.run()
  assert.equal(edits(h.server).length, 0)
  h.server.mutate(s => { s.sessionId = id('d') }, true)
  await until('same name in new session', () => mic.style.text.includes('Lead'))
  await h.edit(mic, 'toggleChannel', { channelId: id('3') })
})

test('old LiveMix without newer capabilities gets no unsupported commands or parameter queries', async t => {
  const h = await setup(t, { capabilities: { legacyFx: true, pluginGroupsEverywhere: false } })
  for (const kind of ['fx', 'aux', 'plugin-group-master', 'plugin-group-all', 'plugin-window', 'mic-mute-all',
    'fx-mute-all', 'plugin-param', 'plugin-param-dial', 'plugin-default']) {
    await h.commands[kind].callback({ id: kind, options: {} })
    assert.equal(h.status[1], strings.ko.unsupported)
    assert.ok(!Object.values(h.presets).some(p => p.feedbacks[0].feedbackId === kind))
  }
  assert.equal(h.server.received.filter(m => m.type === 'command').length, 0)
  const mic = h.button('mic', h.preset('mic'))
  await mic.run()
  assert.equal(h.status[0], 'ok')
  assert.equal(edits(h.server).length, 1)
})

test('missing base capabilities gate legacy actions too', async t => {
  const h = await setup(t, { capabilities: {}, prepare: server => { server.helloFixture.capabilities = [] } })
  for (const kind of ['mic', 'all-mics', 'mic-mute-group', 'fx-mute-group', 'plugin-group', 'fx-send', 'fx-send-step', 'fx-pre-post']) {
    await h.commands[kind].callback({ id: kind, options: {} })
    assert.equal(h.status[1], strings.ko.unsupported)
  }
  assert.equal(edits(h.server).length, 0)
})
