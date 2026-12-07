// @vitest-environment happy-dom
import { render } from 'preact'
import { act } from 'preact/test-utils'
import { afterEach, beforeEach, expect, it, vi } from 'vitest'
import { App } from '../App'
import { HudController } from '../bridge/controller'

let root: HTMLDivElement
let controller: HudController

beforeEach(() => {
  root = document.createElement('div')
  document.body.append(root)
})

function mountHud(mock = false) {
  if (!mock) {
    window.__VCAM_NATIVE__ = { postMessage: vi.fn() }
  }
  controller = new HudController(window)
  act(() => render(<App c={controller} />, root))
}

afterEach(() => {
  act(() => render(null, root))
  controller.dispose()
  delete window.__VCAM_NATIVE__
  root.remove()
})

function readoutToggle(expanded: boolean) {
  const label = expanded ? 'Collapse camera parameters' : 'Expand camera parameters'
  const toggle = root.querySelector<HTMLButtonElement>(`.readouts [aria-label="${label}"]`)
  expect(toggle?.getAttribute('aria-expanded')).toBe(String(expanded))
  return toggle!
}

function expandReadouts() {
  act(() => readoutToggle(false).click())
}

it('starts with a live focal summary and expands to the four camera parameters', () => {
  mountHud()
  act(() => controller.local({ camera: { focalLengthMm: 36.2 } }))
  const summary = readoutToggle(false)
  expect(root.querySelectorAll('.readouts.collapsed button')).toHaveLength(1)
  expect(summary.querySelector('small')?.textContent).toBe('FOCAL')
  expect(summary.querySelector('strong')?.textContent).toBe('36.2 mm')
  expect(summary.querySelector('svg')).not.toBeNull()

  expandReadouts()
  const labels = root.querySelectorAll('.readouts.expanded button small')
  expect([...labels].map((label) => label.textContent)).toEqual(['FOCAL', 'FILMBACK', 'FOCUS', 'IRIS'])
  expect(readoutToggle(true).querySelector('svg')).not.toBeNull()
})

it.each([
  ['FOCAL', 'LENS', '[data-readout="focal"] input'],
  ['FILMBACK', 'CAMERA', '.list-item.selected'],
  ['FOCUS', 'LENS', '[data-readout="focus"] input'],
  ['IRIS', 'LENS', '[data-readout="iris"] input'],
])('collapses the strip and focuses %s in the %s panel', (label, panel, control) => {
  mountHud()
  expandReadouts()
  const parameter = [...root.querySelectorAll<HTMLButtonElement>('.readouts button')].find(
    (button) => button.querySelector('small')?.textContent === label,
  )
  act(() => parameter!.click())
  readoutToggle(false)
  const settings = root.querySelector(`.panel.left[aria-label="${panel}"]`)
  expect(settings).not.toBeNull()
  expect(document.activeElement).toBe(settings!.querySelector(control))
})

it('dismisses camera parameters with the chevron, an outside press, or Escape', () => {
  mountHud()
  expandReadouts()
  act(() => readoutToggle(true).click())
  expandReadouts()

  act(() => {
    readoutToggle(true).dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }))
  })
  expect(root.querySelector('.readouts.expanded')).not.toBeNull()
  act(() => {
    document.body.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }))
  })
  expandReadouts()

  act(() => {
    readoutToggle(true).focus()
    document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }))
  })
  expect(document.activeElement).toBe(readoutToggle(false))
})

it.each([
  ['Custom', 36, 20, '36×20 mm'],
  ['Unknown', 25.4, 19.1, '25.4×19.1 mm'],
  ['Full Frame', 36, 24, 'Full Frame'],
  ['Super 35', 24.89, 18.66, 'Super 35'],
  ['16:9 Digital', 24, 13.5, '16:9 Digital'],
] as const)('displays %s filmback as %s × %s or its preset name', (filmbackName, filmWidthMm, filmHeightMm, expected) => {
  mountHud()
  act(() => controller.local({ camera: { filmbackName, filmWidthMm, filmHeightMm } }))
  expandReadouts()
  const readout = [...root.querySelectorAll('.readouts button')].find(
    (button) => button.querySelector('small')?.textContent === 'FILMBACK',
  )
  expect(readout?.querySelector('strong')?.textContent).toBe(expected)
})

it.each([
  [1, 0, true, 'queue', undefined],
  [1, 0, true, 'lock', 'LOCK'],
  [1, 0, true, 'first-only', '1ST ONLY'],
  [3, 2, true, 'lock', '1 OP · 2 VIEW'],
  [2, 2, false, 'queue', '0 OP · 2 VIEW'],
] as const)('shows peer status for %i clients, %i viewers, operator %s, %s', (clientCount, viewerCount, hasControl, controlPolicy, expected) => {
  mountHud()
  act(() => controller.local({ connection: { clientCount, viewerCount, hasControl, controlPolicy } }))
  expect(root.querySelector('.status .peers')?.textContent).toBe(expected)
})

