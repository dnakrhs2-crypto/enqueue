import assert from 'node:assert/strict'
import { spawn } from 'node:child_process'
import { once } from 'node:events'
import { mkdir, mkdtemp, readFile, rm } from 'node:fs/promises'
import { createServer } from 'node:net'
import { join, resolve } from 'node:path'
import { DatabaseSync } from 'node:sqlite'
import { PNG } from 'pngjs'
import { client, edits, FakeLiveMix, full, until } from './fake.mjs'
import { palette } from '../dist/generated/ui/artwork.js'
import { strings } from '../dist/generated/ui/strings.js'
import { variableId } from '../dist/src/parameters.js'

const resources = process.env.COMPANION_RESOURCES ?? 'C:/Users/claude/tools/companion_514/resources'
const moduleId = 'gomtwigim-livemix'
const archive = await readFile(`${moduleId}-${client.version}.tgz`)
const host = '127.0.0.1'

async function freePort() {
  const s = createServer()
  s.listen(0, host)
  await once(s, 'listening')
  const port = s.address().port
  await new Promise(resolve => s.close(resolve))
  return port
}

async function seed(config) {
  const dir = join(config, 'v5.1')
  await mkdir(dir, { recursive: true })
  const db = new DatabaseSync(join(dir, 'db.sqlite'))
  try {
    db.exec('CREATE TABLE main (id STRING UNIQUE, value STRING)')
    const insert = db.prepare('INSERT INTO main VALUES (?, ?)')
    insert.run('page_config_version', '17')
    insert.run('userconfig', JSON.stringify({
      detailed_data_collection: false, mdns_announcements_enabled: false,
      satellite_subscriptions_enabled: false, usb_hotplug: false, auto_enable_discovered_surfaces: false,
      http_api_enabled: true, http_legacy_api_enabled: false,
    }))
  } finally { db.close() }
}

// The admin UI uses tRPC over WebSocket for installation, configuration and rendered button previews.
function admin(socket) {
  let seq = 0
  const handlers = new Map()
  socket.onmessage = ({ data }) => {
    if (data === 'PING') return socket.send('PONG')
    const { id, result, error } = JSON.parse(data)
    handlers.get(id)?.(result, error)
  }
  return (path, input, onUpdate) => new Promise((resolve, reject) => {
    const id = ++seq
    const timer = setTimeout(() => reject(new Error(`Timeout: ${path}`)), 12000)
    handlers.set(id, (result, error) => {
      if (error) {
        clearTimeout(timer)
        reject(new Error(`${path}: ${error.message}`))
      } else if (result.type === 'data') {
        clearTimeout(timer)
        if (onUpdate) onUpdate(result.data)
        else handlers.delete(id)
        resolve(result.data)
      }
    })
    socket.send(JSON.stringify({ id, method: onUpdate ? 'subscription' : 'mutation', params: { path, input } }))
  })
}

function background(data) {
  const { width, height, data: pixels } = PNG.sync.read(Buffer.from(data.split(',').at(-1), 'base64'))
  const counts = new Map()
  for (let i = 0; i < width * height * 4; i += 4) {
    const color = '#' + pixels.toString('hex', i, i + 3).toUpperCase()
    counts.set(color, (counts.get(color) ?? 0) + 1)
  }
  return [...counts].sort((a, b) => b[1] - a[1])[0][0]
}

