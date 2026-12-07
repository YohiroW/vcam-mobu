import { describe, expect, it, vi } from 'vitest'
import {
  decodeJson,
  encodeHudMessage,
  installEndpoint,
  isHostMessage,
  isHudMessage,
  mergePatch,
} from '../bridge/protocol'
import type { HostToHudMessage, HudToHostMessage } from '../bridge/protocol'
import { HudController } from '../bridge/controller'
import { initialState } from '../bridge/state'

describe('v1 bridge', () => {
  const snapshot = { type: 'stateSnapshot', version: 1, state: initialState() } as const
  it('validates full snapshots and both global entry points, then uninstalls', () => {
    const target: Pick<Window, 'vcamHud'> = {}
    const receive = vi.fn(),
      remove = installEndpoint(target, receive)
    const patch: HostToHudMessage = {
      type: 'statePatch',
      version: 1,
      patch: { camera: { focusDistanceCm: 85 } },
    }
    target.vcamHud!.onHostMessage(snapshot)
    target.vcamHud!.onHostMessageJson(JSON.stringify(patch))
    target.vcamHud!.onHostMessageJson('{')
    target.vcamHud!.onHostMessageJson('null')
    target.vcamHud!.onHostMessage({ ...snapshot, version: 2 } as unknown as HostToHudMessage)
    expect(receive.mock.calls).toEqual([[snapshot], [patch]])
    remove()
    expect(target.vcamHud).toBeUndefined()
  })
  it('merges section fields and atomically replaces arrays and nullable selection', () => {
    const original = initialState()
    const full = mergePatch(original, {
      activeBookmarkId: 'a',
      bookmarks: [{ id: 'a', index: 1, name: 'A' }],
    })
    const merged = mergePatch(full, {
      modifiers: { axisScale: [3, 2, 1] },
      bookmarks: [],
      activeBookmarkId: null,
    })
    expect(merged.modifiers).toEqual({ ...original.modifiers, axisScale: [3, 2, 1] })
    expect(merged.bookmarks).toEqual([])
    expect(merged.activeBookmarkId).toBeNull()
    expect(merged.camera).toBe(original.camera)
    expect(full.bookmarks).toHaveLength(1)
  })
  it('accepts older snapshots and validates session telemetry in snapshots and patches', () => {
    const { clientCount, viewerCount, queuedCount, controlPolicy, ...legacy } = snapshot.state.connection
    expect(isHostMessage({ ...snapshot, state: { ...snapshot.state, connection: legacy } })).toBe(true)
    for (const [fields, valid] of [
      [{ clientCount, viewerCount, queuedCount, controlPolicy }, true],
      [{ clientCount: 4, viewerCount: 3, queuedCount: 2, controlPolicy: 'lock' }, true],
      [{ controlPolicy: 'first-only' }, true], [{ controlPolicy: 'first' }, false],
      [{ viewerCount: 0.5 }, false], [{ queuedCount: -1 }, false], [{ clientCount: '2' }, false],
    ] as const) {
      expect(isHostMessage({ ...snapshot, state: { ...snapshot.state, connection: { ...legacy, ...fields } } })).toBe(valid)
      expect(isHostMessage({ type: 'statePatch', version: 1, patch: { connection: fields } })).toBe(valid)
    }
  })
  it('validates UI scale and language in commands, complete snapshots and sparse patches', () => {
    expect(snapshot.state.viewfinder.uiScale).toBe(1)
    expect(snapshot.state.viewfinder.language).toBe('auto')
    for (const [scale, valid] of [
      [0.75, true], [1.12, true], [1.5, true], [0.74, false], [1.51, false],
      [NaN, false], [Infinity, false], ['1', false],
    ] as const) {
      const viewfinder = { ...snapshot.state.viewfinder, uiScale: scale }
      expect(isHudMessage({ type: 'setUiScale', scale })).toBe(valid)
      expect(isHostMessage({ ...snapshot, state: { ...snapshot.state, viewfinder } })).toBe(valid)
      expect(isHostMessage({ type: 'statePatch', version: 1, patch: { viewfinder: { uiScale: scale } } })).toBe(valid)
    }
    for (const [language, valid] of [
      ['auto', true], ['en', true], ['zh-CN', true], ['fr', false], ['', false], [1, false],
    ] as const) {
      expect(isHudMessage({ type: 'setLanguage', language })).toBe(valid)
      expect(isHostMessage({ type: 'statePatch', version: 1, patch: { viewfinder: { language } } })).toBe(valid)
    }
    const { language: _l, resolvedLanguage: _r, ...legacyViewfinder } = snapshot.state.viewfinder
    expect(isHostMessage({ ...snapshot, state: { ...snapshot.state, viewfinder: legacyViewfinder } })).toBe(true)
    expect(isHudMessage({ type: 'setLanguage', language: 'en', extra: true })).toBe(false)
    expect(isHudMessage({ type: 'setLanguage' })).toBe(false)
    expect(isHudMessage({ type: 'setUiScale', scale: 1, extra: true })).toBe(false)
    expect(isHudMessage({ type: 'setUiScale' })).toBe(false)
    expect(mergePatch(snapshot.state, { viewfinder: { uiScale: 1.2, language: 'zh-CN', resolvedLanguage: 'zh-CN' } }).viewfinder)
      .toEqual({ ...snapshot.state.viewfinder, uiScale: 1.2, language: 'zh-CN', resolvedLanguage: 'zh-CN' })
  })
  it.each([
    { ...snapshot, state: {} },
    { ...snapshot, version: 2 },
    { type: 'statePatch', version: 1, patch: { unknown: true } },
    { type: 'statePatch', version: 1, patch: { pose: { positionCm: [0, 1] } } },
    { type: 'statePatch', version: 1, patch: { modifiers: { posCutoff: -1 } } },
    { type: 'statePatch', version: 1, patch: { camera: { aperture: NaN } } },
    { type: 'statePatch', version: 1, patch: { bookmarks: [{ id: 'a', name: 'incomplete' }] } },
    { type: 'statePatch', version: 1, patch: { viewfinder: { matteOpacity: 1.01 } } },
    { type: 'viewportMetrics', width: 0, height: 300, safeArea: { top: 0, left: 0, right: 0, bottom: 0 } },
    { type: 'stringPromptResult', requestId: 32768, cancelled: false, text: '' },
  ])('rejects invalid host data %#', (msg) => expect(isHostMessage(msg)).toBe(false))
  it('rejects prototype fields and truncated or malformed commands', () => {
    expect(
      decodeJson('{"type":"statePatch","version":1,"patch":{"__proto__":{}}}', isHostMessage),
    ).toBeUndefined()
    for (const msg of [
      {
        type: 'joystickInput',
        move: [1.1, 0, 0],
        look: [0, 0],
        flightMode: 'planar',
        moveSpeed: 1,
        lookSpeed: 1,
      },
      { type: 'transport', action: 'goto_frame' },
      { type: 'bookmarkAction', action: 'step', delta: 0 },
      { type: 'setCameraParams', focusDistance: 250 },
      { type: 'bookmarkAction', action: 'delete' },
      { type: 'setModifiers', axisScale: [1, 1, Infinity] },
      { type: 'hudReady', version: 2 },
    ]) {
      expect(isHudMessage(msg)).toBe(false)
      expect(() => encodeHudMessage(msg as HudToHostMessage)).toThrow(TypeError)
    }
  })
  it('round-trips all outbound message families', () => {
    const messages: HudToHostMessage[] = [
      { type: 'hudReady', version: 1 },
      { type: 'requestState' },
      { type: 'setHudVisibility', hidden: true },
      { type: 'setUiScale', scale: 0.85 },
      { type: 'setLanguage', language: 'zh-CN' },
      { type: 'setCameraParams', aperture: 2, focusDistanceCm: 85 },
      { type: 'setModifiers', rotCutoff: 0.3, zeroOut: true },
      {
        type: 'joystickInput',
        move: [0, 1, -1],
        look: [-1, 0],
        flightMode: 'localFlight',
        moveSpeed: 0.1,
        lookSpeed: 5,
      },
      { type: 'transport', action: 'goto_frame', frame: -5 },
      { type: 'takeAction', action: 'create', name: 'A' },
      { type: 'bookmarkAction', action: 'step', delta: -1 },
      { type: 'requestStringPrompt', requestId: 32767, title: 'Name', defaultValue: 'A' },
    ]
    for (const msg of messages) {
      expect(decodeJson(encodeHudMessage(msg), isHudMessage)).toEqual(msg)
    }
  })
  it('installs before synchronous native responses, correlates out-of-order prompts and ignores duplicates', () => {
    const sent: HudToHostMessage[] = []
    const w = {
      location: { search: '' },
      __VCAM_NATIVE__: {
        postMessage(raw: string) {
          const msg = decodeJson(raw, isHudMessage)!
          sent.push(msg)
          if (msg.type === 'hudReady') {
            w.vcamHud!.onHostMessage(snapshot)
          }
        },
      },
    } as unknown as Window
    const controller = new HudController(w)
    controller.send({ type: 'hudReady', version: 1 })
    const first = vi.fn(),
      second = vi.fn()
    controller.ask('First', '', first)
    controller.ask('Second', '', second)
    const ids = sent.filter((msg) => msg.type === 'requestStringPrompt').map((msg) => msg.requestId)
    for (const requestId of [ids[1], ids[0], ids[1]]) {
      w.vcamHud!.onHostMessage({
        type: 'stringPromptResult',
        requestId,
        cancelled: requestId === ids[0],
        text: ' B ',
      })
    }
    expect(second.mock.calls).toEqual([['B']])
    expect(first).not.toHaveBeenCalled()
    expect(controller.mock).toBeUndefined()
    controller.dispose()
  })
  it('forces mock preview when explicitly requested even with a native transport', () => {
    const postMessage = vi.fn(),
      w = { __VCAM_NATIVE__: { postMessage }, location: { search: '?mock=1' } } as unknown as Window
    const c = new HudController(w)
    c.send({ type: 'requestState' })
    expect(c.state.connection.dccConnected).toBe(true)
    expect(postMessage).not.toHaveBeenCalled()
    c.dispose()
  })
})
