# Resume Control Format (`RDMC`)

Incomplete downloads use a preallocated data file (`<filename>.part`) alongside a binary control file (`<filename>.part.ctl`). Control files are written to `<ctl>.tmp`, flushed via `FlushFileBuffers`, and atomically swapped via `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.

## Binary Layout (Little-Endian)

| Offset / Size | Type | Field | Description |
| --- | --- | --- | --- |
| 4 bytes | `uint32` | Magic | `0x434D4452` (`"RDMC"`) |
| 4 bytes | `uint32` | Version | Format version (`1`) |
| 8 bytes | `uint64` | `total_size` | Expected total payload size in bytes |
| 1 byte | `uint8` | `has_total_size` | `1` when total size is known, else `0` |
| 4 + N bytes | `string` | `etag` | Length-prefixed `ETag` header for `If-Range` / validation |
| 4 + N bytes | `string` | `last_modified` | Length-prefixed `Last-Modified` header |
| 4 + N bytes | `string` | `final_url` | Resolved post-redirect URL |
| 4 + N bytes | `string` | `original_url` | Initial user URL |
| 4 bytes | `uint32` | `range_count` | Number of durable byte intervals in `RangeSet` |
| 16 * K bytes | `(uint64, uint64)[]` | `ranges` | Half-open `[begin, end)` intervals flushed to disk |
| 4 bytes | `uint32` | `crc32` | IEEE CRC-32 computed over all preceding bytes |

## Integrity & Fallback Behavior

- On load, `LoadResumeFile` validates magic, version, string bounds (`<= 1 MiB`), range validity (`begin < end`), and IEEE CRC-32 checksum.
- If `.part.ctl` is missing, truncated, or fails CRC-32 verification, the engine rejects the corrupted checkpoint and restarts cleanly from offset `0`.
- When resuming with a valid `.part.ctl`, `DownloadTask` sends `If-Range` (when `ETag` or `Last-Modified` is available); HTTP `200` (when `206` was expected) or changed validator restarts safely when `restart_on_resource_change` is enabled.
