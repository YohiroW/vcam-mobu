import type { HudState } from '../bridge/protocol'
export function ViewfinderOverlay({
  width: w,
  height: h,
  v,
  recording,
}: {
  width: number
  height: number
  v: HudState['viewfinder']
  recording: boolean
}) {
  const parts = v.matteAspect.split(':').map(Number)
  const aspect = v.matteAspect === 'off' ? w / h : parts[0] / parts[1]
  const fw = Math.min(w, h * aspect),
    fh = Math.min(h, w / aspect)
  const x = (w - fw) / 2,
    y = (h - fh) / 2,
    cx = w / 2,
    cy = h / 2
  const frac = v.guide === 'golden' ? 0.381966 : 1 / 3
  return (
    <svg class="viewfinder" viewBox={'0 0 ' + w + ' ' + h} aria-hidden="true">
      {v.matteAspect !== 'off' && (
        <path
          fill="black"
          fill-opacity={v.matteOpacity}
          fill-rule="evenodd"
          d={'M0 0h' + w + 'v' + h + 'H0z M' + x + ' ' + y + 'h' + fw + 'v' + fh + 'H' + x + 'z'}
        />
      )}
      <g class="guide-lines">
        {(v.guide === 'thirds' || v.guide === 'golden') &&
          [frac, 1 - frac].map((f) => (
            <g key={f}>
              <line x1={x + fw * f} x2={x + fw * f} y1={y} y2={y + fh} />
              <line x1={x} x2={x + fw} y1={y + fh * f} y2={y + fh * f} />
            </g>
          ))}
        {v.guide === 'safe' &&
          [0.9, 0.8].map((f) => (
            <rect
              key={f}
              x={cx - (fw * f) / 2}
              y={cy - (fh * f) / 2}
              width={fw * f}
              height={fh * f}
              stroke-dasharray={f === 0.8 ? '5 4' : undefined}
            />
          ))}
        {v.guide === 'crosshair' && (
          <path d={'M' + cx + ' ' + y + 'v' + fh + ' M' + x + ' ' + cy + 'h' + fw} />
        )}
      </g>
      <g transform={'translate(' + cx + ' ' + cy + ')'} class="reticle">
        {v.reticle === 'cross' && <path d="M-14 0h10 M4 0h10 M0 -14v10 M0 4v10" />}
        {v.reticle === 'dot' && <circle r="2" fill="white" />}
        {v.reticle === 'brackets' && (
          <path d="M-24 -8v-5h8 M16 -13h8v5 M24 8v5h-8 M-16 13h-8v-5 M-2 0h4 M0 -2v4" />
        )}
      </g>
      {recording &&
        v.tallyBorder &&
        [
          [3, 3, 0],
          [w - 3, 3, 90],
          [w - 3, h - 3, 180],
          [3, h - 3, 270],
        ].map(([tx, ty, rot]) => (
          <path
            key={rot}
            class="tally-corner"
            transform={'translate(' + tx + ' ' + ty + ') rotate(' + rot + ')'}
            d="M0 32V0h32"
          />
        ))}
    </svg>
  )
}
