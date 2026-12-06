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

it('previews all device presets with a ghost gear and no synthetic safe insets', () => {
  mountHud(true)
  act(() => root.querySelector<HTMLButtonElement>('.mock-trigger')!.click())
  const select = root.querySelector<HTMLSelectElement>('.mock-sheet select')!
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
