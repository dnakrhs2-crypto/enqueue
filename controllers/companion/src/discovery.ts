import { open } from 'node:fs/promises'
import { join } from 'node:path'
import { setTimeout as delay } from 'node:timers/promises'
import { ConnectionError, LiveMixConnection } from '../generated/livemix/connection.js'
import type { Command } from '../generated/livemix/protocol.js'

// ControlServer permits 30 commands/s per client. Leave room for controls while listParams
// pages through every plugin. Only background list requests wait.
export class CompanionConnection extends LiveMixConnection {
  override async command(command: Command, ifRevision?: number) {
    if (command.command === 'listPluginParams') {
      const version = this.store.structureVersion
      await delay(50)
      if (version !== this.store.structureVersion) throw new ConnectionError('SESSION_CHANGED')
    }
    return super.command(command, ifRevision)
  }
}

export function discoveryPaths(explicit: string, env = process.env) {
  if (explicit.trim()) return [explicit.trim()]
  const dirs = [env.APPDATA, env.USERPROFILE && join(env.USERPROFILE, 'AppData', 'Roaming')]
  return [...new Set(dirs.filter(Boolean).map(dir => join(dir!, 'LiveMix', 'control', 'discovery.json')))]
}

// LiveMixConnection intentionally masks read errors. Probe only the ability to open a file,
// leaving parsing, lease checks and authentication entirely to the original connection.
export async function selectFile(paths: string[]) {
  for (const path of paths) {
    try {
      const file = await open(path, 'r')
      await file.close()
      return { path, denied: false }
    } catch (e) {
      const code = (e as NodeJS.ErrnoException).code
      if (code === 'EACCES' || code === 'EPERM' || code === 'ERR_ACCESS_DENIED') return { path, denied: true }
      if (code !== 'ENOENT' && code !== 'ENOTDIR') break
    }
  }
  return { path: paths[0] ?? '', denied: false }
}
