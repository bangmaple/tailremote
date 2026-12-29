import { useEffect, useRef, useState } from 'react'
import { Button } from '@/components/ui/button'
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card'
import { Label } from '@/components/ui/label'
import { Select, SelectContent, SelectItem, SelectTrigger, SelectValue } from '@/components/ui/select'
import { Switch } from '@/components/ui/switch'

type Ai = {
  mode: 'off' | 'ask' | 'on'
  session: null | { name: string; address: string; seconds: number; state: string; text: string }
  log?: { time: number; name: string; address: string; event: string; text: string }[]
}

type Devices = {
  devices: { address: string; name: string; seen: number; off: string[] }[]
  can: string[]
}

const states: Record<string, string> = {
  waiting: 'Waiting to be allowed',
  active: 'Active',
  yielding: 'Paused while a person uses the computer',
  paused: 'Paused',
}

const permissions: Record<string, string> = {
  sound: 'Sound',
  input: 'Keyboard and mouse',
  microphone: 'Microphone',
  camera: 'Camera',
  clipboard: 'Clipboard',
  files: 'Files',
}

/** Reads a route every few seconds. No data means this host does not have it, and the card stays away. */
function useRoute<T>(path: string, valid: (body: T) => boolean) {
  const [data, setData] = useState<T>()
  const [error, setError] = useState('')
  const [saving, setSaving] = useState(false)
  // A read that started before a change must not bring the old state back.
  const version = useRef(0)

  async function call(change?: object) {
    const started = change ? ++version.current : version.current
    const reply = await fetch(change ? path.split('?')[0] : path, {
      method: change ? 'POST' : 'GET',
      cache: 'no-store',
      headers: { 'X-TailRemote': '1', ...(change && { 'Content-Type': 'application/json' }) },
      body: change && JSON.stringify(change),
    })
    const body = await reply.json().catch(() => ({}))
    if (!reply.ok) throw new Error(body.error || `The host answered with error ${reply.status}.`)
    if (started === version.current && valid(body)) setData((old) => ({ ...old, ...body }))
  }

  function save(change: object) {
    setSaving(true)
    setError('')
    call(change)
      // The answer to a change has no log, so read the whole state again.
      .then(() => call())
      .catch((e: Error) => setError(e.message))
      .finally(() => setSaving(false))
  }

  useEffect(() => {
    const read = () => {
      if (!document.hidden) call().catch(() => {})
    }
    read()
    const timer = setInterval(read, 5000)
    return () => clearInterval(timer)
  }, [])

  return { data, error, saving, save }
}

export function AiCard() {
  const { data, error, saving, save } = useRoute<Ai>('/api/ai?log=1', (body) => typeof body.mode === 'string')
  if (!data) return null
  const session = data.session
  return (
    <Card>
      <CardHeader>
        <CardTitle>AI control</CardTitle>
        <CardDescription>Lets an AI see and use this computer.</CardDescription>
      </CardHeader>
      <CardContent className="flex flex-col gap-5">
        {error && (
          <p role="alert" className="text-sm text-destructive">
            {error}
          </p>
        )}
        <div className="flex items-center justify-between gap-4">
          <Label htmlFor="aiMode">AI control</Label>
          <Select value={data.mode} disabled={saving} onValueChange={(mode) => save({ mode })}>
            <SelectTrigger id="aiMode" className="w-32">
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="off">Off</SelectItem>
              <SelectItem value="ask">Ask</SelectItem>
              <SelectItem value="on">On</SelectItem>
            </SelectContent>
          </Select>
        </div>
        {session ? (
          <div className="flex items-center justify-between gap-4">
            <div className="min-w-0 text-sm break-words">
              <p>
                {session.name} ({session.address})
              </p>
              <p className="text-muted-foreground">
                {states[session.state] ?? ''} · {Math.floor(session.seconds / 60)} min {session.seconds % 60} s
              </p>
              {session.text && <p className="text-muted-foreground">{session.text}</p>}
            </div>
            <Button variant="outline" disabled={saving} onClick={() => save({ do: 'stop' })}>
              Stop
            </Button>
          </div>
        ) : (
          <p className="text-sm text-muted-foreground">No AI is using this computer.</p>
        )}
        <div>
          <h2 className="mb-2 text-sm font-medium">Activity</h2>
          {data.log?.length ? (
            <ol tabIndex={0} aria-label="AI activity, newest first" className="flex max-h-72 flex-col gap-2 overflow-y-auto">
              {data.log.toReversed().map((entry, i) => (
                <li key={data.log!.length - i} className="text-sm break-words">
                  <span className="text-muted-foreground">
                    {new Date(entry.time * 1000).toLocaleString()} · {entry.name} ({entry.address}) · {entry.event}
                  </span>
                  {entry.text && <p>{entry.text}</p>}
                </li>
              ))}
            </ol>
          ) : (
            <p className="text-sm text-muted-foreground">Nothing yet.</p>
          )}
        </div>
      </CardContent>
    </Card>
  )
}

export function DevicesCard() {
  const { data, error, saving, save } = useRoute<Devices>(
    '/api/devices',
    (body) => Array.isArray(body.devices) && Array.isArray(body.can),
  )
  if (!data) return null
  const can = data.can.filter((name) => name in permissions)
  return (
    <Card>
      <CardHeader>
        <CardTitle>Permissions per device</CardTitle>
        <CardDescription>What each device that has connected may use. Changes apply at once.</CardDescription>
      </CardHeader>
      <CardContent className="flex flex-col gap-6">
        {error && (
          <p role="alert" className="text-sm text-destructive">
            {error}
          </p>
        )}
        {data.devices.length === 0 && <p className="text-sm text-muted-foreground">No device has connected yet.</p>}
        {data.devices.map((device) => {
          const name = device.address === 'direct' ? 'Direct Network devices' : device.name || device.address
          return (
            <section key={device.address} className="flex flex-col gap-3">
              <div className="text-sm break-words">
                <h2 className="font-medium">{name}</h2>
                <p className="text-muted-foreground">
                  {device.address} · last seen {new Date(device.seen * 1000).toLocaleString()}
                </p>
              </div>
              <div className="grid grid-cols-1 gap-x-6 gap-y-3 sm:grid-cols-2">
                {can.map((permission) => (
                  <Label key={permission} className="justify-between gap-4 font-normal">
                    {permissions[permission]}
                    <Switch
                      aria-label={`${permissions[permission]} for ${name}`}
                      checked={!device.off.includes(permission)}
                      disabled={saving}
                      onCheckedChange={(on) =>
                        save({
                          address: device.address,
                          off: on ? device.off.filter((item) => item !== permission) : [...device.off, permission],
                        })
                      }
                    />
                  </Label>
                ))}
              </div>
            </section>
          )
        })}
      </CardContent>
    </Card>
  )
}
