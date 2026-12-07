import { decodeJson, isHudLanguage, isHudMessage, isUiScale, mergePatch } from '../bridge/protocol'
import type { HudState, HudStatePatch, HostToHudMessage, HudToHostMessage, Vec3 } from '../bridge/protocol'
import { clampHudUiScale, initialState } from '../bridge/state'
import { enLabels, filmbacks, getLabels, resolveHudLanguage } from '../ui/labels'

export type Prompt = Extract<HudToHostMessage, { type: 'requestStringPrompt' }>
type StickInput = Extract<HudToHostMessage, { type: 'joystickInput' }>
type BookmarkPosition = Pick<HudState, 'camera' | 'pose'>
const clamp = (v: number, min: number, max: number) => Math.min(max, Math.max(min, v))
const radians = Math.PI / 180
const scaleStorageKey = 'vcam.hud.uiScale'
const languageStorageKey = 'vcam.hud.language'

function studioState(): HudState {
  const s = initialState()
  s.connection = {
    dccConnected: true,
    trackingActive: true,
    hasControl: true,
    streamFps: 60,
    poseHz: 60,
    cameraName: enLabels.cameraA,
    captureTransport: 'mock',
    captureWidth: 1920,
    captureHeight: 1080,
  }
  s.takes = [1, 2].map((i) => ({ name: enLabels.take + ' 00' + i, startFrame: 0, stopFrame: 300 }))
  Object.assign(s.transport, { takeName: s.takes[0].name, currentFrame: 108, timecode: '01:00:04:12' })
  return s
}
function timecode(frame: number, fps: number) {
  const rate = Math.max(1, Math.round(fps))
  const f = Math.max(0, frame + rate * 3600)
  return [Math.floor(f / rate / 3600), Math.floor(f / rate / 60) % 60, Math.floor(f / rate) % 60, f % rate]
    .map((n) => String(n).padStart(2, '0'))
    .join(':')
}
function idleStick(): StickInput {
  return {
    type: 'joystickInput',
    move: [0, 0, 0],
    look: [0, 0],
    flightMode: 'planar',
    moveSpeed: 1,
    lookSpeed: 1,
  }
}
function swaySample(t: number) {
  return [
    Math.sin(t * 0.71) * 4,
    Math.sin(t * 0.87) * 2.4,
    Math.sin(t * 0.52) * 1.7,
    Math.sin(t * 0.61) * 1.1,
    Math.sin(t * 0.77) * 0.65,
    Math.sin(t * 0.92) * 0.85,
  ]
}

export class MockHost {
  state = studioState()
  sway = true
  pending?: Prompt
  private bookmarks = new Map<string, BookmarkPosition>()
  private sequence = 0
  private stick = idleStick()
  private elapsed = 0
  private subframe = 0
  private target = Array<number>(6).fill(0)

  constructor(
    private emit: (msg: HostToHudMessage) => void,
    private showPrompt: (p: Prompt | undefined) => void = () => {},
  ) {
    try {
      const scale = Number(globalThis.localStorage?.getItem(scaleStorageKey))
      if (isUiScale(scale)) {
        this.state.viewfinder.uiScale = clampHudUiScale(scale)
      }
      const queryLang =
        typeof globalThis.location?.search === 'string'
          ? new URLSearchParams(globalThis.location.search).get('lang')
          : null
      const storedLang = globalThis.localStorage?.getItem(languageStorageKey)
      const pref = isHudLanguage(queryLang) ? queryLang : isHudLanguage(storedLang) ? storedLang : 'auto'
      this.state.viewfinder.language = pref
      this.state.viewfinder.resolvedLanguage = resolveHudLanguage(pref)
    } catch {
      // Browser storage can be disabled in standalone preview.
    }
  }

