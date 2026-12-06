import type { ComponentChildren } from 'preact'
import type { HudState } from '../bridge/protocol'
import { Icon } from './Controls'
import { focusText, formatNumber, L } from './labels'
export type Readout = 'focal' | 'filmback' | 'focus' | 'iris'
export function TopBar({
  s,
  open,
  takes,
  hide,
  children,
}: {
  s: HudState
  open: (key: Readout) => void
  takes: () => void
  hide: () => void
  children?: ComponentChildren
}) {
  const { connection: c, camera, transport: t } = s
  let status: string = L.live
  if (!c.dccConnected) {
    status = L.noDcc
  } else if (s.modifiers.hold) {
    status = L.hold
  } else if (!c.trackingActive || !c.hasControl) {
    status = L.idle
  }
  const readings = {
    focal: formatNumber(camera.focalLengthMm) + ' mm',
    filmback: camera.filmbackName,
    focus: focusText(camera.focusDistanceCm),
    iris: 'f/' + formatNumber(camera.aperture),
  }
  return (
    <header class="topbar">
      <div class="readouts glass">
        <div class="monitor-mark" title={L.monitor}>
          <Icon name="aperture" />
        </div>
        {(Object.keys(readings) as Readout[]).map((k) => (
          <button key={k} onClick={() => open(k)}>
            <small>{L[k]}</small>
            <strong>{readings[k]}</strong>
          </button>
        ))}
      </div>
      {children}
      <div class="status glass">
        <div class="clock">
          <small>{L.timecode}</small>
          <time>{t.timecode}</time>
        </div>
        <button class="take-pill" onClick={takes}>
          {t.takeName}
        </button>
        {t.isRecording && <b class="rec-tally">{L.rec}</b>}
        <div class="stream">
          <b class={'signal ' + (status === L.live ? 'live' : status === L.hold ? 'clutch' : '')}>
            <i />
            {status}
          </b>
          <small>
            {formatNumber(c.streamFps)} {L.fps}
          </small>
        </div>
        <button class="icon-button eye" onClick={hide} aria-label={L.hide}>
          <Icon name="eye" />
        </button>
      </div>
    </header>
  )
}
