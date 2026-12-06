import { render } from 'preact'
import { App } from './App'
import { HudController } from './bridge/controller'
import './hud.css'

const controller = new HudController(window)
const root = document.getElementById('app')!
render(<App c={controller} />, root)
if (import.meta.hot) {
  import.meta.hot.dispose(() => {
    render(null, root)
    controller.dispose()
  })
}
