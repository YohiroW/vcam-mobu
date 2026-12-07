import { useEffect, useLayoutEffect, useReducer, useState } from 'preact/hooks'
import type { HudController } from './bridge/controller'
import type { ViewportMetrics } from './bridge/protocol'
import { StudioViewport, type Backdrop } from './mock/StudioViewport'
import { devicePresets, MockBar, type Device } from './mock/MockBar'
import { StringPromptModal } from './mock/StringPromptModal'
import { TopBar, type Readout } from './ui/TopBar'
import { LeftEar } from './ui/LeftEar'
import { RightEar } from './ui/RightEar'
import { CurvedDial } from './ui/CurvedDial'
import { dialTarget, type Binding } from './ui/dialTargets'
import { DualJoysticks } from './ui/DualJoysticks'
import { BottomBar } from './ui/BottomBar'
import { SequencerTimeline } from './ui/SequencerTimeline'
import { ViewfinderOverlay } from './ui/ViewfinderOverlay'
import { Icon, type EarTab } from './ui/Controls'
import { getLabels, LocaleContext, resolveHudLanguage } from './ui/labels'

function windowSize() {
  return { width: window.innerWidth, height: window.innerHeight }
}
function mockViewport(device: Device, width: number, height: number): ViewportMetrics {
  if (device !== 'full') {
    width = devicePresets[device].width
    height = devicePresets[device].height
  }
  const aspect = width / Math.max(1, height)
  return {
    type: 'viewportMetrics',
    width,
    height,
    deviceHint: aspect <= 1.65 ? 'tablet' : aspect >= 1.95 ? 'phone' : 'desktop',
    safeArea: { left: 0, right: 0, top: 0, bottom: 0 },
  }
}

