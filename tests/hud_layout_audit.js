// Loaded after the production entry module, only in the CEF test fixture.
const all = (selector) => [...document.querySelectorAll(selector)]
const one = (selector) => document.querySelector(selector)
const rect = (selector) => one(selector).getBoundingClientRect()
const frame = () => new Promise(requestAnimationFrame)
const post = (message) => window.__VCAM_NATIVE__.postMessage(JSON.stringify(message))

function check(ok, message) {
  if (!ok) {
    throw new Error(message)
  }
}

function name(element) {
  return element.getAttribute('aria-label') || element.className || element.textContent.trim()
}

function disjoint(boxes) {
  for (const [index, a] of boxes.entries()) {
    for (const b of boxes.slice(index + 1)) {
      const width = Math.min(a.right, b.right) - Math.max(a.left, b.left)
      const height = Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top)
      check(width <= 0.02 || height <= 0.02, a.label + ' overlaps ' + b.label + ' by ' + width + ' × ' + height)
    }
  }
}

function bounds(element) {
  return { ...element.getBoundingClientRect().toJSON(), label: name(element) }
}

function checkCentered(box, width, label) {
  const offset = box.left + box.width / 2 - width / 2
  check(Math.abs(offset) < 1, label + ' off center by ' + offset + ' px')
}

function checkBookmarkTypography() {
  const bookmark = getComputedStyle(one('.bm-step'))
  if (document.documentElement.lang === 'zh-CN') {
    const zero = getComputedStyle(one('.actions [data-action="zero"]'))
    for (const property of ['fontFamily', 'fontWeight', 'fontSize', 'letterSpacing']) {
      check(bookmark[property] === zero[property],
        `Bookmark ${property} is ${bookmark[property]}, expected ${zero[property]}`)
    }
  } else {
    check(bookmark.fontFamily.includes('monospace') && bookmark.fontWeight === '600' && bookmark.fontSize === '10px',
      'English BM label lost its monospace styling')
  }
}

function inspect(width, height, scale) {
  check(one('.readouts.collapsed button[aria-expanded="false"]'), 'Expected collapsed camera parameters')
  const clusters = all('.readouts,.status,.rail,.dial,.stick-pad,.panel,.sequencer,.pose,.timeline-pill,.actions')
  const boxes = clusters.map(bounds)
  disjoint(boxes)
  disjoint(all('.status > *').map(bounds))
  const field = rect('.field')
  for (const dial of all('.dial').map(bounds)) {
    check(dial.top >= field.top - 0.02 && dial.bottom <= field.bottom + 0.02, dial.label + ' outside field')
  }
  for (const box of boxes) {
    check(box.left >= 0 && box.right <= width + 0.02 && box.top >= 0 && box.bottom <= height + 0.02,
      box.label + ' outside viewport')
  }

  // Intersect scrolled content with its visible window before testing individual touch targets.
  const targets = []
  for (const element of all('.safe :is(button,input,select,.dial svg,.stick-pad)')) {
    const box = bounds(element)
    const scroller = element.closest('.panel-scroll')
    if (scroller) {
      const clip = scroller.getBoundingClientRect()
      check(box.left >= clip.left - 0.02 && box.right <= clip.right + 0.02,
        'Target exceeds panel width: ' + box.label)
      if (element.closest('.ui-scale-control')) {
        const touch = parseFloat(getComputedStyle(element).getPropertyValue('--touch')) * scale
        check(box.width + 1 >= touch && box.height + 1 >= touch, 'Scale target too small: ' + box.label)
      }
      box.top = Math.max(box.top, clip.top)
      box.bottom = Math.min(box.bottom, clip.bottom)
      if (box.bottom - box.top < 2 || box.right - box.left < 2) {
        continue
      }
    }
    if (box.bottom <= box.top || box.right <= box.left) {
      continue
    }
    check(box.left >= 0 && box.right <= width + 0.02 && box.top >= 0 && box.bottom <= height + 0.02,
      'Target outside viewport: ' + box.label)
    const hit = document.elementFromPoint((box.left + box.right) / 2, (box.top + box.bottom) / 2)
    check(element.contains(hit),
      `Target obscured: ${box.label} box=[${box.left.toFixed(2)},${box.top.toFixed(2)},${box.right.toFixed(2)},${box.bottom.toFixed(2)}] hit=${hit?.tagName}.${hit?.className}`)
    if (element.matches('.dial svg')) {
      check(hit.closest('.dial-inner'), 'Dial center misses painted fine wheel: ' + box.label)
    }
    targets.push(box)
  }
  disjoint(targets)
  const left = rect('.rail.left').left
  const right = width - rect('.rail.right').right
  const actions = width - rect('.actions').right
  const status = rect('.status')
  const gear = width - status.right
  check(left <= 16 && right <= 16 && actions <= 16 && rect('.readouts').top <= 16 &&
    height - rect('.actions').bottom <= 16 && width - rect('.bottom').right <= 16, 'Perimeter gap')
  check(gear >= 48 && rect('.rail.right').top >= status.bottom + 8, 'Settings clearance')
  checkCentered(status, width, 'Status')
  checkCentered(rect('.timeline-pill'), width, 'Timeline')
  const side = (key) => all('.rail.' + key + ',.dial-' + key + ',.stick-' + key + ' .stick-pad,.panel.' + key)
    .map((element) => element.getBoundingClientRect())
  const leftEdge = Math.max(...side('left').map((box) => box.right))
  const rightEdge = Math.min(...side('right').map((box) => box.left))
  const clear = 100 * (rightEdge - leftEdge) / width
  check(leftEdge < width / 2 && rightEdge > width / 2, 'Center covered')
  const minimum = one('.panel') ? (scale <= 1 ? 30 : 25) : (scale <= 1 ? 60 : 45)
  check(clear >= minimum, 'Clear width only ' + clear + '%')
  return { left, right, actions, gear, clear }
}

