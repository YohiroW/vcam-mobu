// @vitest-environment happy-dom
import { describe, expect, it, vi } from 'vitest'
import { MockHost } from '../mock/MockHost'
import { HudController } from '../bridge/controller'
import { isHostMessage } from '../bridge/protocol'

function studio() {
  const host = new MockHost((msg) => expect(isHostMessage(msg)).toBe(true))
  host.sway = false
  return host
}
describe('mock host', () => {
  it('restores a valid UI scale across instances and clears it on reset', () => {
    const key = 'vcam.hud.uiScale'
    const emit = vi.fn()
    try {
      for (const invalid of ['bad', '0.5', '2']) {
        localStorage.setItem(key, invalid)
        expect(studio().state.viewfinder.uiScale).toBe(1)
      }
      const host = new MockHost(emit)
      host.postMessage('{"type":"setUiScale","scale":1.347}')
      expect(emit).toHaveBeenLastCalledWith({
        type: 'statePatch', version: 1, patch: { viewfinder: { uiScale: 1.35 } },
      })
      const next = studio()
      expect(next.state.viewfinder.uiScale).toBe(1.35)
      next.reset()
      expect(next.state.viewfinder.uiScale).toBe(1)
      expect(localStorage.getItem(key)).toBeNull()
      expect(studio().state.viewfinder.uiScale).toBe(1)
    } finally {
      localStorage.removeItem(key)
    }
  })
  it('persists and resets HUD language preferences in mock storage', () => {
    const key = 'vcam.hud.language'
    const emit = vi.fn()
    try {
      localStorage.setItem(key, 'invalid')
      expect(studio().state.viewfinder.language).toBe('auto')
      const host = new MockHost(emit)
      host.postMessage('{"type":"setLanguage","language":"zh-CN"}')
      expect(emit).toHaveBeenLastCalledWith({
        type: 'statePatch',
        version: 1,
        patch: { viewfinder: { language: 'zh-CN', resolvedLanguage: 'zh-CN' } },
      })
      const next = studio()
      expect(next.state.viewfinder.language).toBe('zh-CN')
      expect(next.state.viewfinder.resolvedLanguage).toBe('zh-CN')
      next.reset()
      expect(next.state.viewfinder.language).toBe('auto')
      expect(localStorage.getItem(key)).toBeNull()
    } finally {
      localStorage.removeItem(key)
    }
  })
  it('merges partial camera edits, matches filmback dimensions, and computes horizontal FOV', () => {
    const h = studio()
    h.postMessage('malformed')
    h.handle({ type: 'setCameraParams', filmWidthMm: 36, filmHeightMm: 24 })
    h.handle({ type: 'setCameraParams', focusDistanceCm: 85, aperture: 4 })
    expect(h.state.camera).toMatchObject({
      filmbackName: 'Full Frame',
      focusDistanceCm: 85,
      focalLengthMm: 35,
      aperture: 4,
    })
    expect(h.state.camera.fovDeg).toBeCloseTo(54.4322, 3)
  })
  it('freezes during HOLD, suppresses roll, and consumes ZERO as a pulse', () => {
    const h = studio()
    h.sway = true
    h.tick(0.2)
    const pose = structuredClone(h.state.pose)
    expect(pose.rollDeg).not.toBe(0)
    h.handle({ type: 'setModifiers', hold: true })
    h.tick(0.5)
    expect(h.state.pose).toEqual(pose)
    h.handle({ type: 'setModifiers', hold: false, killRoll: true })
    h.tick(0.1)
    expect(h.state.pose.rollDeg).toBe(0)
    expect(h.state.pose.panDeg).not.toBe(pose.panDeg)
    h.handle({ type: 'setModifiers', zeroOut: true })
    expect(h.state.pose).toEqual({ positionCm: [0, 0, 0], panDeg: 0, tiltDeg: 0, rollDeg: 0 })
    h.tick(0.1)
    expect(h.state.pose.panDeg).not.toBe(0)
    expect(h.state.modifiers).not.toHaveProperty('zeroOut')
  })
  it('uses axis order, scale, signed look, local heading, and independent cutoff frequencies', () => {
    const h = studio()
    const input = {
      type: 'joystickInput',
      move: [1, 0, 0],
      look: [1, 0],
      flightMode: 'planar',
      moveSpeed: 1,
      lookSpeed: 2,
    } as const
    h.handle({ type: 'setModifiers', axisScale: [2, 1, 1], posCutoff: 0.3, rotCutoff: 0 })
    h.handle({ ...input, move: [1, 0, 0], look: [1, 0] })
    h.tick(1)
    expect(h.state.pose.positionCm[0]).toBeGreaterThan(0)
    expect(h.state.pose.positionCm[0]).toBeLessThan(180)
    expect(h.state.pose.panDeg).toBe(90)
    h.handle({ type: 'setModifiers', posCutoff: 0 })
    h.handle({ ...input, flightMode: 'localFlight', move: [0, 1, 1], look: [0, 0] })
    h.tick(1)
    expect(h.state.pose.positionCm[0]).toBeCloseTo(360)
    expect(h.state.pose.positionCm[1]).toBe(90)
    expect(h.state.pose.positionCm[2]).toBeCloseTo(0)
  })
  it('advances fractional frames, scrubs, steps, loops and stops recording at the end', () => {
    const h = studio()
    h.handle({ type: 'transport', action: 'goto_start' })
    h.handle({ type: 'transport', action: 'play' })
    h.tick(0.02)
    expect(h.state.transport.currentFrame).toBe(0)
    h.tick(0.03)
    expect(h.state.transport.currentFrame).toBe(1)
    h.handle({ type: 'transport', action: 'pause' })
    h.tick(1)
    expect(h.state.transport.currentFrame).toBe(1)
    h.handle({ type: 'transport', action: 'goto_frame', frame: 299 })
    h.handle({ type: 'transport', action: 'record' })
    h.tick(1 / 24)
    expect(h.state.transport).toMatchObject({ isRecording: false, isPlaying: false, currentFrame: 300 })
    h.handle({ type: 'transport', action: 'step_back' })
    h.handle({ type: 'transport', action: 'toggle_loop' })
    h.handle({ type: 'transport', action: 'record' })
    h.tick(2 / 24)
    expect(h.state.transport).toMatchObject({ isRecording: true, currentFrame: 0, timecode: '01:00:00:00' })
    h.handle({ type: 'transport', action: 'stop' })
    h.handle({ type: 'transport', action: 'goto_end' })
    h.handle({ type: 'transport', action: 'step_forward' })
    expect(h.state.transport).toMatchObject({ isPlaying: false, isRecording: false, currentFrame: 300 })
  })
  it('creates and selects takes and respects explicit record destinations', () => {
    const h = studio()
    h.handle({ type: 'takeAction', action: 'create', name: 'Close-up' })
    h.handle({ type: 'takeAction', action: 'create', name: 'Close-up' })
    expect(h.state.takes).toHaveLength(3)
    expect(h.state.transport.takeName).toBe('Close-up')
    h.handle({ type: 'takeAction', action: 'select', name: 'Take 002' })
    h.handle({ type: 'transport', action: 'record', overrideTake: 'missing' })
    expect(h.state.transport.isRecording).toBe(false)
    h.handle({ type: 'transport', action: 'record', overrideTake: 'Close-up' })
    expect(h.state.transport).toMatchObject({ takeName: 'Close-up', isPlaying: true, isRecording: true })
  })
  it('saves and restores independent bookmark poses and lenses, wraps steps, deletes stable IDs', () => {
    const h = studio()
    h.handle({ type: 'bookmarkAction', action: 'save', name: 'Wide' })
    const a = h.state.activeBookmarkId!
    h.handle({ type: 'setCameraParams', focalLengthMm: 85 })
    h.handle({
      type: 'joystickInput',
      move: [1, 0, 0],
      look: [0, 0],
      moveSpeed: 1,
      lookSpeed: 1,
      flightMode: 'planar',
    })
    h.tick(1)
    h.handle({ type: 'bookmarkAction', action: 'save', name: 'Close' })
    const b = h.state.activeBookmarkId!
    h.handle({ type: 'bookmarkAction', action: 'step', delta: 1 })
    expect(h.state.activeBookmarkId).toBe(a)
    expect(h.state.pose.positionCm).toEqual([0, 0, 0])
    expect(h.state.camera.focalLengthMm).toBe(35)
    h.handle({ type: 'bookmarkAction', action: 'recall', id: b })
    expect(h.state.pose.positionCm).toEqual([90, 0, 0])
    expect(h.state.camera.focalLengthMm).toBe(85)
    h.handle({ type: 'bookmarkAction', action: 'delete', id: b })
    expect(h.state.activeBookmarkId).toBeNull()
    h.handle({ type: 'bookmarkAction', action: 'step', delta: -1 })
    expect(h.state.activeBookmarkId).toBe(a)
  })
  it('delivers inline prompt results through the installed bridge, including cancellation', () => {
    const w = { location: { search: '' } } as Window
    const c = new HudController(w),
      callback = vi.fn()
    const entry = vi.spyOn(w.vcamHud!, 'onHostMessage')
    c.ask('Name bookmark', 'First', callback)
    const id = c.prompt!.requestId
    c.mock!.finishPrompt(false, 'Wide')
    expect(entry).toHaveBeenCalledWith({
      type: 'stringPromptResult',
      requestId: id,
      cancelled: false,
      text: 'Wide',
    })
    c.ask('Name take', 'Second', callback)
    c.mock!.finishPrompt(true, '')
    expect(callback.mock.calls).toEqual([['Wide']])
    expect(c.prompt).toBeUndefined()
    c.dispose()
  })
  it('disconnects, resets and responds to snapshot requests', () => {
    const emit = vi.fn(),
      h = new MockHost(emit)
    h.connect(false)
    const before = structuredClone(h.state.pose)
    h.tick(1)
    expect(h.state.pose).toEqual(before)
    h.reset()
    h.handle({ type: 'requestState' })
    expect(emit.mock.lastCall?.[0]).toMatchObject({
      type: 'stateSnapshot',
      version: 1,
      state: { connection: { dccConnected: true } },
    })
  })
})