export function App({ c }: { c: HudController }) {
  const [, refresh] = useReducer((n) => n + 1, 0)
  const [tab, setTab] = useState<EarTab | null>(null)
  const [readoutFocus, focusReadout] = useState<Readout | null>(null)
  const [left, bindLeft] = useState<Binding>('focal'),
    [right, bindRight] = useState<Binding>('focus')
  const [hidden, hide] = useState(false),
    [timeline, setTimeline] = useState(false)
  const [device, setDevice] = useState<Device>('full'),
    [backdrop, setBackdrop] = useState<Backdrop>('studio')
  const [size, resize] = useState(windowSize)
  useLayoutEffect(() => {
    const unsubscribe = c.subscribe(() => refresh(undefined))
    const update = () => resize(windowSize())
    window.addEventListener('resize', update)
    c.send({ type: 'hudReady', version: 1 })
    return () => {
      unsubscribe()
      window.removeEventListener('resize', update)
    }
  }, [c])
  useLayoutEffect(() => {
    if (c.mock) {
      window.vcamHud?.onHostMessage(mockViewport(device, size.width, size.height))
    }
  }, [c, device, size])
  useEffect(() => {
    if (!c.mock) {
      return
    }
    let last = performance.now(),
      raf = 0
    function tick(now: number) {
      c.mock!.tick(Math.min((now - last) / 1000, 0.12))
      last = now
      raf = requestAnimationFrame(tick)
    }
    raf = requestAnimationFrame(tick)
    return () => cancelAnimationFrame(raf)
  }, [c])
  function visibility(next: boolean) {
    hide(next)
    setTab(null)
    c.send({ type: 'setHudVisibility', hidden: next })
  }
  function openReadout(key: Readout) {
    focusReadout(key)
    if (key === 'filmback') {
      setTab('camera')
    } else {
      bindLeft(key)
      setTab('lens')
    }
  }
  useLayoutEffect(() => {
    if (!readoutFocus) {
      return
    }
    const panel = document.querySelector('.panel.left')
    const control =
      readoutFocus === 'filmback'
        ? panel?.querySelector<HTMLElement>('.list-item.selected') ?? panel?.querySelector<HTMLElement>('.list-item')
        : panel?.querySelector<HTMLElement>('[data-readout="' + readoutFocus + '"] input')
    control?.focus({ preventScroll: true })
    control?.scrollIntoView({ block: 'nearest', inline: 'nearest' })
    focusReadout(null)
  }, [readoutFocus])
  const metrics = c.viewport
  const width = metrics?.width ?? size.width,
    height = metrics?.height ?? size.height
  const scale = Math.min(size.width / width, size.height / height)
  const inset = metrics?.safeArea
  const s = c.state
  const locale = resolveHudLanguage(s.viewfinder.language, s.viewfinder.resolvedLanguage)
  const L = getLabels(locale)
  useLayoutEffect(() => {
    document.documentElement.lang = locale
    document.title = locale === 'zh-CN' ? 'VCam · 相机监看' : 'VCam · Camera Monitor'
  }, [locale])
  const uiScale = s.viewfinder.uiScale
  const toggle = (value: EarTab) => setTab((current) => (current === value ? null : value))
  const close = () => setTab(null)
  const panelSide =
    tab === null ? '' : (['lens', 'camera', 'viewfinder'] as EarTab[]).includes(tab) ? 'left' : 'right'
  const mockBar = c.mock && new URLSearchParams(location.search).get('mockBar') !== '0'
  return (
    <LocaleContext.Provider value={locale}>
      <main class={'surface ' + (c.mock ? 'mock-surface' : '')}>
        <div
          class="screen"
          style={{
            width,
            height,
            transform: 'translate(-50%, -50%) scale(' + scale + ')',
            '--sl': (inset?.left ?? 0) + 'px',
            '--sr': (inset?.right ?? 0) + 'px',
            '--st': (inset?.top ?? 0) + 'px',
            '--sb': (inset?.bottom ?? 0) + 'px',
          }}
        >
          {c.mock && <StudioViewport s={s} backdrop={backdrop} />}
          <ViewfinderOverlay
            width={width}
            height={height}
            v={s.viewfinder}
            recording={s.transport.isRecording}
          />
          <div
            class={'safe ' + (timeline ? 'sequencing' : '')}
            style={{ '--ui-scale': String(uiScale) }}
            data-panel={panelSide}
            data-sticks-beside={height / uiScale <= 680 ? 'true' : undefined}
            data-bar-tight={width / uiScale < 1024 ? 'true' : undefined}
          >
            {c.mock && <span class="mock-gear" aria-hidden="true"><Icon name="settings" /></span>}
            {hidden ? (
              <button class="reveal glass" aria-label={L.show} onClick={() => visibility(false)}>
                <Icon name="eye" />
              </button>
            ) : (
              <>
                <TopBar s={s} open={openReadout} takes={() => setTab('takes')} hide={() => visibility(true)}>
                  {mockBar && (
                    <div class="topbar-right">
                      <MockBar c={c} {...{ device, setDevice, backdrop, setBackdrop }} onOpen={close} />
                    </div>
                  )}
                </TopBar>
                <div class="field">
                  <CurvedDial side="left" target={dialTarget(c, left, L)} />
                  <CurvedDial side="right" target={dialTarget(c, right, L)} />
                  {s.joysticks.visible && <DualJoysticks c={c} covered={panelSide} />}
                  <LeftEar c={c} tab={tab} toggle={toggle} close={close} binding={left} bind={bindLeft} />
                  <RightEar c={c} tab={tab} toggle={toggle} close={close} binding={right} bind={bindRight} />
                </div>
                {timeline && <SequencerTimeline c={c} />}
                <BottomBar c={c} timeline={timeline} toggle={() => setTimeline(!timeline)} />
              </>
            )}
          </div>
          {c.mock && c.prompt && (
            <StringPromptModal
              key={c.prompt.requestId}
              prompt={c.prompt}
              finish={(cancelled, text) => c.mock?.finishPrompt(cancelled, text)}
            />
          )}
        </div>
      </main>
    </LocaleContext.Provider>
  )
}
