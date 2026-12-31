# Architecture

Rapid Download Manager (`rdm`) separates platform I/O, HTTP protocol state, segment scheduling, and Skia rendering into distinct static libraries wired together by `Engine`.

## Layer Dependency Graph

```mermaid
flowchart TD
    BASE["rdm_base"] --> LOGIC["rdm_engine_logic"]
    BASE --> CRYPTO["rdm_os_crypto"]
    LOGIC --> OS["rdm_os"]
    CRYPTO --> OS
    BASE --> HTTP["rdm_http_proto"]
    CRYPTO --> HTTP
    OS --> CORE["rdm_core"]
    HTTP --> CORE
    BASE --> UIL["rdm_ui_layout"]
    CORE --> UIW["rdm_ui_widgets"]
    UIL --> UIW
    UIL --> UIP["rdm_ui_platform"]
    CORE --> RDM["rdm.exe"]
    UIL --> RDM
    UIP --> RDM
    UIW --> RDM
    CORE --> CLI["rdm_cli.exe"]
    OS --> HOST["rdm_host.exe"]
```

## Threading and Event Loop Model

- **IOCP Worker Pool (`IoContext`)**: Drives asynchronous TCP connects/reads/writes (`WSARecv`/`WSASend`), Schannel TLS handshake and framing, DNS resolution (`GetAddrInfoExW`), overlapped file writes (`WriteFile`), and periodic timers via `GetQueuedCompletionStatus`.
- **Inline Completion Safety**: `SetFileCompletionNotificationModes(..., FILE_SKIP_COMPLETION_PORT_ON_SUCCESS)` executes fast loopback or cached operations synchronously on the calling thread. Tasks drop `mutex_` before calling `DiskWriter::Submit`, and `HttpStreamRequest` iterates reads cleanly to avoid call-stack growth.
- **Disk Writer Serialization (`DiskWriter`)**: Aggregates up to 1 MiB staging blocks from `BufferPool`, serializes overlapped writes into the preallocated `.part` file, flushes buffers on pause/completion, and writes atomic `.part.ctl` checkpoints via `WriteFile` + `MoveFileExW`.
- **UI Thread & Coalesced Wakes**: The Win32 message loop owns `GpuContext` and all `WindowSurface` swap chains. Engine events signal the UI strictly via an atomic `wake_pending_` gate posting `WM_APP + 1`. Visible progress windows throttle repaints to 4 Hz (`250 ms`), while minimized windows render zero frames.

- **Queue dispatch**: Pending launches carry a task generation. Pausing, stopping the queue, canceling, and removing an item invalidate pending launches. Completion callbacks from an obsolete launch cannot update the current record. The library saves queued dispatch order independently of table sort.

## Dynamic Segmentation Lifecycle

1. The initial worker opens a `GET` request (no `Range` header when starting fresh from unknown size).
2. If the response includes `Accept-Ranges: bytes` (or `206 Partial Content`) and a known `Content-Length >= 2 MiB`, `SegmentTable` initializes `[0, total_size)`.
3. Additional worker connections up to `max_connections` call `SegmentTable::AcquireOrSplit()`, stealing the upper half of the largest remaining in-flight range aligned to `64 KiB` whenever the split halves remain at least `1 MiB`.
4. Redirects reuse `HttpConnectionPool` keep-alive connections across hosts; `ETag` and `Last-Modified` mismatches on resume invalidate stale `.part` state safely.

5. A worker receiving HTTP `429` or `503` halves the per-download connection cap (minimum one). After each 30 seconds of downloading without another such response, the cap grows by one up to the configured maximum. An explicit start or resume resets the cap. The number of active workers can still be lower if no range is large enough to split.

## Desktop & Extension Features

- **Batch Downloads (`batch_parser.hpp`, `BatchDialog`)**: Supports wildcard URL expansion (up to `1000` entries by default), batch text parsing with per-entry referer/cookies/filename, and URL export in `.txt` and `.ef2` formats (`Ctrl+B` in main window).
- **Per-Download Properties (`PropertiesDialog`)**: Edit URL, referer, cookies, expected checksum, category, priority, speed limit, and max connections (`Alt+Enter` on a selected download; completed items open read-only).
- **Queue Scheduler (`QueueScheduler`, `SchedulerDialog`)**: Time-windowed queue start/stop by day-of-week bitmask with configurable post-queue actions (`None`, `Sleep`, `Hibernate`, `Shutdown`, `RunCommand`).
- **Browser capture**: Chromium uses `downloads.onDeterminingFilename` to filter on the proposed response filename, final URL and known size. Browsers without that event use `downloads.onCreated` instead. The native host marks single browser adds on the pipe, so a second desktop instance or a batch cannot consume a pending refresh. The Add URL probe and transfer use the browser's User-Agent, referer and target cookies.
- **Refresh Download Address**: The desktop app pauses the selected transfer and waits for a browser capture. The engine replaces its request metadata, keeping the destination, checksum and partial-file paths. A checkpoint from an older address cannot override the new URL; retained validators allow the server to check range requests.
- **Browser Extension Popup (`extension/popup.html`, `extension/filters.js`)**: Shows native host and app connection status, toggles capture and per-host bypass, collects page links for download, and configures minimum size and allow/block extension filters.
