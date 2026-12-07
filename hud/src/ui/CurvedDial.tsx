import { useLayoutEffect, useRef, useState } from 'preact/hooks'
import { bindDrag, type Point, type Side } from '../input/touchTracker'
import { fineValue, snapPreset } from '../input/dial'
import type { DialTarget } from './dialTargets'
import { useLabels } from './labels'

type Ring = 'inner' | 'outer'
const width = 124
const height = 240
const cx = -90
const cy = height / 2
const stopAngle = 31
const rimAngle = 33
const dividerRadius = 163

function point(radius: number, angle: number) {
  const a = (angle * Math.PI) / 180
  return [cx + radius * Math.cos(a), cy + radius * Math.sin(a)]
}

function arc(radius: number) {
  const start = point(radius, -rimAngle).join(' ')
  const end = point(radius, rimAngle).join(' ')
  return `M ${start} A ${radius} ${radius} 0 0 1 ${end}`
}

export function CurvedDial({ side, target }: { side: Side; target: DialTarget }) {
  const L = useLabels()
  const svg = useRef<SVGSVGElement>(null)
  const live = useRef(target)
  live.current = target
  const [drag, setDrag] = useState<{ value: number; ring: Ring } | null>(null)
  useLayoutEffect(() => {
    const el = svg.current!
    let ring: Ring
    let startY = 0,
      startValue = 0,
      last = NaN
    function coordinates(p: Point) {
      const b = el.getBoundingClientRect()
      const x = ((p.x - b.left) / b.width) * width
      return { x: side === 'left' ? x : width - x, y: ((p.y - b.top) / b.height) * height }
    }
    function update(p: Point) {
      const { x, y } = coordinates(p)
      const t = live.current
      let value: number
      if (ring === 'outer') {
        const angle = (Math.atan2(y - cy, x - cx) * 180) / Math.PI
        value = snapPreset(t.stops, (angle + stopAngle) / (2 * stopAngle))
      } else {
        // Keep the original 180-unit fine travel per full-height sweep.
        value = fineValue(startValue, (startY - y) * (180 / height), t.min, t.max, t.gain, t.step)
      }
      setDrag({ value, ring })
      if (value !== last) {
        last = value
        t.change(value)
      }
    }
    return bindDrag(el, {
      start(p) {
        const { x, y } = coordinates(p)
        ring = Math.hypot(x - cx, y - cy) >= dividerRadius ? 'outer' : 'inner'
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
  }, [side, target.binding])
  const value = drag?.value ?? target.value
  const nearest = target.stops.reduce((best, n) => (Math.abs(n - value) < Math.abs(best - value) ? n : best))
  const mirrored = side === 'right'
  const wheelPhase = ((value / target.step) * 0.7) % 10
  return (
    <div class={'dial dial-' + side} data-active-ring={drag?.ring}>
      <svg
        ref={svg}
        viewBox={`0 0 ${width} ${height}`}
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
        <g transform={mirrored ? `translate(${width} 0) scale(-1 1)` : undefined}>
          <g class="dial-inner">
            <path d={arc(137)} class="dial-face" />
            <path d={arc(114)} class="dial-edge" />
            <path d={arc(160)} class="dial-edge" />
            {Array.from({ length: 39 }, (_, i) => {
              const angle = -43 + i * 2 + wheelPhase
              if (Math.abs(angle) > rimAngle) {
                return null
              }
              const major = i % 5 === 0
              const [x1, y1] = point(major ? 119 : 132, angle)
              const [x2, y2] = point(155, angle)
              return <line key={i} {...{ x1, y1, x2, y2 }} class={major ? 'dial-tick major' : 'dial-tick'} />
            })}
            <path class="dial-index" d="M 12 115 L 22 120 L 12 125 Z" />
          </g>
          <g class="dial-outer">
            <path d={arc(189)} class="dial-face" />
            <path d={arc(166)} class="dial-edge" />
            <path d={arc(212)} class="dial-edge" />
            {target.stops.map((n, i) => {
              const angle = -stopAngle + (2 * stopAngle * i) / (target.stops.length - 1)
              const [x, y] = point(188, angle)
              const [x1, y1] = point(203, angle)
              const [x2, y2] = point(210, angle)
              const [pipX, pipY] = point(171, angle)
              return (
                <g key={n} class={n === nearest ? 'dial-stop selected' : 'dial-stop'}>
                  <line {...{ x1, y1, x2, y2 }} stroke="currentColor" stroke-width="2.5" />
                  <text
                    transform={`translate(${x} ${y})` + (mirrored ? ' scale(-1 1)' : '')}
                    text-anchor="middle"
                    dominant-baseline="central"
                  >
                    {target.binding === 'focus' ? n / 100 : n}
                  </text>
                  {n === nearest && <circle cx={pipX} cy={pipY} r="2" fill="currentColor" />}
                </g>
              )
            })}
          </g>
        </g>
      </svg>
      <span class="dial-caption">{target.label}</span>
      {drag && (
        <output class="dial-badge">
          <span>{drag.ring === 'inner' ? L.fineMode : L.presetMode}</span>
          <strong>{target.format(drag.value)}</strong>
        </output>
      )}
    </div>
  )
}