async function verify(server, port, socket, profile, restored) {
  const call = admin(socket)
  const url = `http://${host}:${port}/api`
  const mic = server.snapshot.state.channels[0], fx = server.snapshot.state.fx[0]
  const plugin = server.pluginSlots.get(mic.id)[0], param = plugin.params[0]
  const target = { chain: { kind: 'channel', id: mic.id }, slot: { id: plugin.id }, param: { id: param.id } }
  const pct = variableId(target) + '_pct'
  async function variable(name) {
    const res = await fetch(`${url}/variable/LM/${name}/value`, { signal: AbortSignal.timeout(2000) })
    return res.ok ? res.text() : ''
  }
  async function pressSet(column, expected) {
    const before = edits(server).length
    const res = await fetch(`${url}/location/1/0/${column}/press`, { method: 'POST', signal: AbortSignal.timeout(3000) })
    assert.ok(res.ok)
    await until('set parameter', () => edits(server).length > before)
    const messages = edits(server).slice(before)
    assert.deepEqual(messages.map(m => [m.command, m.args]), [['setPluginParam', { ...target, value: expected }]])
  }
  if (restored) {
    const images = new Map()
    for (const column of [1, 2, 3, 4, 5]) {
      const location = { pageNumber: 1, row: 0, column }
      await call('preview.graphics.location', { location }, result => {
        if (result.isUsed) images.set(column, background(result.image))
      })
    }
    await until('restored controls', async () => images.size === 5 && images.get(1) === palette.danger &&
      images.get(5) === palette.danger && await variable(restored.pct) === '32' &&
      await variable(restored.matchPct) === '30', 15000)
    assert.equal(server.clients.size, 1)
    assert.equal(edits(server).length, 8)
    await pressSet(6, 0.2)
    console.log('PASS Companion restart + saved connection + Linked target 20% + parameter watch')
    param.value = 0.64
    await until('Copy watching the new target', async () => await variable(restored.pct) === '64')
    await pressSet(7, 0.2)
    assert.ok(server.received.some(m => m.command === 'watchPluginParams' &&
      m.sessionId === server.snapshot.sessionId && m.args.params.some(p => p.param.id === 'new-trim')))
    console.log('PASS Copy + manual feedback reconnected by name in a different LiveMix session')
    return
  }
  const install = await call('instances.modulesManager.installModuleTar', { tarBuffer: archive.toString('base64') })
  assert.equal(install, null)
  const connectionId = await call('instances.connections.add', {
    module: { type: moduleId, product: 'LiveMix' }, versionId: client.version, label: 'LM',
  })
  await call('instances.connections.setConfig', {
    connectionId, label: 'LM', enabled: true, config: { language: 'ko', discovery: server.discoveryPath },
  })
  await until('LiveMix connected', async () => await variable('connected') === 'true', 15000)
  assert.deepEqual(server.received.find(m => m.type === 'hello').client, client)
  await until('parameter list', () => server.received.some(m => m.command === 'listPluginParams' && m.args.chain.kind === 'master'))

  const send = `send_${mic.id}_${fx.id}`
  async function parameterPresets(t) {
    const snapshot = await call('instances.definitions.presets', undefined, () => {})
    const section = snapshot.definitions[connectionId]?.sections.params
    if (section?.name !== t.pluginParam) return
    const entries = Object.values(section.definitions.default.presets)
    const find = label => entries.find(p => p.label.endsWith(`${param.name} · ${label}`))?.id
    return { up: find(t.increase), set: find(t.setValue), ids: entries.map(p => p.id) }
  }
  const initialPresets = await until('Korean parameter presets', () => parameterPresets(strings.ko))
  assert.ok(initialPresets.up && initialPresets.set)
  const images = new Map()
  const dial = initialPresets.up.slice(0, -'_up'.length)
  const ids = [`mic_${mic.id}`, send, initialPresets.up, send + '_pre', 'mic-mute-all',
    initialPresets.set, initialPresets.set, dial, dial + '_default']
  const copies = []
  for (const [i, presetId] of ids.entries()) {
    const column = i + 1, location = { pageNumber: 1, row: 0, column }
    const controlId = await until(`preset ${presetId}`, () => call('controls.importPreset',
      { connectionId, presetId, location, variableValues: null, mode: column <= 2 || column === 6 ? 'reference' : 'copy' }))
    if ([3, 8, 9].includes(column)) copies.push(controlId)
    if (column === 6) {
      const { config } = await call('controls.watchControl', { controlId }, () => {})
      assert.equal(config.presetRef.presetId, initialPresets.set)
    }
    await call('preview.graphics.location', { location }, result => {
      if (result.isUsed) images.set(column, result.image)
    })
  }
  const matchId = await call('controls.entities.add', {
    controlId: copies[0], entityLocation: 'feedbacks', ownerId: null,
    connectionId, entityType: 'feedback', entityDefinition: 'param-match',
  })
  assert.ok(matchId)
  const feedbacks = await call('instances.definitions.feedbacks', undefined, () => {})
  const match = feedbacks.definitions[connectionId]['param-match']
  const trim = match.options.find(o => o.id === 'parameter').choices.find(c => c.label.endsWith(' · Trim'))
  assert.ok(await call('controls.entities.setOption', {
    controlId: copies[0], entityLocation: 'feedbacks', entityId: matchId, key: 'parameter',
    value: { isExpression: false, value: trim.id },
  }))
  const matchPct = variableId(JSON.parse(trim.id)) + '_pct'
  await until('manual parameter watch', async () => await variable(matchPct) === '30')

  // Read the stored Copy options and the same definitions used by the button editor.
  async function selectedParameters() {
    const definitions = {}
    for (const type of ['action', 'feedback']) {
      const snapshot = await call(`instances.definitions.${type}s`, undefined, () => {})
      definitions[type] = snapshot.definitions[connectionId]
    }
    const selected = {}
    for (const controlId of copies) {
      const { config } = await call('controls.watchControl', { controlId }, () => {})
      const actions = Object.values(config.steps).flatMap(step => Object.values(step.action_sets).flat())
      for (const entity of [...actions, ...config.feedbacks]) {
        const { type, definitionId, options } = entity
        const field = definitions[type][definitionId].options.find(o => o.id === 'parameter')
        const value = options.parameter.value
        const label = field.choices.find(c => c.id === value)?.label
        selected[type + '/' + definitionId] = { value, label }
      }
    }
    return selected
  }
  const beforeReopen = await selectedParameters()
  assert.equal(Object.keys(beforeReopen).length, 7)
  for (const [key, { label }] of Object.entries(beforeReopen)) {
    assert.ok(label.endsWith(key === 'feedback/param-match' ? 'Trim' : param.name))
  }
  const reopened = 'cccccccccccc4ccc8ccccccccccccccc'
  server.mutate(s => { s.sessionId = reopened }, true)
  await until('parameter watch after LiveMix reopen', () => server.received.some(m =>
    m.command === 'watchPluginParams' && m.sessionId === reopened && m.args.params.length))
  assert.deepEqual(await selectedParameters(), beforeReopen)
  console.log('PASS LiveMix reopen + 7 saved parameter dropdowns matched in Companion')

  const { lampOn, lampOff, danger, card2 } = palette
  const checks = [
    [1, 'press', 'toggleChannel', { channelId: mic.id }, 'mic_1_on', true, false, lampOn, lampOff],
    [2, 'rotate-right', 'setSend', { channelId: mic.id, fxId: fx.id, amount: 0.01 }, 'send_1_1_pct', 0, 1, lampOff, lampOn],
    [2, 'rotate-left', 'setSend', { channelId: mic.id, fxId: fx.id, amount: 0 }, 'send_1_1_pct', 1, 0, lampOn, lampOff],
    [3, 'press', 'stepPluginParam', { ...target, count: 1, size: 0.01 }, pct, 20, 21, card2, card2],
    [4, 'press', 'setSend', { channelId: mic.id, fxId: fx.id, pre: true }, 'send_1_1_pre', false, true, lampOff, lampOn],
    [5, 'press', 'toggleMuteAll', { group: 'mic' }, 'mic_mute_all', false, true, lampOn, danger],
  ]
  const hasColor = (column, color) => images.has(column) && background(images.get(column)) === color
  for (const [column, op, cmd, args, name, from, to, before, after] of checks) {
    await until(`initial ${name}=${from}`, async () => await variable(name) === String(from))
    await until(`button ${column} ${before}`, () => hasColor(column, before))
    const old = images.get(column)
    const count = edits(server).length
    const res = await fetch(`${url}/location/1/0/${column}/${op}`, { method: 'POST', signal: AbortSignal.timeout(3000) })
    assert.ok(res.ok)
    await until(`${name}=${to} and rendered feedback`, async () =>
      await variable(name) === String(to) && images.get(column) !== old && hasColor(column, after))
    assert.deepEqual(edits(server).slice(count).map(m => [m.command, m.args]), [[cmd, args]])
    console.log(`PASS HTTP ${column}/${op} ${cmd} x1 ${name}=${to} PNG changed`)
  }
  await until('mic mute feedback', () => hasColor(1, danger))
  assert.equal(edits(server).length, checks.length)
  assert.equal(server.clients.size, 1)

  // An external edit has no Companion press animation. Require a fresh render from LiveMix.
  const oldParam = images.get(3)
  param.value = 0.75
  await until('external plugin feedback', async () =>
    await variable(pct) === '75' && images.get(3) !== oldParam && hasColor(3, card2))

  await call('instances.connections.setConfig', {
    connectionId, label: 'LM', enabled: true, config: { language: 'en', discovery: server.discoveryPath },
  })
  const updated = await until('English parameter presets', () => parameterPresets(strings.en))
  assert.ok(updated.set)
  assert.ok(!updated.ids.includes(initialPresets.set))
  assert.equal(updated.up, initialPresets.up)
  for (const column of [7, 6]) {
    param.value = column === 7 ? 0.75 : 0.62
    await until('external change before set', async () => await variable(pct) === String(param.value * 100))
    await pressSet(column, 0.2)
    await until('20% target feedback', async () => await variable(pct) === '20' && hasColor(column, palette.accent))
    console.log(`PASS ${column === 6 ? 'Linked' : 'Copy'} recalled 20% after preset refresh at 75%`)
  }

  // 5.1.4 preserves USERPROFILE in the module runtime but drops APPDATA.
  server.directory = join(profile, 'AppData', 'Roaming', 'LiveMix', 'control')
  await mkdir(server.directory, { recursive: true })
  server.discoveryPath = join(server.directory, 'discovery.json')
  await server.publishDiscovery()
  const initial = server.connections
  await call('instances.connections.setConfig', {
    connectionId, label: 'LM', enabled: true, config: { language: 'en', discovery: '' },
  })
  await until('automatic discovery', () => server.connections > initial && server.clients.size === 1)
  const connected = server.connections
  await server.changePort()
  await until('port change', () => server.connections > connected)
  param.value = 0.32
  await until('new connection and parameter watch', async () => await variable(pct) === '32')
  assert.equal(edits(server).length, checks.length + 2)
  assert.equal(server.clients.size, 1)
  console.log('PASS external edit + USERPROFILE discovery + port change + watch restored')
  return { pct, matchPct }
}

