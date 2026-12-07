import { encodeHudMessage, installEndpoint, mergePatch } from './protocol'
import type { HostToHudMessage, HudLanguage, HudToHostMessage, HudStatePatch, ViewportMetrics } from './protocol'
import { clampHudUiScale, initialState } from './state'
import { MockHost, type Prompt } from '../mock/MockHost'

export class HudController {
  state = initialState()
  viewport?: ViewportMetrics
  mock?: MockHost
  prompt?: Prompt
  history: string[] = []
  private listeners = new Set<() => void>()
  private pending = new Map<number, (value: string) => void>()
  private requestId = 0
  private removeEndpoint: () => void
  private post: (raw: string) => void
  constructor(target: Window) {
    this.removeEndpoint = installEndpoint(target, (msg) => this.receive(msg))
    const native = target.__VCAM_NATIVE__
    if (!native || new URLSearchParams(target.location.search).get('mock') === '1') {
      this.mock = new MockHost(
        (msg) => target.vcamHud?.onHostMessage(msg),
        (prompt) => {
          this.prompt = prompt
          this.notify()
        },
      )
      this.post = (raw) => this.mock?.postMessage(raw)
    } else {
      this.post = (raw) => native.postMessage(raw)
    }
  }
  subscribe = (fn: () => void) => {
    this.listeners.add(fn)
    return () => {
      this.listeners.delete(fn)
    }
  }
  private notify() {
    this.listeners.forEach((fn) => fn())
  }
  private receive(msg: HostToHudMessage) {
    switch (msg.type) {
      case 'stateSnapshot':
        this.state = msg.state
        break
      case 'statePatch':
        this.state = mergePatch(this.state, msg.patch)
        break
      case 'viewportMetrics':
        this.viewport = msg
        break
      case 'stringPromptResult': {
        const callback = this.pending.get(msg.requestId)
        this.pending.delete(msg.requestId)
        if (!msg.cancelled && msg.text.trim()) {
          callback?.(msg.text.trim())
        }
        break
      }
    }
    this.notify()
  }
  send = (message: HudToHostMessage) => {
    const raw = encodeHudMessage(message)
    if (this.mock) {
      this.history = [raw, ...this.history.slice(0, 31)]
      this.notify()
    }
    this.post(raw)
  }
  setUiScale = (scale: number) => {
    const uiScale = clampHudUiScale(scale)
    if (!this.mock) {
      this.local({ viewfinder: { uiScale } })
    }
    this.send({ type: 'setUiScale', scale: uiScale })
  }
  setLanguage = (language: HudLanguage) => {
    if (!this.mock) {
      this.local({
        viewfinder: language === 'auto' ? { language } : { language, resolvedLanguage: language },
      })
    }
    this.send({ type: 'setLanguage', language })
  }

  local(patch: HudStatePatch) {
    if (this.mock) {
      this.mock.patch(patch)
    } else {
      this.state = mergePatch(this.state, patch)
      this.notify()
    }
  }
  ask(title: string, defaultValue: string, callback: (value: string) => void) {
    while (this.pending.has(this.requestId)) {
      this.requestId = (this.requestId + 1) % 32768
      if (this.pending.size === 32768) {
        return
      }
    }
    const id = this.requestId
    this.requestId = (id + 1) % 32768
    this.pending.set(id, callback)
    this.send({ type: 'requestStringPrompt', requestId: id, title, defaultValue })
  }
  dispose() {
    this.pending.clear()
    this.removeEndpoint()
    this.listeners.clear()
  }
}
