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
| `max_concurrent_downloads` | `3` | Maximum simultaneous active queue items (`1..16`) |
| `default_connections_per_download` | `8` | Worker connection cap per download (`1..32`) |
| `global_speed_limit_bps` | `0` | Aggregate download ceiling in bytes/sec (`0` = unlimited) |
| `theme_mode` | `"system"` | `"system"`, `"dark"`, or `"light"` |
| `clipboard_monitor` | `false` | Watch clipboard for HTTP/HTTPS URLs |
| `start_with_windows` | `false` | Manage `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\RapidDownloadManager` |
| `close_to_tray` | `false` | Minimize main window to system tray instead of exiting |
| `show_progress_windows` | `true` | Open per-download progress windows and completion alerts |
| `check_revocation` | `false` | Enable Schannel TLS CRL/OCSP certificate revocation checks |
| `proxy.mode` | `"system"` | `"none"`, `"system"`, `"http"`, or `"socks5"` |
| `scheduler.enabled` | `false` | Enable time-windowed automatic queue start/stop |
| `categories` | 6 built-in rules | Extension-to-folder routing (`General`, `Compressed`, `Documents`, `Music`, `Programs`, `Video`) |
