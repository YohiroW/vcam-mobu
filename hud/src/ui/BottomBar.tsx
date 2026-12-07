import { useLayoutEffect, useRef, useState } from 'preact/hooks'
import type { HudController } from '../bridge/controller'
import { Icon } from './Controls'
import { frameText, useLabels } from './labels'
export function BottomBar({
  c,
  timeline,
  toggle,
}: {
  c: HudController
  timeline: boolean
  toggle: () => void
}) {
  const L = useLabels()
  const { pose, modifiers: m, transport: t } = c.state
  const gesture = useRef<{ time: number; locked: boolean; id: number | string } | null>(null)
  const [flash, setFlash] = useState(false)
  const timer = useRef<number>()
  function hold(on: boolean, locked: boolean) {
    c.local({ modifiers: { hold: on, holdLocked: locked } })
    c.send({ type: 'setModifiers', hold: on })
  }
  function begin(id: number | string) {
    if (!gesture.current) {
      gesture.current = { time: performance.now(), locked: c.state.modifiers.holdLocked, id }
      hold(true, c.state.modifiers.holdLocked)
    }
  }
  function end(cancelled: boolean, id?: number | string) {
    const press = gesture.current
    if (!press || (id !== undefined && press.id !== id)) {
      return
    }
    gesture.current = null
    const locked = cancelled ? press.locked : performance.now() - press.time < 260 && !press.locked
    hold(locked, locked)
  }
  useLayoutEffect(() => {
    const cancel = () => end(true)
    const visibility = () => {
      if (document.hidden) {
        cancel()
      }
    }
    window.addEventListener('blur', cancel)
    window.addEventListener('pagehide', cancel)
    document.addEventListener('visibilitychange', visibility)
    return () => {
      window.removeEventListener('blur', cancel)
      window.removeEventListener('pagehide', cancel)
      document.removeEventListener('visibilitychange', visibility)
      clearTimeout(timer.current)
      cancel()
    }
  }, [c])
  return (
    <footer class="bottom">
      <div class="pose glass">
        {(['pan', 'tilt', 'roll'] as const).map((k) => (
          <div key={k}>
            <small>{L[k]}</small>
            <strong>{pose[k === 'pan' ? 'panDeg' : k === 'tilt' ? 'tiltDeg' : 'rollDeg'].toFixed(1)}°</strong>
          </div>
        ))}
        {m.killRoll && <em>{L.lock}</em>}
      </div>
      <button
        class={'timeline-pill glass ' + (timeline ? 'selected' : '')}
        aria-expanded={timeline}
        onClick={toggle}
      >
        <Icon name="timeline" />
        <span>
          <small>{L.timeline}</small>
          <b>
            {L.framePrefix} {frameText(t.currentFrame)} / {frameText(t.stopFrame)}
          </b>
        </span>
      </button>
      <div class="actions glass">
        <button
          class={'hold ' + (m.hold ? 'clutched' : '')}
          data-action="hold"
          aria-pressed={m.hold}
          onPointerDown={(e) => {
            if (e.button === 0) {
              e.currentTarget.setPointerCapture(e.pointerId)
              begin(e.pointerId)
            }
          }}
          onPointerUp={(e) => end(false, e.pointerId)}
          onPointerCancel={(e) => end(true, e.pointerId)}
          onLostPointerCapture={(e) => end(true, e.pointerId)}
          onBlur={() => {
            if (typeof gesture.current?.id === 'string') {
              end(true)
            }
          }}
          onKeyDown={(e) => {
            if ([' ', 'Enter'].includes(e.key)) {
              e.preventDefault()
              if (!e.repeat) {
                begin(e.key)
              }
            }
          }}
          onKeyUp={(e) => {
            if ([' ', 'Enter'].includes(e.key)) {
              e.preventDefault()
              end(false, e.key)
            }
          }}
        >
          <Icon name="hold" />
          {m.holdLocked ? L.holdLock : L.hold}
        </button>
        <button
          class={flash ? 'zero-flash' : ''}
          data-action="zero"
          onClick={() => {
            c.send({ type: 'setModifiers', zeroOut: true })
            setFlash(true)
            clearTimeout(timer.current)
            timer.current = window.setTimeout(() => setFlash(false), 260)
          }}
        >
          <Icon name="zero" />
          {L.zero}
        </button>
        <button
          class={m.killRoll ? 'clutched' : ''}
          data-action="kill-roll"
          aria-pressed={m.killRoll}
          onClick={() => c.send({ type: 'setModifiers', killRoll: !m.killRoll })}
        >
          <Icon name="kill" />
          {L.killRoll}
        </button>
        <button
          class="sticks-toggle"
          data-action="sticks"
          aria-pressed={c.state.joysticks.visible}
          onClick={() => c.local({ joysticks: { visible: !c.state.joysticks.visible } })}
        >
          {L.sticks}
        </button>
        <div class="bm-step">
          <button
            aria-label={L.prev + ' ' + L.bookmark}
            disabled={!c.state.bookmarks.length}
            onClick={() => c.send({ type: 'bookmarkAction', action: 'step', delta: -1 })}
          >
            <Icon name="left" />
          </button>
          {L.bm}
          <button
            aria-label={L.next + ' ' + L.bookmark}
            disabled={!c.state.bookmarks.length}
            onClick={() => c.send({ type: 'bookmarkAction', action: 'step', delta: 1 })}
          >
            <Icon name="right" />
          </button>
        </div>
      </div>
    </footer>
  )
}
