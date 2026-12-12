import { copyFile, mkdir, readFile, writeFile } from 'node:fs/promises'

const { version } = JSON.parse(await readFile('package.json', 'utf8'))
const source = '../../streamdeck/src'
for (const dir of ['livemix', 'ui']) await mkdir(`generated/${dir}`, { recursive: true })
for (const file of ['protocol', 'state-store', 'command-queue', 'bindings', 'muted', 'plugin-params']) {
  await copyFile(`${source}/livemix/${file}.ts`, `generated/livemix/${file}.ts`)
}
await copyFile(`${source}/ui/strings.ts`, 'generated/ui/strings.ts')

// Use the existing bar geometry with Companion's RGB buffer in place of SVG rectangles.
const artwork = await readFile(`${source}/ui/artwork.ts`, 'utf8')
await writeFile('generated/ui/artwork.ts', artwork.replace(/function paramBar\(([^)]+)\)/,
  'const svgRect = rect; export function paramBar($1, rect = svgRect)'))

const connection = await readFile(`${source}/livemix/connection.ts`, 'utf8')
const client = /client: \{ name: "LiveMix Stream Deck", version: "\d+\.\d+\.\d+" \}/g
if (connection.match(client)?.length !== 1) throw new Error('Expected exactly one Stream Deck hello client')
await writeFile('generated/livemix/connection.ts', connection.replace(client,
  `client: { name: "LiveMix Companion", version: ${JSON.stringify(version)} }`))
