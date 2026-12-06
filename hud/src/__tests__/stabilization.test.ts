import { expect, it } from 'vitest'
import {
  stabilizationPercentToCutoffHz as hz,
  cutoffHzToStabilizationPercent as percent,
} from '../bridge/stabilization'

it('represents OFF exactly in both directions', () => {
  for (const n of [0, -1, -Infinity, NaN]) {
    expect(hz(n)).toBe(0)
    expect(percent(n)).toBe(0)
  }
})
it('clamps endpoints separately from the OFF sentinel', () => {
  expect(hz(0.5)).toBe(10)
  expect(hz(1)).toBe(10)
  expect(hz(100)).toBeCloseTo(0.3, 12)
  expect(hz(Infinity)).toBeCloseTo(0.3, 12)
  expect(percent(0.01)).toBe(100)
  expect(percent(Infinity)).toBe(1)
})
it('uses equal logarithmic increments with round-trip accuracy', () => {
  const ratio = hz(2) / hz(1)
  for (let p = 1; p < 100; p += 0.25) {
    expect(hz(p + 0.25)).toBeLessThan(hz(p))
    expect(hz(p + 0.25) / hz(p)).toBeCloseTo(Math.pow(ratio, 0.25), 10)
    expect(percent(hz(p))).toBeCloseTo(p, 10)
  }
})
