export const clamp = (v: number, min: number, max: number) => Math.min(max, Math.max(min, v))
export function snapPreset(stops: readonly number[], fraction: number) {
  return stops[Math.round(clamp(fraction, 0, 1) * (stops.length - 1))]
}
export function fineValue(
  start: number,
  travel: number,
  min: number,
  max: number,
  unitsPerPixel: number,
  step: number,
) {
  const raw = start + travel * unitsPerPixel
  return clamp(Number((Math.round(raw / step) * step).toFixed(4)), min, max)
}
