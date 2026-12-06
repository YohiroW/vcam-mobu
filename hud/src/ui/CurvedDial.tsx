import { useLayoutEffect, useRef, useState } from 'preact/hooks'
import { bindDrag, type Point, type Side } from '../input/touchTracker'
import { fineValue, snapPreset } from '../input/dial'
import type { DialTarget } from './dialTargets'
import { L } from './labels'

const angleAt = (t: number) => -62 + 124 * t
function point(radius: number, angle: number) {
  const a = (angle * Math.PI) / 180
  return [-14 + radius * Math.cos(a), 90 + radius * Math.sin(a)]
}
function arc(radius: number) {
  return (
    'M' +
    point(radius, -62).join(' ') +
    ' A ' +
    radius +
    ' ' +
    radius +
    ' 0 0 1 ' +
    point(radius, 62).join(' ')
  )
}
export function CurvedDial({ side, target }: { side: Side; target: DialTarget }) {
  const svg = useRef<SVGSVGElement>(null)
  const live = useRef(target)
  live.current = target
  const [drag, setDrag] = useState<number | null>(null)
  useLayoutEffect(() => {
    const el = svg.current!
    let ring: 'inner' | 'outer'
    let startY = 0,
      startValue = 0,
      last = NaN
    function coordinates(p: Point) {
      const b = el.getBoundingClientRect()
      const x = ((p.x - b.left) / b.width) * 104
      return { x: side === 'left' ? x : 104 - x, y: ((p.y - b.top) / b.height) * 180 }
    }
    function update(p: Point) {
      const { x, y } = coordinates(p)
      const t = live.current
      const fraction = ((Math.atan2(y - 90, x + 14) * 180) / Math.PI + 62) / 124
      const value =
        ring === 'outer'
          ? snapPreset(t.stops, fraction)
          : fineValue(startValue, startY - y, t.min, t.max, t.gain, t.step)
      setDrag(value)
      if (value !== last) {
        last = value
        t.change(value)
      }
    }
    return bindDrag(el, {
      start(p) {
        const { x, y } = coordinates(p)
        ring = Math.hypot(x + 14, y - 90) >= 78 ? 'outer' : 'inner'
        startY = y
        startValue = live.current.value
        last = startValue
        update(p)
      },
      move: update,
      end() {
        setDrag(null)
      },
    })
  }, [side, target.label])
  const value = drag ?? target.value
  const nearest = target.stops.reduce((best, n) => (Math.abs(n - value) < Math.abs(best - value) ? n : best))
  const mirrored = side === 'right'
  const wheelPhase = ((value / target.step) * 0.7) % 20
  return (
    <div class={'dial dial-' + side}>
      <svg
        ref={svg}
        viewBox="0 0 104 180"
        role="slider"
        tabIndex={0}
        aria-label={(mirrored ? L.rightDial : L.leftDial) + ' · ' + target.label}
        aria-valuemin={target.min}
        aria-valuemax={target.max}
        aria-valuenow={value}
        aria-valuetext={target.format(value)}
        onKeyDown={(e) => {
          if (['ArrowUp', 'ArrowRight', 'ArrowDown', 'ArrowLeft'].includes(e.key)) {
            e.preventDefault()
            target.change(
              fineValue(
                value,
                ['ArrowUp', 'ArrowRight'].includes(e.key) ? 1 : -1,
                target.min,
                target.max,
                target.step,
                target.step,
              ),
            )
          }
        }}
      >
        <g transform={mirrored ? 'translate(104 0) scale(-1 1)' : undefined}>
          <path d={arc(83)} fill="none" class="dial-face" stroke-width="39" />
          <path d={arc(103)} class="dial-edge" />
          <path d={arc(77)} class="dial-edge" />
          <path d={arc(60)} fill="none" class="dial-face" stroke-width="26" />
          {Array.from({ length: 30 }, (_, i) => {
            const angle = -80 + i * 5 + wheelPhase
            if (angle < -62 || angle > 62) {
              return null
            }
            const [x1, y1] = point(i % 4 === 0 ? 49 : 55, angle),
              [x2, y2] = point(64, angle)
            return (
              <line key={i} {...{ x1, y1, x2, y2 }} class={'dial-tick ' + (i % 4 === 0 ? 'major' : '')} />
            )
          })}
          {target.stops.map((n, i) => {
            const a = angleAt(i / (target.stops.length - 1))
            const [x, y] = point(87, a)
            const [x1, y1] = point(97, a),
              [x2, y2] = point(102, a)
            return (
              <g key={n} class={n === nearest ? 'selected' : ''}>
                <line {...{ x1, y1, x2, y2 }} stroke="currentColor" stroke-width="2" />
                <text
                  transform={'translate(' + x + ' ' + y + ')' + (mirrored ? ' scale(-1 1)' : '')}
                  text-anchor="middle"
                  dominant-baseline="central"
                >
                  {target.label === L.focus ? n / 100 : n}
                </text>
              </g>
            )
          })}
          <path d="M 34 86 L 42 90 L 34 94 Z" fill="var(--cyan)" />
        </g>
      </svg>
      <span class="dial-caption">{target.label}</span>
      {drag !== null && <output class="dial-badge">{target.format(drag)}</output>}
    </div>
  )
}
