import { useEffect, useState } from 'react'
import { ArrowLeft } from 'lucide-react'
import { AiCard, DevicesCard } from '@/AiCards'
import { Button } from '@/components/ui/button'
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card'
import { Label } from '@/components/ui/label'
import { Select, SelectContent, SelectItem, SelectTrigger, SelectValue } from '@/components/ui/select'
import { Switch } from '@/components/ui/switch'

type Settings = {
  maxFps: number
  maxBitrateMbps: number
  sound: boolean
  input: boolean
  microphone: boolean
  camera: boolean
  clipboard: boolean
  files: boolean
  agents: boolean
  agentsOrigins: string
  maxViewers: number
  kickAfter: number
  sessions?: { id: string; address: string; seconds: number }[]
}

const switches = [
  ['input', 'Keyboard and mouse', 'Off means connected devices can only watch.'],
  ['sound', 'Sound', "Send this computer's sound to connected devices."],
  ['clipboard', 'Clipboard', 'Copy and paste between this computer and connected devices.'],
  ['files', 'Files', 'Send, browse and download files.'],
  ['microphone', 'Microphone', "Let a connected device's microphone be used on this computer."],
  ['camera', 'Camera', "Let a connected device's camera be used on this computer."],
  ['agents', 'AI agents', 'Viewers can read the AI agent conversations on this computer.'],
] as const

const limits = [
  ['maxFps', 'Frame rate', 'fps', [30, 60, 90, 120]],
  ['maxBitrateMbps', 'Bandwidth', 'Mbps', [5, 10, 20, 30, 40, 50]],
] as const

async function request(change?: Partial<Settings> & { kick?: string }): Promise<Settings | undefined> {
  const reply = await fetch(
    '/api/settings',
    change && { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(change) },
  )
  const body = await reply.json().catch(() => ({}))
  // Windows and macOS hosts answer otherwise or not at all; their page has no Linux cards.
  if (reply.status === 404 || reply.status === 405 || (reply.ok && typeof body.maxViewers !== 'number')) return undefined
  if (!reply.ok) throw new Error(body.error || `The host answered with error ${reply.status}.`)
  return body
}

