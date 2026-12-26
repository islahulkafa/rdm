# CLI Reference

## `rdm_cli.exe`

Command-line download client built directly on `rdm_core`.

### Commands

```powershell
rdm_cli.exe --version
rdm_cli.exe get <url> [--out <dir>] [--connections <n>] [--limit <bps>] [--sha256 <hex>] [--sink null]
```

### Flags

| Flag | Description | Default |
| --- | --- | --- |
| `--version` | Print `rdm_cli` version and exit | `0` |
| `--out <dir>` | Destination directory for downloaded file and temporary `.part` | Current directory |
| `--connections <n>` | Maximum concurrent segment connections (`1..32`) | `8` |
| `--limit <bps>` | Per-download bandwidth ceiling in bytes per second (`0` = unlimited) | `0` |
| `--sha256 <hex>` | Verify completed file against expected SHA-256 hex digest | Disabled |
| `--sink null` | Discard payload after network/TLS/parser pipeline for throughput benchmarking | Disabled |

### Exit Codes

| Code | Meaning |
| --- | --- |
| `0` | Transfer and optional SHA-256 verification succeeded |
| `1` | Transfer, network, TLS, disk, or checksum verification failed |
| `2` | Invalid command-line arguments |

## `rdm.exe`

Desktop GUI flags:

| Flag | Description |
| --- | --- |
| `--portable` | Use `./state` beside `rdm.exe` regardless of `rdm.portable` marker |
| `--minimized` | Start hidden in the system tray |
| `--register-browser` | Write Chrome/Edge/Firefox native messaging manifests and HKCU registry keys, then exit |
| `--extension-id <id>` | Override the Chrome/Edge extension ID used with `--register-browser` |
| `--selftest` | Render all windows and dialogs offscreen via D3D12 Skia and exit `0` |
| `<http(s)://...>` | Forward URL to the running single instance via named pipe, or open Add URL dialog |
