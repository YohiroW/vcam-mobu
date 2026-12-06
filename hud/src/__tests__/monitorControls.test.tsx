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

it.each([
  ['Custom', 36, 20, '36×20 mm'],
  ['Unknown', 25.4, 19.1, '25.4×19.1 mm'],
  ['Full Frame', 36, 24, 'Full Frame'],
  ['Super 35', 24.89, 18.66, 'Super 35'],
  ['16:9 Digital', 24, 13.5, '16:9 Digital'],
] as const)('displays %s filmback as %s × %s or its preset name', (filmbackName, filmWidthMm, filmHeightMm, expected) => {
  mountHud()
  act(() => controller.local({ camera: { filmbackName, filmWidthMm, filmHeightMm } }))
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
