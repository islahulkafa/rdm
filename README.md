# Rapid Download Manager

High-performance native Windows HTTP/HTTPS download manager written in C++23 with an asynchronous Windows IOCP engine, Schannel TLS, dynamic multi-connection work-stealing, and a hardware-accelerated Skia/D3D12 UI.

## Key Capabilities

- **Asynchronous IOCP Core**: Overlapped Winsock TCP sockets, async DNS, `SCH_CREDENTIALS` Schannel TLS 1.2/1.3, and overlapped file I/O (`OverlappedFile`) in [`src/os/`](src/os).
- **Dynamic Segmentation**: Work-stealing segment splitter (`SegmentTable`) divides largest remaining ranges at 64 KiB alignment (1 MiB minimum split, 1..32 connections per file).
- **Crash-Safe Resume**: Preallocated `.part` payloads paired with CRC32-verified binary `.part.ctl` (`RDMC`) checkpoints, `ETag`/`If-Range` validation, and expired-URL replacement.
- **Desktop & Browser Integration**: Skia/D3D12 main window, per-download progress windows with speed charts and segment maps, batch download dialog (`Ctrl+B`) with wildcard expansion and URL export, per-download properties dialog (`Alt+Enter`), scheduler dialog with post-queue actions, tray icon, clipboard monitor, user-SID-restricted named pipe IPC, `rdm_cli.exe`, and MV3 browser extension with capture-filter popup via `rdm_host.exe`.

## Architecture

```mermaid
flowchart LR
    UI["Skia D3D12 UI (rdm.exe)"] -->|"Add/Pause/Resume/Snapshot"| ENG["Engine & Queue"]
    CLI["CLI (rdm_cli.exe)"] --> ENG
    EXT["Browser Extension (extension/)"] -->|"stdio 4B JSON"| HOST["Native Host (rdm_host.exe)"]
    HOST -->|"User-SID Named Pipe"| PIPE["PipeServer"] --> ENG
    ENG --> TASK["DownloadTask + SegmentTable"]
    TASK --> HTTP["HttpStreamRequest + Pool"]
    HTTP --> OS["IoContext (IOCP) + Schannel TLS"]
    TASK --> DISK["DiskWriter + ResumeFile (.part / .part.ctl)"]
```

## Quickstart

### Prerequisites

- Windows 10 or Windows 11 (x64)
- LLVM/Clang 23+ (`clang++.exe` with Visual Studio 2022 C++ STL & Windows SDK 10.0.26100+)
- CMake 3.25+, Ninja, Python 3.10+ (for Skia GN bootstrap)

### Build and Run

```powershell
git submodule update --init --recursive
powershell -NoProfile -ExecutionPolicy Bypass -File ./scripts/bootstrap-skia.ps1

cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-release
```

Run a CLI download or launch the desktop UI:

```powershell
./build-release/src/rdm_cli.exe get https://example.com/archive.zip --out ./downloads --connections 8
./build-release/src/rdm.exe
```

For browser integration, see the [extension setup instructions](docs/configuration.md#browser-extension-popup-filters).

## Repository Layout

```text
rapid-download-manager/
├── cmake/           Warning flags, sanitizer configs, dependency discovery
├── docs/            Architecture, configuration, CLI, and resume format specs
├── extension/       Manifest V3 Chrome/Edge/Firefox WebExtension
├── scripts/         Skia external dependency sync and build helpers
├── src/
│   ├── base/        Result<T>, CRC32, UTF conversion, JSON parser, logger
│   ├── cli/         rdm_cli executable
│   ├── engine/      RangeSet, SegmentTable, RateLimiter, DiskWriter, Engine
│   ├── host/        rdm_host Chrome/Firefox native messaging bridge
│   ├── http/        URL parser, HTTP/1.1 parser, chunked decoder, auth, proxy
│   ├── os/          IOCP, sockets, Schannel TLS, overlapped file, user-SID pipe
│   └── ui/          Yoga layout, D3D12/Skia surface host, widgets, windows
└── tests/           Unit tests, integration TestServer suite, libFuzzer, benchmarks
```

## Testing & Verification

```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

<details>
<summary>Subsystem benchmark highlights (Release, 12-core x64 loopback)</summary>

| Benchmark | Measured Result |
| --- | --- |
| `BM_CngSha256/1048576` | 2.07 GiB/s |
| `BM_BufferPoolAcquireRelease` | 23.1 ns (42.7 M ops/s) |
| `BM_HttpResponseParser` | 1.18 us (173.7 MiB/s) |
| `BM_LoopbackDownload/8/1` (8 conns, null sink) | 5.09 ms wall / 8 MiB |
| `BM_LoopbackDownload/8/0` (8 conns, disk write) | 14.0 ms wall / 8 MiB |

</details>

## Documentation

- [Getting Started](docs/getting-started.md)
- [Architecture](docs/architecture.md)
- [Design Language](docs/design-language.md)
- [Configuration](docs/configuration.md)
- [CLI Reference](docs/cli-reference.md)
- [Resume Control Format (`RDMC`)](docs/resume-format.md)
