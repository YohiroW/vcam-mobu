import { useEffect, useRef, useState } from 'preact/hooks'
import type { HudController } from '../bridge/controller'
import { Icon, Select, Toggle } from '../ui/Controls'
import { L } from '../ui/labels'
import type { Backdrop } from './StudioViewport'
export type Device = 'full' | 'phone' | 'tablet'
export function MockBar({
  c,
  device,
  setDevice,
  backdrop,
  setBackdrop,
  onOpen,
}: {
  c: HudController
  device: Device
  setDevice: (d: Device) => void
  backdrop: Backdrop
  setBackdrop: (b: Backdrop) => void
  onOpen: () => void
}) {
  const [open, setOpen] = useState(false),
    [inspector, inspect] = useState(false)
  const mock = c.mock!
  const root = useRef<HTMLElement>(null)
  useEffect(() => {
    if (!open) {
      return
    }
    function outside(e: PointerEvent) {
      if (!root.current?.contains(e.target as Node)) {
        setOpen(false)
      }
    }
    document.addEventListener('pointerdown', outside)
    return () => document.removeEventListener('pointerdown', outside)
  }, [open])
  return (
    <aside ref={root} class={'mock-bar ' + (open ? 'open' : '')}>
      <button
        class="mock-trigger"
        aria-label={L.simulator}
        aria-expanded={open}
        onClick={() => {
          if (!open) {
            onOpen()
          }
          setOpen(!open)
        }}
      >
        <Icon name="mock" />
        {L.mock}
        <span>{open ? '▴' : '▾'}</span>
      </button>
      {open && (
        <div class="mock-sheet">
          <Select
            label={L.viewport}
            value={device}
            options={[
              ['full', L.full],
              ['phone', L.phone + ' · 844 × 390'],
              ['tablet', L.tablet + ' · 1194 × 834'],
            ]}
            onChange={setDevice}
          />
          <Select
            label={L.backdrop}
            value={backdrop}
            options={[
              ['studio', L.studio],
              ['checker', L.checker],
              ['dark', L.dark],
              ['bright', L.bright],
            ]}
            onChange={setBackdrop}
          />
          <Toggle
            label={L.connected}
            checked={c.state.connection.dccConnected}
            onChange={() => mock.connect(!c.state.connection.dccConnected)}
          />
          <Toggle
            label={L.sway}
            checked={mock.sway}
            onChange={() => {
              mock.sway = !mock.sway
              mock.patch({})
            }}
          />
          <Toggle label={L.inspector} checked={inspector} onChange={() => inspect(!inspector)} />
          {inspector && (
            <div class="inspector" aria-label={L.inspector}>
              {c.history.map((raw, i) => (
                <code key={i}>{raw}</code>
              ))}
            </div>
          )}
          <button
            class="text-button"
            onClick={() => {
              setDevice('full')
              setBackdrop('studio')
              mock.reset()
            }}
          >
            {L.reset}
          </button>
        </div>
      )}
    </aside>
  )
}
