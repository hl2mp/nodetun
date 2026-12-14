# NodeTun for Windows

The Windows client uses the existing `code.html` UI, WebView2, and the bundled
`xray` / `olcrtc` executables.

## Build

Install Visual Studio 2026 Build Tools with the **Desktop development with C++**
workload and the WebView2 Runtime. Then run from the repository root:

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\MSBuild\Current\Bin\MSBuild.exe' `
  '.\windows\NodewayWin.vcxproj' /restore /p:Configuration=Release /p:Platform=x64
```

The build produces `NodeTun.exe` beside `code.html`, with the Android
launcher icon embedded as the Windows application icon. Keep the `flags`
directory, `flags-LICENSE.txt`, and the `xray` and `olcrtc` directories next
to the executable. Country flags in profile names are rendered from local SVG
assets and work offline.

## Current scope

- VLESS and olcrtc links can be imported from the clipboard, entered manually
  as a link (the «Ввести ссылку вручную» dialog also accepts an HTTP(S)
  subscription URL or a `nodeway://import#…` link), or edited manually.
- HTTP(S) subscriptions support plain text or Base64 responses, `#name`,
  `#refresh`, `#support-url`, and per-server `##name` directives. The name is
  taken from the `profile-title` response header (plain or `base64:` encoded)
  when present, otherwise from `#name`, otherwise from the subscription host.
  `profile-update-interval` is accepted as a whole number of hours and overrides
  `#refresh`. Refresh replaces profiles belonging to that subscription while
  preserving matching profile IDs and the current selection where possible.
- Subscriptions can also be added by a `nodeway://import#<url or base64url>` link
  (for example, from a bot button): NodeTun registers the `nodeway://` protocol
  handler on startup and forwards the link to the already running instance.
- The HTTP `User-Agent` used for subscriptions, update checks and update
  downloads can be changed in Settings → Device. The custom value is stored in
  `profiles.db`; the same section can restore the built-in default.
- Profile checks and active-tunnel latency probes use the local SOCKS5 proxy and
  `connectivitycheck.gstatic.com/generate_204`. A profile check temporarily
  disconnects an active tunnel and restores it after a completed (not cancelled)
  check. The main-screen ping button uses the existing tunnel when the selected
  profile is active; otherwise it checks that profile separately.
- Profile settings are stored only in `profiles.db` beside `NodeTun.exe`.
- Only one NodeTun instance is allowed by a named mutex. A second launch
  restores and focuses the existing window; if it was started with a
  `nodeway://import#…` link, that link is forwarded to the running instance
  instead of starting competing services.
- Settings are written through a temporary file and replaced atomically with
  `MoveFileExW`, so an interrupted write does not truncate `profiles.db`.
- Before connecting, the generated Xray configuration is checked in test mode;
  connecting then starts the matching core and creates a Windows TUN interface.
- DNS requests from the TUN are intercepted by Xray and sent over TCP to
  Cloudflare or Google DNS through the active proxy. For olcrtc, other UDP
  traffic goes direct because its SOCKS upstream does not carry UDP; this
  matches the Android routing order.
- The connection mode can be set to VPN tunnel or local SOCKS5. SOCKS5 mode
  skips the TUN interface and exposes `127.0.0.1:10809` on loopback; selecting
  it while connected restarts the active profile in that mode.
- The app requests elevation because Windows TUN routing changes system routes.
- After Windows resumes from sleep or hibernation, the app waits five seconds
  and tests the active local SOCKS tunnel in a background worker. If traffic is
  still unavailable after retries, it restarts the active profile.
- Every `xray.exe` and `olcrtc.exe` child process belongs to a Windows Job Object
  with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, including validation and ping
  processes, so terminating NodeTun cannot leave a tunnel core running.
- Profile preparation and `xray run -test` run in background workers. Process
  output and validation have bounded timeouts, and core versions are detected
  asynchronously so startup does not block the UI.
- The Win32 host and WebView2 are Per-Monitor V2 DPI-aware; moving the window
  between displays updates the native size and WebView2 rasterization scale.
- Per-process split tunneling (Settings) works in VPN tunnel mode. Programs are added
  from the list of running processes or with the Browse button (any `.exe`). Mode
  *Only selected programs* sends just their traffic through the tunnel and everything
  else direct; mode *All except selected* sends the selected programs direct. It is
  implemented with Xray `process` routing rules (path and executable name; requires an
  Xray build that supports them), stored in `profiles.db`, and changing the list
  restarts the active connection. Child processes with a different executable name are
  not matched automatically. System DNS queries are always handled by the tunnel.
- QR scanning is not implemented yet.

The Release build statically includes the Microsoft Visual C++ runtime and does
not require Microsoft Visual C++ 2015-2022 Redistributable (x64). WebView2
uses a fixed runtime from `runtimes\win-x64\webview2` when present, otherwise
it uses the system Evergreen WebView2 Runtime.
