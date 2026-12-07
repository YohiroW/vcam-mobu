import { useLayoutEffect, useRef, useState } from 'preact/hooks'
import type { Prompt } from './MockHost'
import { useLabels } from '../ui/labels'

export function StringPromptModal({
  prompt,
  finish,
}: {
  prompt: Prompt
  finish: (cancelled: boolean, text: string) => void
}) {
  const L = useLabels()
  const [value, setValue] = useState(prompt.defaultValue)
  const ref = useRef<HTMLDialogElement>(null)
  useLayoutEffect(() => {
    const dialog = ref.current!
    dialog.showModal()
    dialog.querySelector('input')?.select()
    return () => dialog.close()
  }, [])
  return (
    <dialog
      class="prompt"
      ref={ref}
      aria-label={prompt.title}
      onCancel={(e) => {
        e.preventDefault()
        finish(true, '')
      }}
    >
      <form
        onSubmit={(e) => {
          e.preventDefault()
          finish(false, value)
        }}
      >
        <label>
          {prompt.title}
          <input autoFocus value={value} onInput={(e) => setValue(e.currentTarget.value)} />
        </label>
        <div>
          <button type="button" onClick={() => finish(true, '')}>
            {L.cancel}
          </button>
          <button class="primary" disabled={!value.trim()}>
            {L.confirm}
          </button>
        </div>
      </form>
    </dialog>
  )
}