  patch(patch: HudStatePatch) {
    this.state = mergePatch(this.state, patch)
    this.emit({ type: 'statePatch', version: 1, patch })
  }
  snapshot() {
    this.emit({ type: 'stateSnapshot', version: 1, state: structuredClone(this.state) })
  }
  reset() {
    if (this.pending) {
      this.finishPrompt(true, '')
    }
    this.state = studioState()
    try {
      globalThis.localStorage?.removeItem(scaleStorageKey)
      globalThis.localStorage?.removeItem(languageStorageKey)
    } catch {
      // Reset still applies to this session.
    }
    this.bookmarks.clear()
    this.sequence = this.elapsed = this.subframe = 0
    this.sway = true
    this.target.fill(0)
    this.stick = idleStick()
    this.snapshot()
  }
  connect(connected: boolean) {
    this.stick = idleStick()
    this.patch({
      connection: {
        dccConnected: connected,
        trackingActive: connected,
        hasControl: connected,
        streamFps: connected ? 60 : 0,
        poseHz: connected ? 60 : 0,
      },
      transport: { isRecording: false, isPlaying: false },
    })
  }
  finishPrompt(cancelled: boolean, text: string) {
    const prompt = this.pending
    if (!prompt) {
      return
    }
    this.pending = undefined
    this.showPrompt(undefined)
    this.emit({ type: 'stringPromptResult', requestId: prompt.requestId, cancelled, text })
  }
  postMessage(raw: string) {
    const message = decodeJson(raw, isHudMessage)
    if (message) {
      this.handle(message)
    }
  }
  handle(msg: HudToHostMessage) {
    switch (msg.type) {
      case 'hudReady':
      case 'requestState':
        this.snapshot()
        break
      case 'setUiScale': {
        const uiScale = clampHudUiScale(msg.scale)
        try {
          globalThis.localStorage?.setItem(scaleStorageKey, String(uiScale))
        } catch {
          // The live control also works when browser storage is unavailable.
        }
        this.patch({ viewfinder: { uiScale } })
        break
      }
      case 'setLanguage': {
        try {
          globalThis.localStorage?.setItem(languageStorageKey, msg.language)
        } catch {
          // The live control also works when browser storage is unavailable.
        }
        this.patch({
          viewfinder: {
            language: msg.language,
            resolvedLanguage: resolveHudLanguage(msg.language),
          },
        })
        break
      }
      case 'setCameraParams': {
        const { type, ...params } = msg
        const camera = { ...this.state.camera, ...params }
        const preset = filmbacks.find(
          (f) => f.width === camera.filmWidthMm && f.height === camera.filmHeightMm,
        )
        camera.filmbackName = preset?.id ?? camera.filmWidthMm + ' × ' + camera.filmHeightMm
        camera.fovDeg = (2 * Math.atan(camera.filmWidthMm / (2 * camera.focalLengthMm))) / radians
        this.patch({ camera })
        break
      }
      case 'setModifiers': {
        const { type, zeroOut, ...modifiers } = msg
        this.patch({ modifiers })
        const pose = { ...this.state.pose }
        if (zeroOut) {
          this.target.fill(0)
          this.patch({ pose: { positionCm: [0, 0, 0], panDeg: 0, tiltDeg: 0, rollDeg: 0 } })
        } else if (modifiers.killRoll) {
          this.target[5] = 0
          this.patch({ pose: { rollDeg: 0 } })
        }
        if (modifiers.hold) {
          this.target = [...pose.positionCm, pose.panDeg, pose.tiltDeg, this.state.pose.rollDeg]
          if (zeroOut) {
            this.target.fill(0)
          }
        }
        break
      }
      case 'joystickInput':
        this.stick = msg
        break
      case 'transport':
        this.transport(msg)
        break
      case 'takeAction':
        this.selectTake(msg.name, msg.action === 'create')
        break
      case 'bookmarkAction':
        this.bookmark(msg)
        break
      case 'requestStringPrompt':
        if (this.pending) {
          this.finishPrompt(true, '')
        }
        this.pending = msg
        this.showPrompt(msg)
        break
      case 'setHudVisibility':
        break
    }
  }
  private setFrame(frame: number, extras: Partial<HudState['transport']> = {}) {
    const t = this.state.transport
    const currentFrame = clamp(frame, t.startFrame, t.stopFrame)
    this.patch({ transport: { currentFrame, timecode: timecode(currentFrame, t.fps), ...extras } })
  }
  private selectTake(name: string, create: boolean) {
    if (!name.trim()) {
      return false
    }
    let take = this.state.takes.find((t) => t.name === name)
    if (!take && create) {
      const { startFrame, stopFrame } = this.state.transport
      take = { name, startFrame, stopFrame }
      this.patch({ takes: [...this.state.takes, take] })
    }
    if (!take) {
      return false
    }
    this.subframe = 0
    this.patch({
      transport: {
        takeName: name,
        startFrame: take.startFrame,
        stopFrame: take.stopFrame,
        isPlaying: false,
        isRecording: false,
      },
    })
    this.setFrame(take.startFrame)
    return true
  }
  private transport(msg: Extract<HudToHostMessage, { type: 'transport' }>) {
    if (msg.action === 'record' && msg.overrideTake && !this.selectTake(msg.overrideTake, false)) {
      return
    }
    const t = this.state.transport
    this.subframe = 0
    switch (msg.action) {
      case 'play':
      case 'record':
        this.setFrame(t.currentFrame === t.stopFrame ? t.startFrame : t.currentFrame, {
          isPlaying: true,
          isRecording: msg.action === 'record',
        })
        break
      case 'pause':
      case 'stop':
        this.patch({ transport: { isPlaying: false, isRecording: false } })
        break
      case 'toggle_loop':
        this.patch({ transport: { isLooping: !t.isLooping } })
        break
      case 'goto_frame':
        this.setFrame(msg.frame)
        break
      case 'goto_start':
        this.setFrame(t.startFrame)
        break
      case 'goto_end':
        this.setFrame(t.stopFrame)
        break
      case 'step_back':
        this.setFrame(t.currentFrame - 1)
        break
      case 'step_forward':
        this.setFrame(t.currentFrame + 1)
        break
    }
  }
  private bookmark(msg: Extract<HudToHostMessage, { type: 'bookmarkAction' }>) {
    const { bookmarks, activeBookmarkId, camera, pose } = this.state
    if (msg.action === 'save') {
      const index = ++this.sequence
      const id = 'bm-' + index
      this.bookmarks.set(id, structuredClone({ camera, pose }))
      const labels = getLabels(
        resolveHudLanguage(this.state.viewfinder.language, this.state.viewfinder.resolvedLanguage),
      )
      this.patch({
        bookmarks: [
          ...bookmarks,
          { id, index, name: msg.name || labels.bookmark + ' ' + index, focalLengthMm: camera.focalLengthMm },
        ],
        activeBookmarkId: id,
      })
      return
    }
    if (msg.action === 'delete') {
      this.bookmarks.delete(msg.id)
      this.patch({
        bookmarks: bookmarks.filter((b) => b.id !== msg.id),
        activeBookmarkId: msg.id === activeBookmarkId ? null : activeBookmarkId,
      })
      return
    }
    let id: string
    if (msg.action === 'step') {
      if (!bookmarks.length) {
        return
      }
      const current = bookmarks.findIndex((b) => b.id === activeBookmarkId)
      const base = current < 0 && msg.delta < 0 ? 0 : current
      id = bookmarks[(base + msg.delta + bookmarks.length) % bookmarks.length].id
    } else {
      id = msg.id
    }
    const saved = this.bookmarks.get(id)
    if (saved) {
      const { pose: p } = saved
      this.target = [...p.positionCm, p.panDeg, p.tiltDeg, p.rollDeg]
      this.patch({ ...structuredClone(saved), activeBookmarkId: id })
    }
  }
  tick(dt: number) {
    if (!(dt > 0) || !this.state.connection.dccConnected) {
      return
    }
    const t = this.state.transport
    if (t.isPlaying) {
      this.subframe += dt * t.fps
      const steps = Math.floor(this.subframe)
      if (steps) {
        this.subframe -= steps
        const next = t.currentFrame + steps
        if (next > t.stopFrame && t.isLooping) {
          this.setFrame(t.startFrame + ((next - t.startFrame) % (t.stopFrame - t.startFrame + 1)))
        } else if (next >= t.stopFrame && !t.isLooping) {
          this.setFrame(t.stopFrame, { isPlaying: false, isRecording: false })
        } else {
          this.setFrame(next)
        }
      }
    }
    const before = swaySample(this.elapsed)
    this.elapsed += dt
    const { modifiers: m, pose: p } = this.state
    if (m.hold) {
      return
    }
    const after = swaySample(this.elapsed)
    const s = this.stick
    const local = s.flightMode === 'localFlight'
    const yaw = local ? p.panDeg * radians : 0
    const pitch = local ? p.tiltDeg * radians : 0
    const [x, y, z] = s.move
    const move = 90 * s.moveSpeed * dt
    const look = 45 * s.lookSpeed * dt
    const delta = [
      (x * Math.cos(yaw) + z * Math.cos(pitch) * Math.sin(yaw)) * move,
      (y + z * Math.sin(pitch)) * move,
      (z * Math.cos(pitch) * Math.cos(yaw) - x * Math.sin(yaw)) * move,
      s.look[0] * look,
      s.look[1] * look,
      0,
    ]
    const previous = [...p.positionCm, p.panDeg, p.tiltDeg, p.rollDeg]
    const result = delta.map((v, i) => {
      const scale = i < 3 ? m.axisScale[i] : 1
      this.target[i] += scale * (v + (this.sway ? after[i] - before[i] : 0))
      if (i === 5 && m.killRoll) {
        this.target[i] = 0
      }
      const hz = i < 3 ? m.posCutoff : m.rotCutoff
      const alpha = hz > 0 ? 1 / (1 + 1 / (2 * Math.PI * hz * dt)) : 1
      return previous[i] + alpha * (this.target[i] - previous[i])
    })
    if (result.some((v, i) => Math.abs(v - previous[i]) > 1e-7)) {
      this.patch({
        pose: {
          positionCm: result.slice(0, 3) as Vec3,
          panDeg: result[3],
          tiltDeg: result[4],
          rollDeg: result[5],
        },
      })
    }
  }
}
