export function stabilizationPercentToCutoffHz(percent: number): number {
  if (!(percent > 0)) {
    return 0
  }
  const t = (Math.max(1, Math.min(100, percent)) - 1) / 99
  return 10 * Math.pow(0.03, t)
}

export function cutoffHzToStabilizationPercent(cutoffHz: number): number {
  if (!(cutoffHz > 0)) {
    return 0
  }
  const hz = Math.min(10, Math.max(0.3, cutoffHz))
  return 1 + (99 * Math.log(hz / 10)) / Math.log(0.03)
}
