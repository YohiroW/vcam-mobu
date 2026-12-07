import { useLayoutEffect, useMemo, useRef } from 'preact/hooks'
import type { HudController } from '../bridge/controller'
import { bindDrag, StickTracker, type Point, type Side } from '../input/touchTracker'
import { useLabels } from './labels'

function Stick({
  side,
  tracker,
  wake,
  local,
}: {
  side: Side
  tracker: StickTracker
  wake: () => void
  local: boolean
}) {
  const L = useLabels()
  const ref = useRef<HTMLDivElement>(null)
  useLayoutEffect(() => {
    const el = ref.current!
    function move(p: Point, id: number) {
      const b = el.getBoundingClientRect()
      tracker.move(
        side,
        id,
        (p.x - b.left - b.width / 2) / (b.width * 0.4),
        (b.top + b.height / 2 - p.y) / (b.height * 0.4),
      )
      const [x, y] = tracker.value(side)
      el.style.setProperty('--jx', x * 26 + '%')
      el.style.setProperty('--jy', -y * 26 + '%')
    }
    return bindDrag(el, {
      start(p, id) {
        tracker.begin(side, id)
        el.classList.add('held')
        move(p, id)
        wake()
      },
      move,
      end(id) {
        tracker.end(side, id)
        el.classList.remove('held')
        el.style.setProperty('--jx', '0%')
        el.style.setProperty('--jy', '0%')
      },
    })
  }, [side, tracker, wake])
  const label = side === 'left' ? L.dolly : L.crane
  return (
    <div class={'stick-group stick-' + side}>
      <div ref={ref} class="stick-pad" data-stick={side} aria-label={label} role="img">
        <svg viewBox="0 0 100 100" aria-hidden="true">
          <circle cx="50" cy="50" r="47" />
          <circle cx="50" cy="50" r="34" stroke-dasharray="1 5" />
          <path d="M50 8v8 M50 84v8 M8 50h8 M84 50h8" />
          <path class="stick-knob" d="M50 33a17 17 0 1 1 0 34a17 17 0 1 1 0-34" />
        </svg>
      </div>
      <span>
        {label}
        {side === 'right' && local && <b>{L.local}</b>}
      </span>
    </div>
  )
}
export function DualJoysticks({ c, covered }: { c: HudController; covered: Side | '' }) {
  const session = useMemo(() => {
    let raf = 0
    const tracker = new StickTracker(transmit)
    function transmit() {
      const { flightMode, moveSpeed, lookSpeed, invertPan } = c.state.joysticks
      c.send({ type: 'joystickInput', ...tracker.vectors(invertPan), flightMode, moveSpeed, lookSpeed })
    }
    function frame() {
      raf = 0
      if (tracker.active) {
        transmit()
        raf = requestAnimationFrame(frame)
      }
    }
    function wake() {
      if (!raf) {
        raf = requestAnimationFrame(frame)
      }
    }
    return { tracker, wake, stop: () => cancelAnimationFrame(raf) }
  }, [c])
  useLayoutEffect(() => session.stop, [session])
  return (
    <div class="sticks">
      {(['left', 'right'] as const)
        .filter((side) => side !== covered)
        .map((side) => (
          <Stick
            key={side}
            side={side}
            tracker={session.tracker}
            wake={session.wake}
            local={c.state.joysticks.flightMode === 'localFlight'}
          />
        ))}
    </div>
  )
}
