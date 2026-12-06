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

function inspect(width, height, scale) {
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
    }
    if (box.bottom <= box.top || box.right <= box.left) {
      continue
    }
    check(box.left >= 0 && box.right <= width + 0.02 && box.top >= 0 && box.bottom <= height + 0.02,
      'Target outside viewport: ' + box.label)
    const hit = document.elementFromPoint((box.left + box.right) / 2, (box.top + box.bottom) / 2)
    check(element.contains(hit), 'Target obscured: ' + box.label)
    if (element.matches('.dial svg')) {
      check(hit.closest('.dial-inner'), 'Dial center misses painted fine wheel: ' + box.label)
    }
    targets.push(box)
  }
  disjoint(targets)
  const left = rect('.rail.left').left
  const right = width - rect('.rail.right').right
  const actions = width - rect('.actions').right
  const gear = width - rect('.status').right
  check(left <= 16 && right <= 16 && actions <= 16 && rect('.readouts').top <= 16 &&
    height - rect('.actions').bottom <= 16 && width - rect('.bottom').right <= 16, 'Perimeter gap')
  check(gear >= 48 && rect('.rail.right').top >= rect('.status').bottom + 8, 'Settings clearance')
  check(Math.abs(rect('.timeline-pill').x + rect('.timeline-pill').width / 2 - width / 2) < 1, 'Timeline off center')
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

async function audit({ width, height, scale }) {
  await frame()
  check(Math.abs(rect('.screen').width - width) < 1 && Math.abs(rect('.screen').height - height) < 1,
    'Wrong logical viewport ' + rect('.screen').width + ' × ' + rect('.screen').height)
  let minPanelClear = 100
  check(Number(one('.safe').style.getPropertyValue('--ui-scale')) === scale, 'Wrong UI scale')
  const baseline = inspect(width, height, scale)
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
      check(one('.panel')?.getAttribute('aria-label') === menu.textContent.trim(), 'Wrong panel')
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
  await click(one('.eye'))
  const reveal = width - rect('.reveal').right
  check(reveal >= 48, 'Reveal overlaps native Settings')
  const revealBox = rect('.reveal')
  check(one('.reveal').contains(document.elementFromPoint(revealBox.x + revealBox.width / 2,
    revealBox.y + revealBox.height / 2)), 'Reveal obscured')
  await click(one('.reveal'))
  check(one('.eye'), 'Reveal did not restore HUD')

  // Use the rendered control centers to drive native, normalized CEF touch events from C++.
  function center(element) {
    const r = element.getBoundingClientRect()
    return [(r.left + r.width / 2) / width, (r.top + r.height / 2) / height]
  }
  return {
    ...baseline, minPanelClear, reveal, dialWidth,
    topHeight: rect('.topbar').height, railWidth: rect('.rail.left').width,
    move: center(one('.stick-left .stick-pad')), look: center(one('.stick-right .stick-pad')),
    kill: center(all('.actions button').find((b) => b.textContent.trim() === 'KILL ROLL')),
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

// Walk the actual stepper to catch collisions on either side of the compact-bar and stick breakpoints.
async function auditScaleSteps({ width, height }) {
  const menu = all('.rail.left .rail-key').find((button) => button.textContent === 'VIEWFINDER')
  await click(menu)
  for (let percent = 150; percent >= 75; percent -= 5) {
    const scale = percent / 100
    if (percent < 150) {
      await click(one('[aria-label="Decrease UI scale"]'))
    }
    try {
      check(Number(one('.safe').style.getPropertyValue('--ui-scale')) === scale, 'Stepper scale mismatch')
      inspect(width, height, scale)
      await click(menu)
      inspect(width, height, scale)
      await click(one('.timeline-pill'))
      inspect(width, height, scale)
      await click(one('.timeline-pill'))
      await click(menu)
    } catch (error) {
      throw new Error('Stepper at ' + scale + 'x: ' + error.message)
    }
  }
  check(one('[aria-label="Decrease UI scale"]').disabled, 'Lower scale bound')
  await click(menu)
}

const receive = window.vcamHud.onHostMessageJson
window.vcamHud.onHostMessageJson = async (raw) => {
  const message = JSON.parse(raw)
  if (!['auditLayout', 'auditScaleSteps', 'assertSticks'].includes(message.type)) {
    receive(raw)
    return
  }
  try {
    let result
    if (message.type === 'auditLayout') {
      result = await audit(message)
    } else if (message.type === 'auditScaleSteps') {
      await auditScaleSteps(message)
    } else {
      await assertSticks(message.visible)
    }
    post({ type: 'auditResult', result })
  } catch (error) {
    post({ type: 'auditResult', error: error.message })
  }
}
post({ type: 'auditReady' })
