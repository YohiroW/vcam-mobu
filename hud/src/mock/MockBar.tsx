import { useEffect, useRef, useState } from 'preact/hooks'
import type { HudController } from '../bridge/controller'
import { Icon, Select, Toggle, UiScaleControl } from '../ui/Controls'
import { useLabels } from '../ui/labels'
import type { Backdrop } from './StudioViewport'
export const devicePresets = {
  tablet43: { labelKey: 'tablet43', width: 1024, height: 768 },
  tabletWide: { labelKey: 'tabletWide', width: 1194, height: 834 },
  desktop: { labelKey: 'desktop', width: 1280, height: 720 },
  phone: { labelKey: 'phone', width: 869, height: 425 },
} as const
export type Device = 'full' | keyof typeof devicePresets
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
  const L = useLabels()
  const viewportOptions: [Device, string][] = [['full', L.full]]
  for (const preset of Object.keys(devicePresets) as (keyof typeof devicePresets)[]) {
    const { labelKey, width, height } = devicePresets[preset]
    viewportOptions.push([preset, `${L[labelKey]} · ${width} × ${height}`])
  }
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
            options={viewportOptions}
            onChange={setDevice}
          />
          <UiScaleControl value={c.state.viewfinder.uiScale} onChange={c.setUiScale} />
          <Select
            label={L.language}
            dataControl="mock-language"
            value={c.state.viewfinder.language ?? 'auto'}
            options={[
              ['auto', L.langAuto],
              ['zh-CN', L.langZh],
              ['en', L.langEn],
            ]}
            onChange={c.setLanguage}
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
