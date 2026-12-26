# Configuration

Settings, persisted library items, and UI state are stored as atomic JSON files inside the resolved state directory.

## State Directory Location

- **Standard Mode**: `%APPDATA%\RapidDownloadManager\`
- **Portable Mode**: `./state/` next to `rdm.exe` when an empty marker file named `rdm.portable` exists in the executable directory or when launched with `--portable`.

| File | Purpose |
| --- | --- |
| `settings.json` | Global limits, connections, proxy, theme, scheduler, and category rules |
| `downloads.json` | Persisted download queue and history (`.bak` copy preserved before overwrite) |
| `ui_state.json` | Window placement, sort column, column order, and custom column widths |
| `com.rdm.host.chrome.json` | Chrome/Edge native messaging host manifest (written by `--register-browser`) |
| `com.rdm.host.firefox.json` | Firefox native messaging host manifest (written by `--register-browser`) |

## `settings.json` Reference

| Key | Default | Description |
| --- | --- | --- |
| `default_save_dir` | User `Downloads\RDM` | Fallback destination when no category matches |
| `max_concurrent_downloads` | `3` | Maximum simultaneous active queue items (clamped to `1..32` on load) |
| `default_connections_per_download` | `8` | Worker connection cap per download (`1..32`) |
| `global_speed_limit_bps` | `0` | Aggregate download ceiling in bytes/sec (`0` = unlimited) |
| `theme_mode` | `0` | Integer enum: `0` = System, `1` = Dark, `2` = Light |
| `clipboard_monitor` | `false` | Watch clipboard for HTTP/HTTPS URLs |
| `start_with_windows` | `false` | Manage `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\RapidDownloadManager` |
| `close_to_tray` | `false` | Minimize main window to system tray instead of exiting |
| `show_progress_windows` | `true` | Open per-download progress windows and completion alerts |
| `check_revocation` | `false` | Enable Schannel TLS CRL/OCSP certificate revocation checks |
| `proxy.mode` | `0` | Integer enum: `0` = None, `1` = System, `2` = Http, `3` = Socks5 |
| `proxy.host` / `proxy.port` | `""` / `0` | Manual proxy host and port (used for HTTP/SOCKS5 modes) |
| `proxy.username` / `proxy.password` | `""` / `""` | Optional proxy authentication credentials. Passwords are protected at rest as described below. |
| `scheduler.enabled` | `false` | Enable time-windowed automatic queue start/stop |
| `scheduler.start_minute` | `0` | Daily start time in minutes since midnight (`0..1439`) |
| `scheduler.stop_minute` | `0` | Daily stop time in minutes since midnight (`0..1439`) |
| `scheduler.days_mask` | `127` (`0x7F`) | Day-of-week bitmask (bit `0` = Sun .. bit `6` = Sat) |
| `scheduler.post_action` | `0` | Integer enum: `0` = None, `1` = Sleep, `2` = Hibernate, `3` = Shutdown, `4` = RunCommand |
| `scheduler.post_command` | `""` | Command line executed when `post_action` is `4` (`RunCommand`) |
| `categories` | 6 built-in rules | Extension-to-folder routing (`General`, `Compressed`, `Documents`, `Music`, `Programs`, `Video`) |

## Secrets at Rest

On save, RDM protects the proxy password in `settings.json` and per-download cookies in `downloads.json` with Windows DPAPI. Protected strings begin with `dpapi:v1:`. Existing plaintext values remain readable and migrate the next time the corresponding file is saved successfully. Older RDM builds cannot read the protected values as credentials.

DPAPI normally requires the original Windows user profile and machine. If a copied or portable state file contains credentials that cannot be decrypted, RDM loads the other data, leaves those credentials blank, and logs a warning. Keep a backup before opening portable state under a different Windows account: a later save can replace unreadable protected values with blanks. Re-enter the proxy password or obtain fresh cookies as needed. The `dpapi:v1:` prefix is reserved, and secrets are limited to 64 KiB. Oversized legacy values are cleared with a warning so they do not block saving unrelated records. Older backups may still contain plaintext; this change does not rewrite or erase them. URLs, referers, and batch exports are not protected by this feature.

## Crash Diagnostics

The desktop app and CLI save best-effort local crash diagnostics in `<state_dir>/crashes/`. A successful capture creates a `.dmp` and a companion `.log` with recent redacted diagnostic events. Startup retains up to five of the newest complete pairs. Capture is best effort: a fault that leaves the process unable to write files or run the dump writer may not produce diagnostics. The desktop app shows a notice on the next launch; you can also open the folder from **Help > About > Crash Logs**.

RDM never uploads diagnostics. Minidumps contain some process memory and can expose sensitive information even when the companion text log is redacted. Review diagnostics before sharing them.

## Browser Extension Popup Filters

Extension capture preferences are stored in browser extension storage (not `settings.json`): `enabled`, `minSizeKib`, `extMode` (`"all"`, `"allow"`, or `"block"`), `extensions`, and `bypassedHosts`.
