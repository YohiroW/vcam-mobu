// The runtime contract is also the TypeScript source of truth.
type Guard<T> = (value: unknown) => value is T
type Shape = Record<string, Guard<unknown>>
type Fields<S extends Shape> = { [K in keyof S]: S[K] extends Guard<infer T> ? T : never }
type Valid<G> = G extends Guard<infer T> ? T : never

function record(value: unknown): value is Record<string, unknown> {
  if (value === null || typeof value !== 'object') {
    return false
  }
  const proto = Object.getPrototypeOf(value)
  return proto === Object.prototype || proto === null
}

function object<R extends Shape, O extends Shape = {}>(
  required: R,
  optional?: O,
): Guard<Fields<R> & Partial<Fields<O>>> {
  const allowed = { ...required, ...optional }
  return (value): value is Fields<R> & Partial<Fields<O>> => {
    if (!record(value)) {
      return false
    }
    return (
      Object.keys(required).every((key) => Object.hasOwn(value, key)) &&
      Object.entries(value).every(([key, item]) => Object.hasOwn(allowed, key) && allowed[key](item))
    )
  }
}

function choices<const T extends readonly (string | number)[]>(...values: T): Guard<T[number]> {
  return (value): value is T[number] => values.some((item) => item === value)
}

function numeric(min = -Infinity, max = Infinity, integer = false): Guard<number> {
  return (v): v is number =>
    typeof v === 'number' &&
    Number.isFinite(v) &&
    v >= min &&
    v <= max &&
    (!integer || Number.isSafeInteger(v))
}

const string: Guard<string> = (v): v is string => typeof v === 'string'
const bool: Guard<boolean> = (v): v is boolean => typeof v === 'boolean'
const finite = numeric()
const positive = numeric(Number.MIN_VALUE)
const nonnegative = numeric(0)
const frame = numeric(-Number.MAX_SAFE_INTEGER, Number.MAX_SAFE_INTEGER, true)
const count = numeric(0, Number.MAX_SAFE_INTEGER, true)
const requestId = numeric(-32768, 32767, true)
const normalized = numeric(-1, 1)
const speed = numeric(0.1, 5)
export const isUiScale = numeric(0.75, 1.5)
export const isHudLanguage = choices('auto', 'en', 'zh-CN')
export const isResolvedLanguage = choices('en', 'zh-CN')
export type HudLanguage = Valid<typeof isHudLanguage>
export type ResolvedLanguage = Valid<typeof isResolvedLanguage>
const flightMode = choices('planar', 'localFlight')
export type Vec3 = [number, number, number]
export type Vec2 = [number, number]
function vector(check: Guard<number>, size: 2): Guard<Vec2>
function vector(check: Guard<number>, size: 3): Guard<Vec3>
function vector(check: Guard<number>, size: number) {
  return (value: unknown) => Array.isArray(value) && value.length === size && Array.from(value).every(check)
}
function list<T>(check: Guard<T>): Guard<T[]> {
  return (value): value is T[] => Array.isArray(value) && Array.from(value).every(check)
}

const lens = {
  focalLengthMm: positive,
  filmWidthMm: positive,
  filmHeightMm: positive,
  focusDistanceCm: positive,
  aperture: positive,
}
const motion = {
  axisScale: vector(numeric(0.1, 10), 3),
  posCutoff: nonnegative,
  rotCutoff: nonnegative,
  killRoll: bool,
  hold: bool,
}
const connection = {
  dccConnected: bool,
  trackingActive: bool,
  hasControl: bool,
  streamFps: nonnegative,
  poseHz: nonnegative,
  cameraName: string,
  captureTransport: string,
  captureWidth: count,
  captureHeight: count,
}
const camera = { ...lens, filmbackName: string, fovDeg: numeric(0, 180) }
const session = {
  clientCount: count,
  viewerCount: count,
  queuedCount: count,
  controlPolicy: choices('queue', 'lock', 'first-only'),
}
const pose = { panDeg: finite, tiltDeg: finite, rollDeg: finite, positionCm: vector(finite, 3) }
const modifiers = { ...motion, holdLocked: bool }
const joysticks = {
  visible: bool,
  flightMode,
  moveSpeed: speed,
  lookSpeed: speed,
  invertPan: bool,
  invertTilt: bool,
}
const transport = {
  isPlaying: bool,
  isRecording: bool,
  isLooping: bool,
  currentFrame: frame,
  startFrame: frame,
  stopFrame: frame,
  fps: nonnegative,
  timecode: string,
  takeName: string,
}
const viewfinder = {
  uiScale: isUiScale,
  matteAspect: choices('off', '16:9', '1.85:1', '2.39:1', '4:3', '9:16'),
  matteOpacity: numeric(0, 1),
  guide: choices('off', 'thirds', 'safe', 'golden', 'crosshair'),
  reticle: choices('off', 'cross', 'dot', 'brackets'),
  tallyBorder: bool,
}
const viewfinderLocale = {
  language: isHudLanguage,
  resolvedLanguage: isResolvedLanguage,
}
const collections = {
  takes: list(object({ name: string, startFrame: frame, stopFrame: frame })),
  bookmarks: list(object({ id: string, index: count, name: string }, { focalLengthMm: positive })),
}
const active = { activeBookmarkId: (v: unknown): v is string | null => v === null || string(v) }
const state = object(
  {
    connection: object(connection, session),
    camera: object(camera),
    pose: object(pose),
    modifiers: object(modifiers),
    joysticks: object(joysticks),
    transport: object(transport),
    viewfinder: object(viewfinder, viewfinderLocale),
    ...collections,
  },
  active,
)
const patch = object(
  {},
  {
    connection: object({}, { ...connection, ...session }),
    camera: object({}, camera),
    pose: object({}, pose),
    modifiers: object({}, modifiers),
    joysticks: object({}, joysticks),
    transport: object({}, transport),
    viewfinder: object({}, { ...viewfinder, ...viewfinderLocale }),
    ...collections,
    ...active,
  },
)
export type HudState = Valid<typeof state>
export type HudStatePatch = Valid<typeof patch>