async function click(element) {
  element.click()
  await frame()
}

async function auditReadouts(width, height) {
  const summary = rect('.readouts.collapsed')
  const focal = one('.readouts.collapsed strong')
  check(focal.scrollWidth <= focal.clientWidth, 'Focal summary truncated')
  const status = rect('.status')
  await click(one('.readouts.collapsed button'))
  const strip = one('.readouts.expanded')
  check(strip, 'Camera parameters did not expand')
  const buttons = [...strip.querySelectorAll('button')]
  const keys = [...strip.querySelectorAll('[data-readout-key]')].map((button) => button.dataset.readoutKey)
  check(keys.join('|') === 'focal|filmback|focus|iris' && !!strip.querySelector('[data-readout-toggle="true"]'),
    'Missing camera parameters')
  const box = bounds(strip)
  check(Math.abs(box.top - summary.top) < 1 && Math.abs(box.height - summary.height) < 1, 'Expanded strip height')
  check(box.left >= 0 && box.right <= rect('.safe').right - 48, 'Expanded strip exceeds safe width')
  checkCentered(rect('.status'), width, 'Expanded status')
  check(Math.abs(rect('.status').left - status.left) < 1, 'Status shifted on expand')
  disjoint(buttons.map(bounds))
  for (const button of buttons) {
    const box = bounds(button)
    check(box.width > 0 && box.height > 0 && box.left >= 0 && box.right <= width - 48 &&
      box.top >= 0 && box.bottom <= height, 'Expanded target outside usable viewport: ' + box.label)
    const hit = document.elementFromPoint(box.left + box.width / 2, box.top + box.height / 2)
    check(button.contains(hit), 'Expanded target obscured: ' + box.label)
  }
  await click(strip.querySelector('button[aria-expanded="true"]'))
  check(one('.readouts.collapsed button[aria-expanded="false"]'), 'Camera parameters did not collapse')
}

async function auditReveal(width) {
  await click(one('.eye'))
  const box = rect('.reveal')
  const clearance = width - box.right
  checkCentered(box, width, 'Reveal')
  check(clearance >= 48, 'Reveal overlaps native Settings')
  check(one('.reveal').contains(document.elementFromPoint(box.left + box.width / 2, box.top + box.height / 2)),
    'Reveal obscured')
  await click(one('.reveal'))
  check(one('.eye'), 'Reveal did not restore HUD')
  return clearance
}

