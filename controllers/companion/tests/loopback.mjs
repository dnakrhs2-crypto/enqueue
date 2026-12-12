// Preloaded only in the disposable 5.1.4 server. Satellite has no enable switch.
// Keep its TCP/WS ports closed and suppress Bonjour discovery and online requests.
import { Server, Socket } from 'node:net'
import { Socket as Datagram } from 'node:dgram'

const listen = Server.prototype.listen
Server.prototype.listen = function (...args) {
  const port = Number(args[0]?.port ?? args[0])
  if (port === 16622 || port === 16623) return this
  if (Number.isInteger(port)) {
    const host = args[0]?.host ?? args[1]
    if (host !== '127.0.0.1' && host !== '::1') throw new Error('Non-loopback listener in Companion test')
  }
  return listen.apply(this, args)
}

const connect = Socket.prototype.connect
Socket.prototype.connect = function (...args) {
  const options = Array.isArray(args[0]) ? args[0][0] : args[0]
  const host = typeof options === 'number' ? args[1] : options?.host
  if (typeof host === 'string' && !['localhost', '127.0.0.1', '::1'].includes(host)) {
    queueMicrotask(() => this.destroy(new Error('Offline Companion test')))
    return this
  }
  return connect.apply(this, args)
}
Datagram.prototype.bind = function () { return this }
Datagram.prototype.send = function () {}