export function mergePatch(previous: HudState, changes: HudStatePatch): HudState {
  const result = { ...previous, ...changes }
  function group<
    K extends 'connection' | 'camera' | 'pose' | 'modifiers' | 'joysticks' | 'transport' | 'viewfinder',
  >(key: K) {
    return changes[key] ? { ...previous[key], ...changes[key] } : previous[key]
  }
  return {
    ...result,
    connection: group('connection'),
    camera: group('camera'),
    pose: group('pose'),
    modifiers: group('modifiers'),
    joysticks: group('joysticks'),
    transport: group('transport'),
    viewfinder: group('viewfinder'),
  }
}

const version = choices(1)
const viewport = object(
  {
    type: choices('viewportMetrics'),
    width: positive,
    height: positive,
    safeArea: object({ top: nonnegative, right: nonnegative, bottom: nonnegative, left: nonnegative }),
  },
  { deviceHint: choices('phone', 'tablet', 'desktop') },
)
export type ViewportMetrics = Valid<typeof viewport>
const host = [
  object({ type: choices('stateSnapshot'), version, state }),
  object({ type: choices('statePatch'), version, patch }),
  object({ type: choices('stringPromptResult'), requestId, cancelled: bool, text: string }),
  viewport,
] as const
const override = { overrideTake: string }
const hud = [
  object({ type: choices('hudReady'), version }),
  object({ type: choices('requestState') }),
  object({ type: choices('setCameraParams') }, lens),
  object({ type: choices('setModifiers') }, { ...motion, zeroOut: bool }),
  object({
    type: choices('joystickInput'),
    move: vector(normalized, 3),
    look: vector(normalized, 2),
    flightMode,
    moveSpeed: speed,
    lookSpeed: speed,
  }),
  object({ type: choices('transport'), action: choices('goto_frame'), frame }, override),
  object(
    {
      type: choices('transport'),
      action: choices(
        'play',
        'pause',
        'stop',
        'record',
        'goto_start',
        'goto_end',
        'step_back',
        'step_forward',
        'toggle_loop',
      ),
    },
    { ...override, frame },
  ),
  object({ type: choices('takeAction'), action: choices('select', 'create'), name: string }),
  object({ type: choices('bookmarkAction'), action: choices('save') }, { name: string }),
  object({ type: choices('bookmarkAction'), action: choices('recall', 'delete'), id: string }),
  object({ type: choices('bookmarkAction'), action: choices('step'), delta: choices(-1, 1) }),
  object({ type: choices('requestStringPrompt'), requestId, title: string, defaultValue: string }),
  object({ type: choices('setHudVisibility'), hidden: bool }),
  object({ type: choices('setUiScale'), scale: isUiScale }),
  object({ type: choices('setLanguage'), language: isHudLanguage }),
] as const
export type HostToHudMessage = Valid<(typeof host)[number]>
export type HudToHostMessage = Valid<(typeof hud)[number]>
export function isHostMessage(v: unknown): v is HostToHudMessage {
  return host.some((check) => check(v))
}
export function isHudMessage(v: unknown): v is HudToHostMessage {
  return hud.some((check) => check(v))
}

export function decodeJson<T>(raw: string, check: Guard<T>): T | undefined {
  try {
    const value: unknown = JSON.parse(raw)
    if (check(value)) {
      return value
    }
  } catch {
    /* Ignore an incomplete or malformed host frame. */
  }
}
export function encodeHudMessage(message: HudToHostMessage): string {
  if (!isHudMessage(message)) {
    throw new TypeError('Invalid VCam HUD message')
  }
  return JSON.stringify(message)
}
export interface HudEndpoint {
  onHostMessage(message: HostToHudMessage): void
  onHostMessageJson(rawJson: string): void
}
declare global {
  interface Window {
    vcamHud?: HudEndpoint
    __VCAM_NATIVE__?: { postMessage(rawJson: string): void }
  }
}
export function installEndpoint(
  target: Pick<Window, 'vcamHud'>,
  receive: (message: HostToHudMessage) => void,
) {
  const endpoint: HudEndpoint = {
    onHostMessage(message) {
      if (isHostMessage(message)) {
        receive(message)
      }
    },
    onHostMessageJson(raw) {
      const message = decodeJson(raw, isHostMessage)
      if (message) {
        receive(message)
      }
    },
  }
  target.vcamHud = endpoint
  return () => {
    if (target.vcamHud === endpoint) {
      delete target.vcamHud
    }
  }
}
