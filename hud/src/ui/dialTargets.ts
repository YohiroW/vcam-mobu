import type { HudController } from '../bridge/controller'
import { focusText, formatNumber, L } from './labels'
export type Binding = 'focal' | 'focus' | 'iris' | 'speed'
const targets = {
  focal: {
    label: L.focal,
    min: 10,
    max: 300,
    step: 0.1,
    gain: 0.18,
    stops: [18, 24, 35, 50, 85, 135],
    format: (n: number) => formatNumber(n) + ' mm',
  },
  focus: {
    label: L.focus,
    min: 20,
    max: 5000,
    step: 1,
    gain: 2,
    stops: [50, 100, 250, 500, 1000, 5000],
    format: focusText,
  },
  iris: {
    label: L.iris,
    min: 1.4,
    max: 22,
    step: 0.1,
    gain: 0.025,
    stops: [1.4, 2, 2.8, 4, 5.6, 8, 11, 16, 22],
    format: (n: number) => 'f/' + formatNumber(n),
  },
  speed: {
    label: L.speed,
    min: 0.1,
    max: 5,
    step: 0.1,
    gain: 0.01,
    stops: [0.1, 0.5, 1, 2, 3, 5],
    format: (n: number) => formatNumber(n) + '×',
  },
}
export function dialTarget(c: HudController, binding: Binding) {
  const s = c.state
  const values = {
    focal: s.camera.focalLengthMm,
    focus: s.camera.focusDistanceCm,
    iris: s.camera.aperture,
    speed: s.joysticks.moveSpeed,
  }
  function change(n: number) {
    if (binding === 'speed') {
      c.local({ joysticks: { moveSpeed: n } })
      return
    }
    const key = { focal: 'focalLengthMm', focus: 'focusDistanceCm', iris: 'aperture' }[binding]
    c.send({ type: 'setCameraParams', [key]: n })
  }
  return { ...targets[binding], value: values[binding], change }
}
export type DialTarget = ReturnType<typeof dialTarget>