it('starts with both sticks visible and toggles them with one bottom-bar tap', () => {
  mountHud()
  expect(root.querySelector('.mock-gear')).toBeNull()
  const button = [...root.querySelectorAll<HTMLButtonElement>('.bottom button')].find(
    (item) => item.textContent === 'STICKS',
  )!
  const checkVisibility = (visible: boolean) => {
    expect(controller.state.joysticks.visible).toBe(visible)
    expect(button.getAttribute('aria-pressed')).toBe(String(visible))
    expect(root.querySelectorAll('.stick-pad')).toHaveLength(visible ? 2 : 0)
  }
  checkVisibility(true)
  act(() => button.click())
  checkVisibility(false)
  act(() => button.click())
  checkVisibility(true)
})

it.each([
  { side: 'left', label: 'FOCAL', field: 'focalLengthMm', initial: '35 mm',
    fine: 37.2, fineText: '37.2 mm', preset: 50, presetText: '50 mm', next: 85, nextText: '85 mm' },
  { side: 'right', label: 'FOCUS', field: 'focusDistanceCm', initial: '2.50 m',
    fine: 274, fineText: '2.74 m', preset: 500, presetText: '5.00 m', next: 1000, nextText: '10.00 m' },
])('keeps the pressed ring active until release on the $side $label dial', (example) => {
  mountHud()
  const dial = root.querySelector(`.dial-${example.side}`)!
  const svg = dial.querySelector('svg')!
  const bounds = new DOMRect(200, 30, 62, 120)
  vi.spyOn(svg, 'getBoundingClientRect').mockReturnValue(bounds)

  function mouse(type: 'mousedown' | 'mousemove' | 'mouseup', x: number, y: number) {
    const surface = type === 'mousedown' ? svg : window
    const localX = example.side === 'left' ? x : 124 - x
    act(() => {
      surface.dispatchEvent(new MouseEvent(type, {
        clientX: bounds.left + localX / 2,
        clientY: bounds.top + y / 2,
        bubbles: true,
      }))
    })
  }
  function expectBadge(mode: string, value: string) {
    const badge = dial.querySelector('.dial-badge')
    expect(badge?.querySelector('span')?.textContent).toBe(mode)
    expect(badge?.querySelector('strong')?.textContent).toBe(value)
    expect(svg.getAttribute('aria-valuetext')).toBe(value)
  }
  function expectChange(value: number) {
    expect(window.__VCAM_NATIVE__!.postMessage).toHaveBeenLastCalledWith(
      JSON.stringify({ type: 'setCameraParams', [example.field]: value }),
    )
  }
  function release() {
    mouse('mouseup', 62, 120)
    expect(dial.hasAttribute('data-active-ring')).toBe(false)
    expect(dial.querySelector('.dial-badge')).toBeNull()
  }

  mouse('mousedown', 46, 120)
  expect(dial.getAttribute('data-active-ring')).toBe('inner')
  expectBadge('FINE', example.initial)
  mouse('mousemove', 98, 104)
  expectChange(example.fine)
  expectBadge('FINE', example.fineText)
  release()

  mouse('mousedown', 98, 120)
  expect(dial.getAttribute('data-active-ring')).toBe('outer')
  expectChange(example.preset)
  expectBadge('PRESET', example.presetText)
  mouse('mousemove', 55, 165)
  expectChange(example.next)
  expectBadge('PRESET', example.nextText)
  release()
})

it('changes native HUD scale immediately from the viewfinder stepper and presets', () => {
  mountHud()
  const safe = root.querySelector<HTMLElement>('.safe')!
  const viewfinder = [...root.querySelectorAll<HTMLButtonElement>('.rail-key')].find(
    (button) => button.textContent === 'VIEWFINDER',
  )!
  act(() => viewfinder.click())
  const group = root.querySelector('.panel-scroll [aria-label="UI scale"]')!
  const down = group.querySelector<HTMLButtonElement>('[aria-label="Decrease UI scale"]')!
  const up = group.querySelector<HTMLButtonElement>('[aria-label="Increase UI scale"]')!
  const presets = [...group.querySelectorAll<HTMLButtonElement>('.presets button')]
  expect(presets.map((button) => button.textContent)).toEqual(['0.85×', '1.0×', '1.2×', '1.35×', '1.5×'])
  expect(group.querySelector('output')?.textContent).toBe('1.00×')
  const change = (button: HTMLButtonElement, scale: number) => {
    act(() => button.click())
    expect(safe.style.getPropertyValue('--ui-scale')).toBe(String(scale))
    expect(group.querySelector('output')?.textContent).toBe(scale.toFixed(2) + '×')
    expect(window.__VCAM_NATIVE__!.postMessage).toHaveBeenLastCalledWith(JSON.stringify({ type: 'setUiScale', scale }))
  }
  change(up, 1.05)
  change(down, 1)
  change(presets[0], 0.85)
  change(down, 0.8)
  change(down, 0.75)
  expect(down.disabled).toBe(true)
  change(presets[4], 1.5)
  expect(up.disabled).toBe(true)
  expect(presets[4].classList.contains('selected')).toBe(true)
})

