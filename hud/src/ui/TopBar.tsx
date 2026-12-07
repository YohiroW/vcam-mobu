import type { ComponentChildren } from 'preact'
import { useEffect, useRef, useState } from 'preact/hooks'
import type { HudState } from '../bridge/protocol'
import { Icon } from './Controls'
import { filmbackText, focusText, formatNumber, useLabels } from './labels'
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
  const L = useLabels()
  const { connection: c, camera, transport: t } = s
  const [expanded, setExpanded] = useState(false)
  const readouts = useRef<HTMLDivElement>(null)
  const toggle = useRef<HTMLButtonElement>(null)

  useEffect(() => {
    if (!expanded) {
      return
    }
    function outside(event: PointerEvent) {
      if (!readouts.current?.contains(event.target as Node)) {
        setExpanded(false)
      }
    }
    function escape(event: KeyboardEvent) {
      if (event.key === 'Escape') {
        if (readouts.current?.contains(document.activeElement)) {
          toggle.current?.focus()
        }
        setExpanded(false)
      }
    }
    document.addEventListener('pointerdown', outside)
    document.addEventListener('keydown', escape)
    return () => {
      document.removeEventListener('pointerdown', outside)
      document.removeEventListener('keydown', escape)
    }
  }, [expanded])

  let peers = ''
  if ((c.clientCount ?? 0) > 1) {
    peers = `${c.hasControl ? 1 : 0} ${L.operator} · ${c.viewerCount ?? 0} ${L.viewer}`
  } else if (c.controlPolicy === 'lock') {
    peers = L.lock
  } else if (c.controlPolicy === 'first-only') {
    peers = L.firstOnly
  }
  let statusKey: 'live' | 'noDcc' | 'hold' | 'idle' = 'live'
  if (!c.dccConnected) {
    statusKey = 'noDcc'
  } else if (s.modifiers.hold) {
    statusKey = 'hold'
  } else if (!c.trackingActive || !c.hasControl) {
    statusKey = 'idle'
  }
  const status = L[statusKey]
  const readings = {
    focal: formatNumber(camera.focalLengthMm) + ' mm',
    filmback: filmbackText(camera, L),
    focus: focusText(camera.focusDistanceCm, L),
    iris: 'f/' + formatNumber(camera.aperture),
  }
  function openParameter(key: Readout) {
    setExpanded(false)
    open(key)
  }
  const readoutState = expanded ? 'expanded' : 'collapsed'
  return (
    <header class="topbar">
      <div class={'readouts-slot ' + readoutState}>
        <div class={'readouts glass ' + readoutState} ref={readouts}>
          {expanded && (Object.keys(readings) as Readout[]).map((k) => (
            <button key={k} data-readout-key={k} autoFocus={k === 'focal'} onClick={() => openParameter(k)}>
              <small>{L[k]}</small>
              <strong>{readings[k]}</strong>
            </button>
          ))}
          <button
            ref={toggle}
            class="readout-toggle"
            data-readout-toggle="true"
            aria-label={expanded ? L.collapseReadouts : L.expandReadouts}
            aria-expanded={expanded}
            aria-describedby={expanded ? undefined : 'focal-summary'}
            onClick={() => setExpanded(!expanded)}
          >
            {!expanded && (
              <span id="focal-summary">
                <small>{L.focal}</small>
                <strong>{readings.focal}</strong>
              </span>
            )}
            <Icon name={expanded ? 'left' : 'right'} />
          </button>
        </div>
      </div>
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
          <b class={'signal ' + (statusKey === 'live' ? 'live' : statusKey === 'hold' ? 'clutch' : '')}>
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
      {children}
    </header>
  )
}