async function audit({ width, height, scale }) {
  await frame()
  check(Math.abs(rect('.screen').width - width) < 1 && Math.abs(rect('.screen').height - height) < 1,
    'Wrong logical viewport ' + rect('.screen').width + ' × ' + rect('.screen').height)
  let minPanelClear = 100
  check(Number(one('.safe').style.getPropertyValue('--ui-scale')) === scale, 'Wrong UI scale')
  checkBookmarkTypography()
  const baseline = inspect(width, height, scale)
  await auditReadouts(width, height)
  const dialWidth = rect('.dial-left').width
  if (scale === 1) {
    const minimum = height <= 540 ? 60 : 90
    check(dialWidth >= minimum, 'Default dial width ' + dialWidth + ' px is below ' + minimum + ' px')
  }
  const menus = all('.rail-key')
  check(menus.length === 7 && all('.stick-pad').length === 2, 'Missing controls')
  for (const expanded of [false, true]) {
    if (expanded) {
      await click(one('.timeline-pill'))
    }
    check(!!one('.sequencer') === expanded, 'Timeline toggle')
    inspect(width, height, scale)
    for (const menu of menus) {
      await click(menu)
      check(one('.panel')?.getAttribute('data-panel-tab') === menu.getAttribute('data-tab'), 'Wrong panel')
      try {
        const scroll = one('.panel-scroll')
        const page = Math.max(1, Math.floor(scroll.clientHeight / 2))
        for (let top = 0; top < scroll.scrollHeight; top += page) {
          scroll.scrollTop = top
          minPanelClear = Math.min(minPanelClear, inspect(width, height, scale).clear)
        }
      } catch (error) {
        throw new Error(menu.textContent + ', timeline ' + expanded + ': ' + error.message)
      }
      await click(one('.panel header button'))
    }
  }
  await click(one('.timeline-pill'))
  const reveal = await auditReveal(width)

  // Use the rendered control centers to drive native, normalized CEF touch events from C++.
  function center(element) {
    const r = element.getBoundingClientRect()
    return [(r.left + r.width / 2) / width, (r.top + r.height / 2) / height]
  }
  return {
    ...baseline, minPanelClear, reveal, dialWidth,
    topHeight: rect('.topbar').height, railWidth: rect('.rail.left').width,
    move: center(one('.stick-left .stick-pad')), look: center(one('.stick-right .stick-pad')),
    kill: center(one('.actions [data-action="kill-roll"]')),
    toggle: center(one('.sticks-toggle')),
  }
}

async function assertSticks(visible) {
  const deadline = performance.now() + 1200
  while (performance.now() < deadline) {
    if (one('.sticks-toggle').getAttribute('aria-pressed') === String(visible) &&
        all('.stick-pad').length === (visible ? 2 : 0)) {
      return
    }
    await frame()
  }
  throw new Error('Native tap did not set STICKS to ' + visible)
}

function touchTarget(element) {
  const box = element.getBoundingClientRect()
  const x = box.left + box.width / 2
  const y = box.top + box.height / 2
  check(box.width > 0 && box.height > 0 && element.contains(document.elementFromPoint(x, y)),
    'Select target is outside the HUD view or blocked: ' + name(element))
  return [x / window.innerWidth, y / window.innerHeight]
}

async function auditLanguageSelect(step) {
  const selector = '[data-control="hud-language"]'
  if (step === 'trigger') {
    await click(one('.rail-key[data-tab="viewfinder"]'))
    const select = one(selector)
    select.scrollIntoView({ block: 'center' })
    await frame()
    return touchTarget(select)
  }

  const select = one(selector)
  if (step === 'option') {
    const deadline = performance.now() + 1200
    while (!select.matches(':open') && performance.now() < deadline) {
      await frame()
    }
    check(select.matches(':open'), 'Native tap did not open the HUD language list')
    await frame()
    return touchTarget(select.querySelector('option[value="zh-CN"]'))
  }

  await frame()
  check(!select.matches(':open') && select.value === 'zh-CN', 'HUD language list did not close with the new value')
  await click(one('.panel header button'))
}

// Walk the actual stepper to catch collisions on either side of the compact-bar and stick breakpoints.
async function auditScaleSteps({ width, height }) {
  const menu = () => one('.rail.left .rail-key[data-tab="viewfinder"]')
  await click(menu())
  for (let percent = 150; percent >= 75; percent -= 5) {
    const scale = percent / 100
    if (percent < 150) {
      await click(one('[data-action="scale-down"]'))
    }
    try {
      check(Number(one('.safe').style.getPropertyValue('--ui-scale')) === scale, 'Stepper scale mismatch')
      inspect(width, height, scale)
      await click(menu())
      inspect(width, height, scale)
      await auditReadouts(width, height)
      await auditReveal(width)
      await click(one('.timeline-pill'))
      inspect(width, height, scale)
      await click(one('.timeline-pill'))
      await click(menu())
    } catch (error) {
      throw new Error('Stepper at ' + scale + 'x: ' + error.message)
    }
  }
  check(one('[data-action="scale-down"]').disabled, 'Lower scale bound')
  await click(menu())
}

const receive = window.vcamHud.onHostMessageJson
window.vcamHud.onHostMessageJson = async (raw) => {
  const message = JSON.parse(raw)
  if (!['auditLayout', 'auditScaleSteps', 'assertSticks', 'auditLanguageSelect'].includes(message.type)) {
    receive(raw)
    return
  }
  try {
    let result
    if (message.type === 'auditLayout') {
      result = await audit(message)
    } else if (message.type === 'auditScaleSteps') {
      await auditScaleSteps(message)
    } else if (message.type === 'auditLanguageSelect') {
      result = await auditLanguageSelect(message.step)
    } else {
      await assertSticks(message.visible)
    }
    post({ type: 'auditResult', result })
  } catch (error) {
    post({ type: 'auditResult', error: error.message })
  }
}
post({ type: 'auditReady' })