it('previews all device presets with a ghost gear and no synthetic safe insets', () => {
  mountHud(true)
  act(() => root.querySelector<HTMLButtonElement>('.mock-trigger')!.click())
  const select = root.querySelector<HTMLSelectElement>('.mock-sheet select')!
  act(() => root.querySelector<HTMLButtonElement>('.mock-sheet [aria-label="Increase UI scale"]')!.click())
  expect(controller.state.viewfinder.uiScale).toBe(1.05)
  act(() => controller.mock!.reset())
  expect([...select.options].map((option) => option.textContent)).toEqual([
    'Full window', 'Tablet 4:3 · 1024 × 768', 'Tablet Wide · 1194 × 834',
    'Monitor 16:9 · 1280 × 720', 'Phone Wide · 869 × 425',
  ])
  for (const [value, width, height, deviceHint] of [
    ['tablet43', 1024, 768, 'tablet'], ['tabletWide', 1194, 834, 'tablet'],
    ['desktop', 1280, 720, 'desktop'], ['phone', 869, 425, 'phone'],
  ] as const) {
    act(() => {
      select.value = value
      select.dispatchEvent(new Event('change', { bubbles: true }))
    })
    expect(controller.viewport).toMatchObject({
      width, height, deviceHint, safeArea: { left: 0, right: 0, top: 0, bottom: 0 },
    })
    expect(root.querySelector('.mock-gear')?.getAttribute('aria-hidden')).toBe('true')
  }
})

it('switches between English and semi-Chinese labels while preserving filmback mapping and on-set shorthands', () => {
  mountHud()
  const viewfinder = root.querySelector<HTMLButtonElement>('.rail-key[data-tab="viewfinder"]')!
  act(() => viewfinder.click())
  const langSelect = root.querySelector<HTMLSelectElement>('[data-control="hud-language"]')!
  act(() => {
    langSelect.value = 'zh-CN'
    langSelect.dispatchEvent(new Event('change', { bubbles: true }))
  })
  expect(window.__VCAM_NATIVE__!.postMessage).toHaveBeenLastCalledWith(
    JSON.stringify({ type: 'setLanguage', language: 'zh-CN' }),
  )
  expect(document.documentElement.lang).toBe('zh-CN')
  expect(root.querySelector('.panel.left[data-panel-tab="viewfinder"] h2')?.textContent).toBe('取景器')
  expect(root.querySelector('.actions [data-action="kill-roll"]')?.textContent).toContain('消滚转')
  expect(root.querySelector('.record span')?.textContent).toBe('REC')
  expect(root.querySelector('.rail-key[data-tab="takes"] span')?.textContent).toBe('Take')

  act(() => controller.local({ camera: { filmbackName: 'Full Frame', filmWidthMm: 36, filmHeightMm: 24 } }))
  act(() => root.querySelector<HTMLButtonElement>('[data-readout-toggle="true"]')!.click())
  const filmbackReadout = root.querySelector('[data-readout-key="filmback"] strong')
  expect(filmbackReadout?.textContent).toBe('全画幅')

  const focusStopTexts = [...root.querySelectorAll('.dial-right .dial-stop text')].map((el) => el.textContent)
  expect(focusStopTexts).toEqual(['0.5', '1', '2.5', '5', '10', '50'])

  act(() => {
    langSelect.value = 'en'
    langSelect.dispatchEvent(new Event('change', { bubbles: true }))
  })
  expect(document.documentElement.lang).toBe('en')
  expect(root.querySelector('[data-readout-key="filmback"] strong')?.textContent).toBe('Full Frame')
})

it('switches language inside MockBar and restores on reset', () => {
  mountHud(true)
  act(() => root.querySelector<HTMLButtonElement>('.mock-trigger')!.click())
  const mockLang = root.querySelector<HTMLSelectElement>('[data-control="mock-language"]')!
  act(() => {
    mockLang.value = 'zh-CN'
    mockLang.dispatchEvent(new Event('change', { bubbles: true }))
  })
  const viewportSelect = root.querySelector<HTMLSelectElement>('.mock-sheet select')!
  expect(viewportSelect.options[1].textContent).toBe('平板 4:3 · 1024 × 768')
  act(() => controller.mock!.reset())
  expect(controller.state.viewfinder.language).toBe('auto')
})
