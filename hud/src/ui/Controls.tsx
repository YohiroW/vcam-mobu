import type { ComponentChildren } from 'preact'
import { useLabels } from './labels'

const paths = {
  lens: 'M12 2a10 10 0 1 1 0 20 10 10 0 1 1 0-20z M12 6a6 6 0 1 1 0 12 6 6 0 1 1 0-12z M10 10l4 4',
  camera: 'M3 7h12v11H3z M15 11l6-3v9l-6-3 M6 7l2-3h4l2 3',
  viewfinder: 'M3 9V4h5 M16 4h5v5 M21 15v5h-5 M8 20H3v-5 M9 12h6 M12 9v6',
  scale: 'M4 20L20 4 M13 4h7v7 M4 13v7h7',
  joysticks: 'M12 4a3 3 0 1 1 0 6 3 3 0 1 1 0-6z M12 10v6 M6 14l-3 5v1h18v-1l-3-5',
  bookmarks: 'M6 3h12v18l-6-4-6 4z',
  takes: 'M3 9h18v11H3z M3 9l-1-5 18-3 1 5z M7 3l3 4 M14 2l3 4',
  eye: 'M2 12s3.6-7 10-7 10 7 10 7-3.6 7-10 7S2 12 2 12z M12 9a3 3 0 1 1 0 6 3 3 0 1 1 0-6z',
  timeline: 'M3 6h18 M3 12h18 M3 18h18 M7 4v4 M16 10v4 M11 16v4',
  zero: 'M3 8a9 9 0 1 1 0 8 M3 3v5h5 M12 8v5l3 2',
  hold: 'M8 5v14 M16 5v14',
  kill: 'M2 12h5l3-5 4 10 3-5h5',
  left: 'M14 5l-7 7 7 7',
  right: 'M10 5l7 7-7 7',
  close: 'M6 6l12 12 M18 6L6 18',
  play: 'M7 4l13 8-13 8z',
  back: 'M16 5l-9 7 9 7z M5 5v14',
  forward: 'M8 5l9 7-9 7z M19 5v14',
  start: 'M18 5l-9 7 9 7z M5 4v16',
  end: 'M6 5l9 7-9 7z M19 4v16',
  loop: 'M4 10V8a3 3 0 0 1 3-3h12l-3-3 M20 14v2a3 3 0 0 1-3 3H5l3 3 M16 8l3-3 M8 16l-3 3',
  trash: 'M3 6h18 M9 6V3h6v3 M6 6l1 15h10l1-15 M10 10v6 M14 10v6',
  mock: 'M3 4h18v13H3z M8 21h8 M12 17v4',
  settings: 'M10 2h4l.7 2.7 2 .9 2.4-.9 2 3.5-1.9 1.9.2 2-.2 1.9 1.9 1.9-2 3.5-2.4-.9-2 .9L14 22h-4l-.7-2.7-2-.9-2.4.9-2-3.5 1.9-1.9-.2-1.9.2-2-1.9-1.9 2-3.5 2.4.9 2-.9z M16 12a4 4 0 1 1-8 0 4 4 0 0 1 8 0z',
} as const
export type IconName = keyof typeof paths
export function Icon({ name }: { name: IconName }) {
  return (
    <svg
      class="icon"
      viewBox="0 0 24 24"
      fill="none"
      stroke="currentColor"
      stroke-width="1.6"
      stroke-linecap="round"
      stroke-linejoin="round"
      aria-hidden="true"
    >
      <path d={paths[name]} />
    </svg>
  )
}
export function Slider({
  label,
  value,
  min,
  max,
  step = 1,
  display,
  onChange,
}: {
  label: string
  value: number
  min: number
  max: number
  step?: number
  display: string
  onChange: (n: number) => void
}) {
  return (
    <label class="slider">
      <span>
        {label}
        <output>{display}</output>
      </span>
      <input
        type="range"
        {...{ min, max, step, value }}
        aria-label={label}
        onInput={(e) => onChange(e.currentTarget.valueAsNumber)}
      />
    </label>
  )
}
export function UiScaleControl({ value, onChange }: { value: number; onChange: (scale: number) => void }) {
  const L = useLabels()
  const readout = value.toFixed(2) + '×'
  return (
    <div class="ui-scale-control" role="group" aria-label={L.uiScale} data-control="ui-scale">
      <div class="data-line">
        {L.uiScale}
        <b>{readout}</b>
      </div>
      <div class="scale-stepper">
        <button
          data-action="scale-down"
          aria-label={L.decreaseScale}
          disabled={value <= 0.75}
          onClick={() => onChange(value - 0.05)}
        >
          −
        </button>
        <output>{readout}</output>
        <button
          data-action="scale-up"
          aria-label={L.increaseScale}
          disabled={value >= 1.5}
          onClick={() => onChange(value + 0.05)}
        >
          +
        </button>
      </div>
      <div class="presets">
        {[0.85, 1, 1.2, 1.35, 1.5].map((scale) => (
          <button
            key={scale}
            class={value === scale ? 'selected' : ''}
            aria-pressed={value === scale}
            onClick={() => onChange(scale)}
          >
            {scale === 1 ? '1.0' : scale}×
          </button>
        ))}
      </div>
    </div>
  )
}

export function Toggle({
  label,
  checked,
  onChange,
}: {
  label: string
  checked: boolean
  onChange: () => void
}) {
  return (
    <button type="button" role="switch" aria-checked={checked} class="switch" onClick={onChange}>
      {label}
      <i />
    </button>
  )
}
export function Select<T extends string>({
  label,
  value,
  options,
  onChange,
  dataControl,
}: {
  label: string
  value: T
  options: readonly (readonly [T, string])[]
  onChange: (n: T) => void
  dataControl?: string
}) {
  return (
    <label class="select">
      <span>{label}</span>
      <select
        data-control={dataControl}
        value={value}
        onChange={(e) => onChange(e.currentTarget.value as T)}
      >
        {options.map(([key, name]) => (
          <option key={key} value={key}>
            {name}
          </option>
        ))}
      </select>
    </label>
  )
}
export function Panel({
  title,
  side,
  tab,
  close,
  children,
}: {
  title: string
  side: string
  tab?: string
  close: () => void
  children: ComponentChildren
}) {
  const L = useLabels()
  return (
    <section class={'panel ' + side} aria-label={title} data-panel-tab={tab}>
      <header>
        <h2>{title}</h2>
        <button aria-label={L.close} onClick={close}>
          <Icon name="close" />
        </button>
      </header>
      <div key={tab ?? title} class="panel-scroll">
        {children}
      </div>
    </section>
  )
}
export type EarTab = 'lens' | 'camera' | 'viewfinder' | 'scale' | 'joysticks' | 'bookmarks' | 'takes'
export function RailButton({ tab, active, open }: { tab: EarTab; active: boolean; open: () => void }) {
  const L = useLabels()
  return (
    <button
      class={'rail-key ' + (active ? 'selected' : '')}
      data-tab={tab}
      aria-expanded={active}
      onClick={open}
    >
      <Icon name={tab} />
      <span>{L[tab]}</span>
    </button>
  )
}
