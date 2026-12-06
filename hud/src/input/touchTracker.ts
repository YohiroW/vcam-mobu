import type { Vec2, Vec3 } from '../bridge/protocol'
export type Side = 'left' | 'right'
export type Point = { x: number; y: number }
type Surface = HTMLElement | SVGElement
type Gesture = {
  start: (p: Point, id: number) => void
  move: (p: Point, id: number) => void
  end: (id: number) => void
}

// Each surface owns exactly one identifier. A second finger cannot steal a gesture.
export function bindDrag(surface: Surface, handlers: Gesture) {
  let owner: number | null = null
  const mouse = -1
  const point = (e: Touch | MouseEvent) => ({ x: e.clientX, y: e.clientY })
  function start(event: TouchEvent) {
    if (owner !== null || !event.changedTouches.length) {
      return
    }
    event.preventDefault()
    const t = event.changedTouches[0]
    owner = t.identifier
    handlers.start(point(t), owner)
  }
  function move(event: TouchEvent) {
    const t = Array.from(event.changedTouches).find((t) => t.identifier === owner)
    if (t) {
      event.preventDefault()
      handlers.move(point(t), t.identifier)
    }
  }
  function release() {
    if (owner !== null) {
      const id = owner
      owner = null
      handlers.end(id)
    }
  }
  function end(event: TouchEvent) {
    if (Array.from(event.changedTouches).some((t) => t.identifier === owner)) {
      release()
    }
  }
  function down(event: MouseEvent) {
    if (event.button === 0 && owner === null) {
      event.preventDefault()
      owner = mouse
      handlers.start(point(event), mouse)
    }
  }
  function mouseMove(event: MouseEvent) {
    if (owner === mouse) {
      handlers.move(point(event), mouse)
    }
  }
  function up() {
    if (owner === mouse) {
      release()
    }
  }
  function visibility() {
    if (document.hidden) {
      release()
    }
  }
  const abort = new AbortController()
  const opts = { passive: false, signal: abort.signal }
  surface.addEventListener('touchstart', start as EventListener, opts)
  surface.addEventListener('mousedown', down as EventListener, opts)
  window.addEventListener('touchmove', move, opts)
  window.addEventListener('touchend', end, opts)
  window.addEventListener('touchcancel', end, opts)
  window.addEventListener('mousemove', mouseMove, opts)
  window.addEventListener('mouseup', up, opts)
  window.addEventListener('blur', release, opts)
  window.addEventListener('pagehide', release, opts)
  document.addEventListener('visibilitychange', visibility, opts)
  return () => {
    abort.abort()
    release()
  }
}

export function normalizeStick(x: number, y: number): Vec2 {
  const length = Math.hypot(x, y)
  if (length <= 0.08) {
    return [0, 0]
  }
  const scale = (Math.min(1, length) - 0.08) / (0.92 * length)
  return [x * scale, y * scale]
}
export class StickTracker {
  private touches = new Map<Side, { id: number; value: Vec2 }>()
  constructor(private flush: () => void) {}
  begin(side: Side, id: number) {
    if (this.touches.has(side)) {
      return
    }
    this.touches.set(side, { id, value: [0, 0] })
  }
  move(side: Side, id: number, x: number, y: number) {
    const touch = this.touches.get(side)
    if (touch?.id === id) {
      touch.value = normalizeStick(x, y)
    }
  }
  end(side: Side, id: number) {
    if (this.touches.get(side)?.id === id) {
      this.touches.delete(side)
      this.flush()
    }
  }
  get active() {
    return this.touches.size > 0
  }
  value(side: Side): Vec2 {
    return this.touches.get(side)?.value ?? [0, 0]
  }
  vectors(invertPan: boolean): { move: Vec3; look: Vec2 } {
    const [strafe, dolly] = this.value('left')
    const [pan, crane] = this.value('right')
    return { move: [strafe, crane, dolly], look: [invertPan && pan !== 0 ? -pan : pan, 0] }
  }
}
