import type { ComponentChildren } from 'preact'
import type { HudState } from '../bridge/protocol'
import { Icon } from './Controls'
import { filmbackText, focusText, formatNumber, L } from './labels'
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
  let peers = ''
  if ((c.clientCount ?? 0) > 1) {
    peers = `${c.hasControl ? 1 : 0} ${L.operator} · ${c.viewerCount ?? 0} ${L.viewer}`
  } else if (c.controlPolicy === 'lock') {
    peers = L.lock
  } else if (c.controlPolicy === 'first-only') {
    peers = L.firstOnly
  }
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
    filmback: filmbackText(camera),
    focus: focusText(camera.focusDistanceCm),
    iris: 'f/' + formatNumber(camera.aperture),
  }
  return (
    <header class="topbar">
      <div class="readouts glass">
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
          {peers ? <span class="peers">{peers}</span> : <small>{L.timecode}</small>}
          <time aria-label={L.timecode}>{t.timecode}</time>
        </div>
        <button class="take-pill" onClick={takes}>
          {t.takeName || L.takes}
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
