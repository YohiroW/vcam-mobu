import type { HudState } from '../bridge/protocol'
import { useLabels } from '../ui/labels'
export type Backdrop = 'studio' | 'checker' | 'dark' | 'bright'

function Wheel({ x, y, r }: { x: number; y: number; r: number }) {
  return (
    <g transform={'translate(' + x + ' ' + y + ') scale(' + r / 40 + ' ' + r / 40 + ')'}>
      <ellipse rx="34" ry="40" fill="#131a1d" stroke="#323c3d" stroke-width="3" />
      <ellipse rx="25" ry="31" fill="url(#alloy)" stroke="#99a19b" stroke-width="2" />
      <g transform="scale(.78 1)">
        {Array.from({ length: 12 }, (_, i) => (
          <path key={i} d="M-2 -26l7 2-3 17-4 2z" fill="#293135" transform={'rotate(' + i * 30 + ')'} />
        ))}
      </g>
      <ellipse rx="6" ry="8" fill="#bdc4bd" stroke="#414749" stroke-width="2" />
    </g>
  )
}
function Coupe() {
  return (
    <g id="coupe">
      <path
        d="M-230 10l14-33 35-13 42-7 47-46q13-12 44-17 78-10 132 2l56 41 47 18 18 11 4 17-17 10-333 34-77 2z"
        fill="url(#paint)"
        stroke="#452d20"
        stroke-width="2"
      />
      <path d="M-137-42l51-48q15-11 44-13 61-5 103 1l56 40-33 6-183 18z" fill="#302f27" />
      <path d="M-123-44l42-41q12-10 32-12l-15 44z" fill="url(#glass)" />
      <path d="M-56-54l16-44q53-4 89 0l44 37z" fill="url(#glass)" />
      <path d="M-40-91l-11 29 30-3 37-32z" fill="#bfcbba" opacity=".22" />
      <path d="M63-98l48 33 18 5-43-35z" fill="#535c56" />
      <path d="M-231-9l24-14 95-15-29 18-83 17z" fill="#ffcf83" />
      <path d="M-216-25l72-12 56-8 173-16 39 4-49 10-179 21-109 12z" fill="#f8ad55" />
      <path d="M-220 0l88-12 24-11 238-24 60 4-22 9-242 26-26 14-116 9z" fill="#ab4825" />
      <path d="M-119 16l272-31 48-15 7 10-64 24-264 31z" fill="#282d2a" />
      <path d="M-40-40l-3 40 96-10 31-42 M-47 4l122-14" fill="none" stroke="#824126" stroke-width="2" />
      <path d="M49-41l17-2" stroke="#343a37" stroke-width="4" />
      <path d="M-72-49l11-8 13 1 1 8-21 3z" fill="#472d23" stroke="#d98138" stroke-width="2" />
      <path d="M-229-4l80-9-4 16-77 9z" fill="#222a2a" />
      <path d="M-224-2l32-4-2 7-32 4z M-183-7l26-3-2 6-26 4z" fill="#fff0c4" />
      <path d="M-230 15l87-8 9 8-94 11z" fill="#202726" />
      <path
        d="M-138 18q2-41 30-49 31-8 38 35 M105-4q0-37 22-45 31-7 38 30"
        fill="#1c2524"
        stroke="#ef9947"
        stroke-width="3"
      />
      <Wheel x={-103} y={8} r={36} />
      <Wheel x={137} y={-16} r={31} />
      <path d="M169-40l30-6 4 4-30 6z" fill="#ffc574" />
      <path d="M-121-21l24-4 M-10-36l35-4 M99-47l22-3" stroke="#ffd78d" stroke-width="2" />
    </g>
  )
}
export function StudioViewport({ s, backdrop }: { s: HudState; backdrop: Backdrop }) {
  const L = useLabels()
  if (backdrop !== 'studio') {
    return <div class={'backdrop ' + backdrop} aria-hidden="true" />
  }
  const { camera: c, pose: p } = s
  const [x, y, z] = p.positionCm
  const fovZoom = Math.tan(Math.atan(12 / 35)) / Math.max(0.001, Math.tan((c.fovDeg * Math.PI) / 360))
  const zoom = Math.min(12, Math.max(0.18, fovZoom))
  const heightZoom = (zoom * (c.filmWidthMm / c.filmHeightMm)) / (24 / 13.5)
  const tx = -Math.sin((p.panDeg * Math.PI) / 180) * 1800,
    ty = Math.sin((p.tiltDeg * Math.PI) / 180) * 1150
  const depth = Math.max(0.22, Math.min(6, 900 / Math.max(100, 900 - z)))
  const pan = (k: number) => 'translate(' + -x * k + ' ' + y * k + ')'
  const subjectScale = 1.16 * depth
  return (
    <svg
      class="backdrop studio"
      viewBox="0 0 1600 900"
      preserveAspectRatio="xMidYMid slice"
      aria-hidden="true"
    >
      <defs>
        <linearGradient id="hangar" x2=".85" y2="1" gradientUnits="objectBoundingBox">
          <stop stop-color="#18242b" />
          <stop offset=".48" stop-color="#435656" />
          <stop offset="1" stop-color="#1d2c34" />
        </linearGradient>
        <linearGradient id="concrete" x2="0" y2="1">
          <stop stop-color="#38484c" />
          <stop offset=".45" stop-color="#71817a" />
          <stop offset="1" stop-color="#303e40" />
        </linearGradient>
        <linearGradient id="floor" x2=".22" y2="1">
          <stop stop-color="#778683" />
          <stop offset=".19" stop-color="#4d6061" />
          <stop offset=".61" stop-color="#2e4349" />
          <stop offset="1" stop-color="#182932" />
        </linearGradient>
        <linearGradient id="light" x2="1" y2="1">
          <stop stop-color="#fff5cf" stop-opacity=".39" />
          <stop offset="1" stop-color="#fff8db" stop-opacity="0" />
        </linearGradient>
        <linearGradient id="paint" x2=".3" y2="1">
          <stop stop-color="#ffdd91" />
          <stop offset=".33" stop-color="#eeaa58" />
          <stop offset=".57" stop-color="#cd7235" />
          <stop offset=".86" stop-color="#934622" />
          <stop offset="1" stop-color="#4d3829" />
        </linearGradient>
        <linearGradient id="glass" x2=".8" y2="1">
          <stop stop-color="#93a19a" />
          <stop offset=".38" stop-color="#516569" />
          <stop offset=".57" stop-color="#27393d" />
          <stop offset="1" stop-color="#172528" />
        </linearGradient>
        <linearGradient id="alloy" x2=".7" y2="1">
          <stop stop-color="#dde1ce" />
          <stop offset=".4" stop-color="#707c7b" />
          <stop offset=".65" stop-color="#c4c9ba" />
          <stop offset="1" stop-color="#697171" />
        </linearGradient>
        <radialGradient id="pool">
          <stop stop-color="#ebe2b9" stop-opacity=".45" />
          <stop offset="1" stop-color="#e1ddb4" stop-opacity="0" />
        </radialGradient>
        <radialGradient id="shadow">
          <stop stop-color="#071013" stop-opacity=".95" />
          <stop offset=".72" stop-color="#11191a" stop-opacity=".68" />
          <stop offset="1" stop-color="#151c1c" stop-opacity="0" />
        </radialGradient>
        <radialGradient id="vignette" r=".73">
          <stop offset=".44" stop-opacity="0" />
          <stop offset="1" stop-color="#07121a" stop-opacity=".66" />
        </radialGradient>
        <pattern id="wall-seams" width="112" height="110" patternUnits="userSpaceOnUse">
          <path d="M0 0h112v110" stroke="#1d2b2e" fill="none" stroke-opacity=".35" />
          <circle cx="7" cy="8" r="1.2" fill="#334447" />
        </pattern>
      </defs>
      <rect x="-2000" y="-2000" width="5600" height="4900" fill="url(#hangar)" />
      <g
        transform={
          'translate(800 450) scale(' +
          zoom +
          ' ' +
          heightZoom +
          ') rotate(' +
          -p.rollDeg +
          ') translate(' +
          (-800 + tx) +
          ' ' +
          (-450 + ty) +
          ')'
        }
      >
        <g transform={pan(0.14)}>
          <rect x="-2500" y="-2000" width="6600" height="2528" fill="url(#concrete)" />
          <rect x="-2500" y="-2000" width="6600" height="2528" fill="url(#wall-seams)" />
          <path d="M-400-270L1020 148l-92 27L-400-106z" fill="#202f34" />
          <path d="M-220-270L1130 143l-22 11L-230-230z M320-160L1350 113l-40 13L230-146z" fill="#334549" />
          {Array.from({ length: 12 }, (_, i) => (
            <g key={i} transform={'translate(' + (i * 149 - 100) + ' 0)'}>
              <path d="M0 50l116 33v17L0 69z" fill="#eaead0" opacity=".88" />
              <path d="M0 75l109 31 362 401-128 10z" fill="url(#light)" opacity=".55" />
            </g>
          ))}
          <g transform="translate(1008 228)">
            <text class="wall-type" y="65" font-size="16">
              {L.stage}
            </text>
            <text class="wall-type" y="173" font-size="108">
              04
            </text>
            <path d="M0 187h128" stroke="#bbc5b2" opacity=".45" />
          </g>
          {[-120, 210, 538, 902, 1250, 1560].map((a) => (
            <g key={a}>
              <path d={'M' + a + ' 0h20v526h-20z'} fill="#2c3e41" opacity=".55" />
              <path d={'M' + (a + 20) + ' 0h5v526h-5z'} fill="#b7c0ac" opacity=".32" />
            </g>
          ))}
          <path d="M-500 529h2600" stroke="#c6d2c0" stroke-width="4" />
        </g>
        <g transform={pan(0.48)}>
          <rect x="-2500" y="528" width="6600" height="2600" fill="url(#floor)" />
          <ellipse cx="760" cy="589" rx="598" ry="135" fill="url(#pool)" />
          <g stroke="#acbbb2" opacity=".34" stroke-width="1">
            {Array.from({ length: 31 }, (_, i) => (
              <path key={i} d={'M' + (735 + (i - 15) * 10) + ' 528L' + (735 + (i - 15) * 630) + ' 1800'} />
            ))}
            {[532, 539, 550, 568, 596, 638, 705, 806, 961, 1200, 1600].map((a) => (
              <path key={a} d={'M-2500 ' + a + 'h6600'} />
            ))}
          </g>
          <path
            d="M229 882l346-274m455-60l-62 8 M330 925l228-197"
            fill="none"
            stroke="#d7b26e"
            stroke-width="3"
            opacity=".55"
          />
        </g>
        <g transform={'translate(825 536) ' + pan(0.96 * depth) + ' scale(' + subjectScale + ')'}>
          <ellipse cx="-6" cy="22" rx="260" ry="36" transform="rotate(-5)" fill="url(#shadow)" />
          <g transform="translate(0 61) scale(1 -.40) skewX(-9)" opacity=".12">
            <use href="#coupe" />
          </g>
          <Coupe />
          <g fill="none" stroke="#e7dab2" stroke-width="2" opacity=".66">
            <path d="M-267 47l-20 17 36-3 M212 3l33-4-12-10 M-227-30l11-9 22-3" />
          </g>
        </g>
        <g transform={pan(0.72)} fill="#b8c9bf" opacity=".66">
          <text x="546" y="626" transform="rotate(-7 546 626) skewX(-16)" font-size="16" letter-spacing="4">
            {L.subject} / 01
          </text>
          <text x="1176" y="506" font-size="12" letter-spacing="2">
            {s.transport.timecode}
          </text>
        </g>
      </g>
      <rect width="1600" height="900" fill="url(#vignette)" />
    </svg>
  )
}
