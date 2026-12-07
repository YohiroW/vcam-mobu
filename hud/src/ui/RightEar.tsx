import type { HudController } from '../bridge/controller'
import type { HudState, Vec3 } from '../bridge/protocol'
import { cutoffHzToStabilizationPercent, stabilizationPercentToCutoffHz } from '../bridge/stabilization'
import { Icon, Panel, RailButton, Select, Slider, Toggle, type EarTab } from './Controls'
import type { Binding } from './dialTargets'
import { formatNumber, useLabels } from './labels'

export function RightEar({
  c,
  tab,
  toggle,
  close,
  binding,
  bind,
}: {
  c: HudController
  tab: EarTab | null
  toggle: (t: EarTab) => void
  close: () => void
  binding: Binding
  bind: (b: Binding) => void
}) {
  const L = useLabels()
  const { modifiers: m, joysticks: j, transport: t, bookmarks, takes, activeBookmarkId } = c.state
  const scale = (axisScale: Vec3) => c.send({ type: 'setModifiers', axisScale })
  const joy = (patch: Partial<HudState['joysticks']>) => c.local({ joysticks: patch })
  const dial = (
    <Select
      label={L.rightDial}
      value={binding}
      options={[
        ['focus', L.focus],
        ['speed', L.speed],
        ['focal', L.focal],
      ]}
      onChange={bind}
    />
  )
  return (
    <>
      <nav class="rail right" aria-label={L.right}>
        {(['scale', 'joysticks', 'bookmarks', 'takes'] as const).map((k) => (
          <RailButton key={k} tab={k} active={k === tab} open={() => toggle(k)} />
        ))}
        <button
          class={'record ' + (t.isRecording ? 'recording' : '')}
          aria-label={t.isRecording ? L.stop : L.rec}
          aria-pressed={t.isRecording}
          onClick={() => c.send({ type: 'transport', action: t.isRecording ? 'stop' : 'record' })}
        >
          <i />
          <span>{L.rec}</span>
        </button>
      </nav>
      {tab === 'scale' && (
        <Panel side="right" tab="scale" title={L.scale} close={close}>
          <Slider
            label={L.uniform}
            min={0.1}
            max={10}
            step={0.1}
            value={m.axisScale[0]}
            display={
              m.axisScale.every((n) => n === m.axisScale[0]) ? m.axisScale[0].toFixed(1) + '×' : L.empty
            }
            onChange={(n) => scale([n, n, n])}
          />
          {[L.x, L.y, L.z].map((label, i) => (
            <Slider
              key={label}
              label={label}
              min={0.1}
              max={10}
              step={0.1}
              value={m.axisScale[i]}
              display={m.axisScale[i].toFixed(1) + '×'}
              onChange={(n) => {
                const a: Vec3 = [...m.axisScale]
                a[i] = n
                scale(a)
              }}
            />
          ))}
          <button class="text-button" onClick={() => scale([1, 1, 1])}>
            {L.reset} 1.0×
          </button>
          {(['posCutoff', 'rotCutoff'] as const).map((k) => {
            const percent = Math.round(cutoffHzToStabilizationPercent(m[k]))
            return (
              <Slider
                key={k}
                label={k === 'posCutoff' ? L.posStab : L.rotStab}
                value={percent}
                min={0}
                max={100}
                display={percent ? percent + '% (' + m[k].toFixed(1) + ' Hz)' : L.off}
                onChange={(p) => c.send({ type: 'setModifiers', [k]: stabilizationPercentToCutoffHz(p) })}
              />
            )
          })}
          {dial}
        </Panel>
      )}
      {tab === 'joysticks' && (
        <Panel side="right" tab="joysticks" title={L.joysticks} close={close}>
          <Toggle label={L.dual} checked={j.visible} onChange={() => joy({ visible: !j.visible })} />
          <Select
            label={L.flight}
            value={j.flightMode}
            options={[
              ['planar', L.planar],
              ['localFlight', L.localFlight],
            ]}
            onChange={(flightMode) => joy({ flightMode })}
          />
          {(['moveSpeed', 'lookSpeed'] as const).map((k) => (
            <Slider
              key={k}
              label={L[k]}
              value={j[k]}
              min={0.1}
              max={5}
              step={0.1}
              display={j[k].toFixed(1) + '×'}
              onChange={(n) => joy({ [k]: n })}
            />
          ))}
          {(['invertPan', 'invertTilt'] as const).map((k) => (
            <Toggle key={k} label={L[k]} checked={j[k]} onChange={() => joy({ [k]: !j[k] })} />
          ))}
          {dial}
        </Panel>
      )}
      {tab === 'bookmarks' && (
        <Panel side="right" tab="bookmarks" title={L.bookmarks} close={close}>
          <button
            class="primary"
            onClick={() =>
              c.ask(L.nameBookmark, L.bookmark + ' ' + (bookmarks.length + 1), (name) =>
                c.send({ type: 'bookmarkAction', action: 'save', name }),
              )
            }
          >
            + {L.save}
          </button>
          {!bookmarks.length && <p>{L.noBookmarks}</p>}
          {bookmarks.map((b) => (
            <div class="item-row" key={b.id}>
              <button
                class={'list-item ' + (b.id === activeBookmarkId ? 'selected' : '')}
                onClick={() => c.send({ type: 'bookmarkAction', action: 'recall', id: b.id })}
              >
                <span>
                  {String(b.index).padStart(2, '0')} · {b.name}
                </span>
                <small>{b.focalLengthMm && formatNumber(b.focalLengthMm) + ' mm'}</small>
              </button>
              <button
                aria-label={L.delete + ' ' + b.name}
                onClick={() => c.send({ type: 'bookmarkAction', action: 'delete', id: b.id })}
              >
                <Icon name="trash" />
              </button>
            </div>
          ))}
          <div class="presets">
            {([-1, 1] as const).map((delta) => (
              <button
                disabled={!bookmarks.length}
                onClick={() => c.send({ type: 'bookmarkAction', action: 'step', delta })}
              >
                {delta === -1 ? '‹ ' + L.prev : L.next + ' ›'}
              </button>
            ))}
          </div>
        </Panel>
      )}
      {tab === 'takes' && (
        <Panel side="right" tab="takes" title={L.takes} close={close}>
          <button
            class="primary"
            onClick={() =>
              c.ask(L.nameTake, L.take + ' ' + String(takes.length + 1).padStart(3, '0'), (name) =>
                c.send({ type: 'takeAction', action: 'create', name }),
              )
            }
          >
            + {L.newTake}
          </button>
          {!takes.length && <p>{L.noTakes}</p>}
          {takes.map((take) => (
            <button
              key={take.name}
              class={'list-item ' + (take.name === t.takeName ? 'selected' : '')}
              onClick={() => c.send({ type: 'takeAction', action: 'select', name: take.name })}
            >
              <span>
                {take.name}
                <small>
                  {take.startFrame} – {take.stopFrame} · {t.fps} {L.fps}
                </small>
              </span>
              {take.name === t.takeName && <em>{L.active}</em>}
            </button>
          ))}
        </Panel>
      )}
    </>
  )
}
