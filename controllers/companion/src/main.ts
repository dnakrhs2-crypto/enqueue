import {
  InstanceBase, InstanceStatus, type CompanionActionDefinitions, type CompanionFeedbackDefinitions,
  type CompanionStaticUpgradeScript, type SomeCompanionConfigField,
} from '@companion-module/base'
import { ConnectionError } from '../generated/livemix/connection.js'
import { strings } from '../generated/ui/strings.js'
import { Actions } from './actions.js'
import { CompanionConnection, discoveryPaths, selectFile } from './discovery.js'
import { feedback, rgb, style } from './feedback.js'
import { capabilities, fields, kinds, names, type Labels, type Options } from './options.js'
import { catalog, matches, upgradeParameter, type Parameter } from './parameters.js'
import { presets } from './presets.js'
import { Variables } from './variables.js'
import { palette } from '../generated/ui/artwork.js'

type Config = { language?: string; discovery?: string; parameterOrigins?: Record<string, string> }

export const UpgradeScripts: CompanionStaticUpgradeScript<Config>[] = [
  (_, { actions, feedbacks }) => ({
    updatedConfig: null,
    updatedActions: actions.filter(upgradeParameter),
    updatedFeedbacks: feedbacks.filter(upgradeParameter),
  }),
]

export default class LiveMix extends InstanceBase {
  private config: Config = {}
  private language: 'ko' | 'en' = 'ko'
  private get t(): Labels { return strings[this.language] }
  private paths: string[] = []
  private denied = false
  private poll?: NodeJS.Timeout
  private actions?: Actions
  private readonly variables = new Variables()
  private parameters: Parameter[] = []
  private structure = ''
  private lastStatus = ''

  getConfigFields(): SomeCompanionConfigField[] {
    return [
      { type: 'dropdown', id: 'language', label: '언어 (Language)', width: 4, default: 'ko',
        choices: [{ id: 'ko', label: '한국어' }, { id: 'en', label: 'English' }] },
      { type: 'textinput', id: 'discovery', label: 'discovery.json', width: 8, default: '' },
    ]
  }

  async init(config: Config) {
    await this.configUpdated(config)
    this.poll = setInterval(() => {
      if (this.actions?.connection.status === 'disconnected') void this.locate()
    }, 1000)
  }

  async configUpdated(config: Config) {
    // The editor can submit just the two visible settings.
    if (this.config.parameterOrigins && !config.parameterOrigins) {
      config = { ...config, parameterOrigins: this.config.parameterOrigins }
      this.saveConfig(config, undefined)
    }
    this.config = config
    this.language = config.language === 'en' ? 'en' : 'ko'
    this.paths = discoveryPaths(config.discovery ?? '')
    await this.locate()
    this.update()
  }

  // Companion only writes the changed dropdown option when editing a button by hand.
  // Keep the original names and session for those selections on this connection.
  private manualOrigin(id: string) {
    const saved = this.config.parameterOrigins?.[id]
    const current = this.parameters.find(p => p.id === id)?.origin
    if (!current || saved === current) return saved
    this.config = { ...this.config, parameterOrigins: { ...this.config.parameterOrigins, [id]: current } }
    this.saveConfig(this.config, undefined)
    return current
  }

  private async locate() {
    const paths = this.paths
    const { path, denied } = await selectFile(paths)
    if (this.paths !== paths) return
    this.denied = denied
    if (this.actions?.connection.path !== path) {
      const replace = !!this.actions
      this.stop()
      const connection = new CompanionConnection({ discoveryPath: path })
      const actions = new Actions(connection, () => {
        if (this.actions !== actions) return
        this.variables.update(this, actions, this.t)
        this.checkFeedbacks('plugin-param', 'plugin-param-dial', 'plugin-default', 'param-match')
      }, id => this.manualOrigin(id))
      this.actions = actions
      connection.store.on('change', () => this.update())
      connection.on('status', () => this.update())
      this.update()
      if (replace) this.subscribeActions()
      connection.start()
    }
    this.status()
  }

  private stop() {
    const actions = this.actions
    this.actions = undefined
    actions?.queue.dispose()
    actions?.connection.stop()
    this.structure = ''
    this.parameters = []
  }

  async destroy() {
    clearInterval(this.poll)
    this.paths = []
    this.stop()
  }

  private report(status: InstanceStatus, message: string) {
    if (this.lastStatus === status + message) return
    this.lastStatus = status + message
    this.updateStatus(status, message)
  }

  private status() {
    const c = this.actions?.connection, t = this.t
    if (!c) return
    if (c.ready) return this.report(InstanceStatus.Ok, t.connected)
    if (c.status === 'disabled') return this.report(InstanceStatus.BadConfig, t.disabled)
    if (c.status === 'version') return this.report(InstanceStatus.ConnectionFailure, t.version)
    if (c.status !== 'disconnected') return this.report(InstanceStatus.Connecting, t.checking)
    if (this.denied) return this.report(InstanceStatus.InsufficientPermissions,
      t === strings.ko ? '파일 권한 없음' : 'File access denied')
    this.report(InstanceStatus.Disconnected, t.disconnected)
  }