async function stop(child) {
  if (!child?.pid || child.exitCode !== null) return
  const exited = once(child, 'exit')
  const timeout = setTimeout(() => child.kill(), 8000)
  try {
    // Companion's launcher channel asks this PID to shut down its own instances first.
    if (child.connected) child.send({ messageType: 'exit' })
    const [code] = await exited
    assert.equal(code, 0, 'Companion shutdown')
  } finally { clearTimeout(timeout) }
}

async function session(config, server, restored) {
  let child, socket, log = ''
  try {
    const port = await freePort()
    const profile = join(config, 'profile')
    const args = ['--import', new URL('loopback.mjs', import.meta.url).href,
      'main.js', '--admin-address', host, '--admin-port', String(port), '--config-dir', config, '--log-level', 'info']
    child = spawn(join(resources, 'node-runtimes/node26/node.exe'), args, {
      cwd: resources, windowsHide: true, stdio: ['ignore', 'pipe', 'pipe', 'ipc'],
      env: { ...process.env, COMPANION_IPC_PARENT: '1', HOME: profile, USERPROFILE: profile, APPDATA: join(profile, 'AppData/Roaming'),
        LOCALAPPDATA: join(profile, 'AppData/Local') },
    })
    for (const stream of [child.stdout, child.stderr]) stream.on('data', chunk => { log += chunk.toString() })
    await until('Companion admin', async () => {
      if (child.exitCode !== null) throw new Error(`Companion exited ${child.exitCode}`)
      return fetch(`http://${host}:${port}/`, { signal: AbortSignal.timeout(2000) }).then(r => r.ok, () => false)
    }, 20000)
    socket = new WebSocket(`ws://${host}:${port}/trpc`)
    await once(socket, 'open', { signal: AbortSignal.timeout(5000) })
    const saved = await verify(server, port, socket, profile, restored)
    assert.ok(!/Starting usage statistics cycle|Advertising Companion satellite ports/.test(log))
    assert.ok(!log.includes(server.token))
    return saved
  } catch (error) {
    console.error(log.split('\n').filter(line => !line.includes(server.token) && !/token|tarBuffer|schemaVersion/i.test(line))
      .slice(-34).map(line => line.slice(0, 240)).join('\n'))
    throw error
  } finally {
    socket?.close()
    await stop(child)
  }
}

async function run() {
  const config = await mkdtemp(resolve('.test-companion-'))
  process.env.TEMP = process.env.TMP = config
  const server = new FakeLiveMix(full)
  try {
    await seed(config)
    await server.start()
    const saved = await session(config, server)
    server.snapshot.sessionId = 'dddddddddddd4ddd8ddddddddddddddd'
    server.pluginSlots.get(server.snapshot.state.channels[0].id)[0].params[0].id = 'new-retune'
    server.pluginSlots.get('master')[0].params[1].id = 'new-trim'
    await session(config, server, saved)
  } finally {
    try { await server.close() } finally { await rm(config, { recursive: true, force: true, maxRetries: 10 }) }
  }
}

await run()
console.log('PASS Companion 5.1.4 .tgz import + 9 buttons + 10 HTTP commands + variables + PNG feedback + cleanup')
