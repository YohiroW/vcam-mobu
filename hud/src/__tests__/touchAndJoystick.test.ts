import { afterEach, describe, expect, it, vi } from 'vitest'
import { bindDrag, normalizeStick, StickTracker, type Side } from '../input/touchTracker'

it('applies a radial deadzone, continuous remapping and a circular clamp', () => {
  expect(normalizeStick(0.05, 0.05)).toEqual([0, 0])
  expect(normalizeStick(0.08, 0)).toEqual([0, 0])
  expect(normalizeStick(0.081, 0)[0]).toBeCloseTo(0.001 / 0.92)
  const [x, y] = normalizeStick(2, -2)
  expect(Math.hypot(x, y)).toBeCloseTo(1)
  expect(x).toBeCloseTo(-y)
})
describe('native input lifecycle', () => {
  afterEach(() => vi.unstubAllGlobals())
  function rig() {
    const win = new EventTarget(),
      doc = Object.assign(new EventTarget(), { hidden: false })
    vi.stubGlobal('window', win)
    vi.stubGlobal('document', doc)
    const flush = vi.fn(() => tracker.vectors(false))
    const tracker: StickTracker = new StickTracker(flush)
    function attach(side: Side) {
      const el = new EventTarget()
      const remove = bindDrag(el as HTMLElement, {
        start: ({ x, y }, id) => {
          tracker.begin(side, id)
          tracker.move(side, id, x, y)
        },
        move: ({ x, y }, id) => tracker.move(side, id, x, y),
        end: (id) => tracker.end(side, id),
      })
      return { el, remove }
    }
    const left = attach('left'),
      right = attach('right')
    function touch(target: EventTarget, type: string, id: number, x = 0, y = 0) {
      target.dispatchEvent(
        Object.assign(new Event(type, { cancelable: true }), {
          changedTouches: [{ identifier: id, clientX: x, clientY: y }],
        }),
      )
    }
    return { win, doc, tracker, flush, left, right, touch }
  }
  it('routes concurrent touch identifiers without cross-talk and flushes immediately on release and cancel', () => {
    const { win, left, right, touch, tracker, flush } = rig()
    touch(left.el, 'touchstart', 4, 1, 0)
    touch(right.el, 'touchstart', 9, 0, -1)
    touch(left.el, 'touchstart', 11, -1, 1)
    touch(win, 'touchmove', 11, 0, 1)
    expect(tracker.vectors(false)).toEqual({ move: [1, -1, 0], look: [0, 0] })
    touch(win, 'touchmove', 9, 1, 0)
    expect(tracker.vectors(true)).toEqual({ move: [1, 0, 0], look: [-1, 0] })
    touch(win, 'touchend', 4)
    expect(flush.mock.results.at(-1)?.value).toEqual({ move: [0, 0, 0], look: [1, 0] })
    touch(win, 'touchcancel', 9)
    expect(flush.mock.results.at(-1)?.value).toEqual({ move: [0, 0, 0], look: [0, 0] })
    expect(tracker.active).toBe(false)
    left.remove()
    right.remove()
  })
  it.each(['blur', 'visibilitychange', 'pagehide', 'unmount'])(
    'stops both sticks synchronously on %s',
    (reason) => {
      const { win, doc, left, right, touch, flush } = rig()
      touch(left.el, 'touchstart', 15, 1, 0)
      touch(right.el, 'touchstart', 3, -1, 0)
      if (reason === 'visibilitychange') {
        doc.hidden = true
        doc.dispatchEvent(new Event(reason))
      } else if (reason === 'unmount') {
        left.remove()
        right.remove()
      } else {
        win.dispatchEvent(new Event(reason))
      }
      expect(flush.mock.results.at(-1)?.value).toEqual({ move: [0, 0, 0], look: [0, 0] })
    },
  )
  it('supports mouse drag and release outside the pad', () => {
    const { win, left, tracker, flush } = rig()
    left.el.dispatchEvent(Object.assign(new Event('mousedown'), { button: 0, clientX: 0, clientY: 1 }))
    win.dispatchEvent(Object.assign(new Event('mousemove'), { clientX: -1, clientY: 0 }))
    expect(tracker.vectors(false).move).toEqual([-1, 0, 0])
    win.dispatchEvent(new Event('mouseup'))
    expect(flush.mock.results.at(-1)?.value.move).toEqual([0, 0, 0])
  })
})