  private error(e: unknown) {
    if (!this.actions?.connection.ready) return this.status()
    const code = e instanceof ConnectionError ? e.code : ''
    const t = this.t
    const message = code === 'unsupported' ? t.unsupported : code === 'duplicate' ? t.duplicate
      : code === 'missing' ? t.missing : code === 'INVALID_SETTINGS' ? t.invalidSettings : t.failure
    this.report(InstanceStatus.UnknownWarning, message)
  }

  private update() {
    const actions = this.actions
    if (!actions) return
    const { connection } = actions
    this.status()
    const s = connection.store.snapshot
    if (s) {
      actions.bindings.refresh(s)
      actions.params.refresh(s)
    }
    const key = s && connection.ready ? JSON.stringify([
      this.language, connection.store.structureVersion, s.sessionId, s.requestId,
      s.state.channels.map(c => [c.id, c.name, c.pluginGroups.map(g => g.index)]),
      [...s.state.fx, ...s.state.auxes].map(c => [c.id, c.name]), s.state.master.pluginGroups.map(g => g.index),
    ]) : s ? this.structure : 'offline' + this.language
    if (key !== this.structure) {
      this.structure = key
      this.parameters = []
      this.define(actions)
      if (connection.ready && actions.supports('plugin-param')) {
        void catalog(connection, this.t).then(({ parameters, locations }) => {
          if (this.actions !== actions || this.structure !== key) return
          this.parameters = parameters
          actions.params.setCatalog(locations)
          this.define(actions)
        }).catch(e => {
          if (this.actions === actions && this.structure === key) this.error(e)
        })
      }
    }
    this.variables.update(this, actions, this.t)
    this.checkAllFeedbacks()
  }

  private define(actions: Actions) {
    const labels = names(this.t)
    const options = fields(this.t, actions.connection.store.snapshot?.state, this.parameters)
    const commands: CompanionActionDefinitions = {}
    const feedbacks: CompanionFeedbackDefinitions = {}
    const windowFailures = new Set<string>()
    const learn = async ({ options }: { options: Options }) => {
      try { return await actions.learn(options) } catch (e) { this.error(e) }
    }
    for (const kind of kinds) {
      const parameter = capabilities[kind] === 'pluginParams'
      const base = { name: labels[kind], options: options[kind] }
      commands[kind] = {
        ...base,
        learn: kind === 'plugin-param' ? learn : undefined,
        subscribe: ({ id, options }) => {
          if (parameter) actions.params.subscribe('a' + id, options)
          else actions.bindings.subscribe(id, options, actions.connection.store.snapshot)
        },
        unsubscribe: ({ id }) => {
          actions.queue.cancelOwner(id)
          if (parameter) actions.params.remove('a' + id)
          else actions.bindings.unsubscribe(id)
        },
        callback: async ({ id, options, controlId }) => {
          try {
            await actions.run(kind, options, id)
            if (kind === 'plugin-window' && windowFailures.delete(controlId)) this.checkFeedbacks(kind)
            this.status()
          } catch (e) {
            if (kind === 'plugin-window') {
              windowFailures.add(controlId)
              this.checkFeedbacks(kind)
            }
            this.error(e)
          }
        },
      }
      feedbacks[kind] = {
        ...base, type: 'advanced',
        learn: kind === 'plugin-param' ? learn : undefined,
        callback: ({ id, options, controlId, image }) => {
          if (kind === 'plugin-window' && windowFailures.has(controlId)) return style('!', palette.warning)
          const preview = controlId.startsWith('preset:')
          if (parameter && !preview) actions.params.subscribe('f' + id, options)
          return feedback(actions, kind, options, this.t, preview ? this.parameters : undefined, image)
        },
        unsubscribe: parameter ? ({ id }) => actions.params.remove('f' + id) : undefined,
      }
    }
    feedbacks['param-match'] = {
      type: 'boolean', name: `${this.t.pluginParam} · ${this.t.targetValue}`,
      options: [...options['plugin-default'], { id: 'value', type: 'number', label: this.t.targetValue,
        min: 0, max: 100, default: 50, step: 0.01 }],
      defaultStyle: { bgcolor: rgb(palette.accent), color: rgb(palette.background) },
      learn: async event => {
        const learned = await learn(event)
        return learned && { value: learned.value }
      },
      callback: ({ id, options }) => {
        actions.params.subscribe('f' + id, options)
        if (!actions.connection.ready || !options.parameter) return false
        const p = actions.params.current(options)
        return !!p && matches(p, Number(options.value) / 100)
      },
      unsubscribe: ({ id }) => actions.params.remove('f' + id),
    }
    this.setActionDefinitions(commands)
    this.setFeedbackDefinitions(feedbacks)
    const { sections, definitions } = presets(actions, this.t, this.parameters)
    this.setPresetDefinitions(sections, definitions)
  }
}
