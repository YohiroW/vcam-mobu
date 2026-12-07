import type { HudController } from '../bridge/controller'
import { Icon, type IconName } from './Controls'
import { frameText, useLabels } from './labels'
export function SequencerTimeline({ c }: { c: HudController }) {
  const L = useLabels()
  const t = c.state.transport
  const buttons = [
    ['goto_start', 'start', L.start],
    ['step_back', 'back', L.back],
    [t.isPlaying ? 'pause' : 'play', t.isPlaying ? 'hold' : 'play', t.isPlaying ? L.pause : L.play],
    ['step_forward', 'forward', L.forward],
    ['goto_end', 'end', L.end],
    ['toggle_loop', 'loop', L.loop],
  ] as const
  return (
    <section class="sequencer glass" aria-label={L.timeline}>
      <div class="transport-keys">
        {buttons.map(([action, icon, label]) => (
          <button
            key={icon}
            aria-label={label}
            title={label}
            class={(action === 'toggle_loop' && t.isLooping) || action === 'pause' ? 'selected' : ''}
            onClick={() => c.send({ type: 'transport', action })}
          >
            <Icon name={icon as IconName} />
          </button>
        ))}
      </div>
      <div class="ruler">
        <label>
          <small>{frameText(t.startFrame)}</small>
          <b>
            {L.framePrefix} {frameText(t.currentFrame)}
          </b>
          <small>{frameText(t.stopFrame)}</small>
        </label>
        <input
          type="range"
          min={t.startFrame}
          max={t.stopFrame}
          value={t.currentFrame}
          aria-label={L.scrub}
          onInput={(e) =>
            c.send({ type: 'transport', action: 'goto_frame', frame: e.currentTarget.valueAsNumber })
          }
        />
      </div>
    </section>
  )
}