export default function App() {
  const [settings, setSettings] = useState<Settings>()
  const [saving, setSaving] = useState(false)
  const [error, setError] = useState('')

  function run(change?: Partial<Settings> & { kick?: string }) {
    setSaving(true)
    setError('')
    request(change)
      .then(setSettings)
      .catch((e: Error) => setError(e.message))
      .finally(() => setSaving(false))
  }
  useEffect(() => {
    run()
    // Only the device list changes by itself.
    const timer = setInterval(() => {
      request()
        .then((next) => setSettings((old) => old && { ...old, sessions: next?.sessions }))
        .catch(() => {})
    }, 5000)
    return () => clearInterval(timer)
  }, [])

  return (
    <main className="mx-auto flex max-w-2xl flex-col gap-6 px-4 py-10">
      <header>
        {/* Opened from the remote screen: an app has no back button of its own. */}
        {new URLSearchParams(location.search).get('from') === 'viewer' && (
          <Button
            variant="outline"
            className="mb-4"
            onClick={() => (history.length > 1 ? history.back() : location.assign('/'))}
          >
            <ArrowLeft />
            Back to the remote screen
          </Button>
        )}
        <h1 className="text-2xl font-semibold">TailRemote settings</h1>
        <p className="text-muted-foreground">{location.hostname}</p>
      </header>

      {error && (
        <div role="alert" className="flex items-center justify-between gap-4 text-destructive">
          <span>{error}</span>
          <Button variant="outline" onClick={() => run()}>
            Reload
          </Button>
        </div>
      )}

      <AiCard />
      <DevicesCard />

      {settings && (
        <>
          <Card>
            <CardHeader>
              <CardTitle>Connected devices</CardTitle>
              <CardDescription>A new device past the limit disconnects the oldest one.</CardDescription>
            </CardHeader>
            <CardContent className="flex flex-col gap-5">
              {settings.sessions?.length ? (
                settings.sessions.map((session) => (
                  <div key={session.id} className="flex items-center justify-between gap-6">
                    <div>
                      <p className="text-sm">{session.address}</p>
                      <p className="text-sm text-muted-foreground">
                        Connected for {Math.floor(session.seconds / 60)} min {session.seconds % 60} s
                      </p>
                    </div>
                    <Button variant="outline" disabled={saving} onClick={() => run({ kick: session.id })}>
                      Disconnect
                    </Button>
                  </div>
                ))
              ) : (
                <p className="text-sm text-muted-foreground">No device is connected.</p>
              )}
              {(
                [
                  ['maxViewers', 'Devices at once', [1, 2, 3, 4, 5, 6, 7, 8], ''],
                  ['kickAfter', 'Disconnect a silent device after', [10, 20, 30], ' s'],
                ] as const
              ).map(([key, title, options, unit]) => (
                <div key={key} className="flex items-center justify-between gap-6">
                  <Label htmlFor={key}>{title}</Label>
                  <Select
                    value={String(settings[key])}
                    disabled={saving}
                    onValueChange={(value) => run({ [key]: Number(value) })}
                  >
                    <SelectTrigger id={key} className="w-32">
                      <SelectValue />
                    </SelectTrigger>
                    <SelectContent>
                      {options.map((n) => (
                        <SelectItem key={n} value={String(n)}>
                          {n + unit}
                        </SelectItem>
                      ))}
                    </SelectContent>
                  </Select>
                </div>
              ))}
            </CardContent>
          </Card>

          <Card>
            <CardHeader>
              <CardTitle>Connected devices may use</CardTitle>
              <CardDescription>Changes are saved at once and apply to devices that are connected now.</CardDescription>
            </CardHeader>
            <CardContent className="flex flex-col gap-5">
              {switches.map(([key, title, help]) => (
                <div key={key} className="flex items-center justify-between gap-6">
                  <div>
                    <Label htmlFor={key}>{title}</Label>
                    <p id={`${key}-help`} className="text-sm text-muted-foreground">
                      {help}
                    </p>
                  </div>
                  <Switch
                    id={key}
                    aria-describedby={`${key}-help`}
                    checked={settings[key]}
                    disabled={saving}
                    onCheckedChange={(on) => run({ [key]: on })}
                  />
                </div>
              ))}
            </CardContent>
          </Card>

          <Card>
            <CardHeader>
              <CardTitle>AI agents on other computers</CardTitle>
              <CardDescription>
                Addresses of TailRemote pages that may read, start and type into agents here, separated by spaces.
              </CardDescription>
            </CardHeader>
            <CardContent>
              <form
                className="flex gap-2"
                onSubmit={(event) => {
                  event.preventDefault()
                  const list = String(new FormData(event.currentTarget).get('origins'))
                  run({ agentsOrigins: list.trim().toLowerCase().replace(/\/(?=\s|$)/g, '').split(/\s+/).join(' ') })
                }}
              >
                <input
                  name="origins"
                  aria-label="Allowed page addresses"
                  className="min-w-0 flex-1 rounded-md border bg-transparent px-3 text-sm"
                  defaultValue={settings.agentsOrigins}
                  placeholder="https://laptop.example.ts.net:7443"
                />
                <Button type="submit" variant="outline" disabled={saving}>
                  Save
                </Button>
              </form>
            </CardContent>
          </Card>

          <Card>
            <CardHeader>
              <CardTitle>Picture limits</CardTitle>
              <CardDescription>
                The most a device can ask for. Applies the next time a device connects or changes its quality.
              </CardDescription>
            </CardHeader>
            <CardContent className="flex flex-col gap-5">
              {limits.map(([key, title, unit, options]) => (
                <div key={key} className="flex items-center justify-between gap-6">
                  <Label htmlFor={key}>{title}</Label>
                  <Select
                    value={String(settings[key])}
                    disabled={saving}
                    onValueChange={(value) => run({ [key]: Number(value) })}
                  >
                    <SelectTrigger id={key} className="w-32">
                      <SelectValue />
                    </SelectTrigger>
                    <SelectContent>
                      {[...new Set<number>([0, ...options, settings[key]])]
                        .sort((a, b) => a - b)
                        .map((n) => (
                          <SelectItem key={n} value={String(n)}>
                            {n ? `${n} ${unit}` : 'No limit'}
                          </SelectItem>
                        ))}
                    </SelectContent>
                  </Select>
                </div>
              ))}
            </CardContent>
          </Card>
        </>
      )}
    </main>
  )
}
