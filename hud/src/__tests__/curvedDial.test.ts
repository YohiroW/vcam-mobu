import { expect, it } from 'vitest'
import { fineValue, snapPreset } from '../input/dial'
import { dialTarget } from '../ui/dialTargets'
import { HudController } from '../bridge/controller'

it('snaps coarse travel to evenly spaced stops including both ends', () => {
  const stops = [18, 24, 35, 50, 85, 135]
  expect([-1, 0, 0.19, 0.41, 0.6, 0.81, 1, 3].map((t) => snapPreset(stops, t))).toEqual([
    18, 18, 24, 35, 50, 85, 135, 135,
  ])
})
it('accumulates sub-step travel against the drag origin and clamps both limits', () => {
  expect([0, 1, 2, 3, 4, 5].map((p) => fineValue(35, p, 10, 300, 0.02, 0.1))).toEqual([
    35, 35, 35, 35.1, 35.1, 35.1,
  ])
  expect(fineValue(35, -9000, 10, 300, 0.25, 0.1)).toBe(10)
  expect(fineValue(35, 9000, 10, 300, 0.25, 0.1)).toBe(300)
  expect(fineValue(2.8, -4, 1.4, 22, 0.025, 0.1)).toBe(2.7)
})
it('routes dial bindings in their native units', () => {
  const c = new HudController({ location: { search: '' } } as Window)
  dialTarget(c, 'focus').change(85)
  dialTarget(c, 'iris').change(4)
  dialTarget(c, 'focal').change(50)
  dialTarget(c, 'speed').change(2.5)
  expect(c.state.camera).toMatchObject({ focusDistanceCm: 85, aperture: 4, focalLengthMm: 50 })
  expect(c.state.joysticks.moveSpeed).toBe(2.5)
  c.dispose()
})
