import type { HudController } from '../bridge/controller'
import type { HudState } from '../bridge/protocol'
import { Panel, RailButton, Select, Slider, Toggle, UiScaleControl, type EarTab } from './Controls'
import { dialTarget, type Binding } from './dialTargets'
import { filmbacks, useLabels } from './labels'

export function LeftEar({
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
  const { camera, viewfinder: v, connection } = c.state
  function vf(patch: Partial<HudState['viewfinder']>) {
    c.local({ viewfinder: patch })
  }
  return (
    <>
      <nav class="rail left" aria-label={L.left}>
        {(['lens', 'camera', 'viewfinder'] as const).map((k) => (
          <RailButton key={k} tab={k} active={k === tab} open={() => toggle(k)} />
        ))}
      </nav>
      {tab === 'lens' && (
        <Panel side="left" tab="lens" title={L.lens} close={close}>
          {(['focal', 'focus', 'iris'] as const).map((key) => {
            const t = dialTarget(c, key, L)
            return (
              <div class="control-group" key={key} data-readout={key}>
                <Slider
                  {...t}
                  label={{ focal: L.focalLength, focus: L.focusDistance, iris: L.iris }[key]}
                  display={t.format(t.value)}
                  onChange={t.change}
                />
                {key !== 'iris' && (
                  <div class="presets">
                    {t.stops.map((n) => (
                      <button
                        key={n}
                        class={n === t.value ? 'selected' : ''}
                        onClick={() => {
                          bind(key)
                          t.change(n)
                        }}
                      >
                        {key === 'focus' ? n / 100 + 'm' : n}
                      </button>
                    ))}
                  </div>
                )}
              </div>
            )
          })}
          <Select
            label={L.leftDial}
            value={binding}
            options={[
              ['focal', L.focal],
              ['focus', L.focus],
              ['iris', L.iris],
            ]}
            onChange={bind}
          />
        </Panel>
      )}
      {tab === 'camera' && (
        <Panel side="left" tab="camera" title={L.camera} close={close}>
          <div class="data-line">
            {L.activeCamera}
            <b>{connection.cameraName}</b>
          </div>
          <div class="data-line">
            {L.sensor}
            <b>
              {camera.filmWidthMm} × {camera.filmHeightMm} mm
            </b>
          </div>
          <div class="data-line">
            {L.fov}
            <b>{camera.fovDeg.toFixed(1)}°</b>
          </div>
          <div class="list-title">{L.filmback}</div>
          {filmbacks.map((f) => (
            <button
              key={f.id}
              class={
                'list-item ' +
                (f.width === camera.filmWidthMm && f.height === camera.filmHeightMm ? 'selected' : '')
              }
              onClick={() =>
                c.send({ type: 'setCameraParams', filmWidthMm: f.width, filmHeightMm: f.height })
              }
            >
              {'longLabelKey' in f ? L[f.longLabelKey] : L[f.labelKey]}
              <small>
                {f.width} × {f.height} mm
              </small>
            </button>
          ))}
        </Panel>
      )}
      {tab === 'viewfinder' && (
        <Panel side="left" tab="viewfinder" title={L.viewfinder} close={close}>
          <UiScaleControl value={v.uiScale} onChange={c.setUiScale} />
          <Select
            label={L.language}
            dataControl="hud-language"
            value={v.language ?? 'auto'}
            options={[
              ['auto', L.langAuto],
              ['zh-CN', L.langZh],
              ['en', L.langEn],
            ]}
            onChange={c.setLanguage}
          />
          <Select
            label={L.aspect}
            value={v.matteAspect}
            options={(['off', '16:9', '1.85:1', '2.39:1', '4:3', '9:16'] as const).map((a) => [
              a,
              a === 'off' ? L.off : a,
            ])}
            onChange={(matteAspect) => vf({ matteAspect })}
          />
          <div class="list-title">{L.opacity}</div>
          <div class="presets">
            {[0, 0.5, 0.75, 1].map((n) => (
              <button class={n === v.matteOpacity ? 'selected' : ''} onClick={() => vf({ matteOpacity: n })}>
                {n * 100}%
              </button>
            ))}
          </div>
          <Select
            label={L.guides}
            value={v.guide}
            options={(['off', 'thirds', 'safe', 'golden', 'crosshair'] as const).map((k) => [k, L[k]])}
            onChange={(guide) => vf({ guide })}
          />
          <Select
            label={L.reticle}
            value={v.reticle}
            options={(['off', 'cross', 'dot', 'brackets'] as const).map((k) => [k, L[k]])}
            onChange={(reticle) => vf({ reticle })}
          />
          <Toggle
            label={L.tally}
            checked={v.tallyBorder}
            onChange={() => vf({ tallyBorder: !v.tallyBorder })}
          />
        </Panel>
      )}
    </>
  )
}
