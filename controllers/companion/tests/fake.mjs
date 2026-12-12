import { resolve } from 'node:path'
import { setTimeout as delay } from 'node:timers/promises'
import pkg from '../package.json' with { type: 'json' }

// The existing fake resolves its read-only fixtures from cwd once, on import.
const root = process.cwd()
export const { FakeLiveMix } = await (async () => {
  try {
    process.chdir(resolve(root, '../../streamdeck'))
    return await import('../../../streamdeck/tests/fake-livemix-server.mjs')
  } finally {
    process.chdir(root)
  }
})()

export const full = { pluginParams: true, auxOn: true, masterPluginGroups: true }
export const client = { name: 'LiveMix Companion', version: pkg.version }
export const edits = server => server.received.filter(m => m.type === 'command' &&
  !['listPluginChains', 'listPluginParams', 'getPluginParam', 'watchPluginParams'].includes(m.command))

export async function until(description, check, timeout = 5000) {
  const deadline = Date.now() + timeout
  do {
    const value = await check()
    if (value) return value
    await delay(40)
  } while (Date.now() < deadline)
  throw new Error(`Timeout waiting for ${description}`)
}
