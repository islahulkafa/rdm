# AGENTS.md

## Tech Stack & Environment

- Language & Standard: C++23 (`cxx_std_23`), Windows 10/11 target (`WIN32_LEAN_AND_MEAN`, `NOMINMAX`, `UNICODE`, `_UNICODE`).
- Compiler & Build: Clang (`clang++` 23.x GNU-like CLI with MSVC STL + Windows SDK), CMake 3.25+, Ninja.
- Libraries: Skia Ganesh D3D12 (`third_party/skia`), Yoga flexbox (`third_party/yoga`), GoogleTest (`third_party/googletest`), Google Benchmark (`third_party/benchmark`), Windows IOCP/Winsock/Schannel/CNG.
- Warning Policy: `-Wall -Wextra -Wpedantic -Werror` enforced via [CompilerWarnings.cmake](cmake/CompilerWarnings.cmake).

| Directory | Responsibility |
| --- | --- |
| `src/base/` | `Result<T>`, `Error`, CRC32, UTF-8/UTF-16, logging, ring buffer, JSON parser |
| `src/os/` | IOCP event loop, async DNS, overlapped TCP socket, Schannel TLS, overlapped file, CNG hashing, named pipe IPC |
| `src/http/` | URL/IDNA parser, request serializer, streaming response & chunked parsers, Content-Disposition, Basic/Digest auth, proxy |
| `src/engine/` | `RangeSet`, `SegmentTable`, `RateLimiter`, `SpeedMeter`, `BufferPool`, `DiskWriter`, `ResumeFile`, `DownloadTask`, `Engine` |
| `src/ui/` | Yoga headless layout (`ui/layout/`), D3D12/Skia Win32 host (`ui/platform/`), Skia widgets (`ui/widgets/`), IDM-style windows (`ui/windows/`) |
| `src/cli/` | Standalone CLI (`rdm_cli.exe`) |
| `src/host/` | Browser native messaging stdio host (`rdm_host.exe`) |
| `extension/` | MV3 browser extension (`manifest.json`, `background.js`) |
| `tests/` | Unit tests (`tests/unit/`), integration tests (`tests/integration/`), libFuzzer targets (`tests/fuzz/`), benchmarks (`tests/bench/`) |

## Key Commands

```powershell
# Bootstrap Skia Debug and Release static libraries (one-time)
powershell -NoProfile -ExecutionPolicy Bypass -File ./scripts/bootstrap-skia.ps1

# Configure & build Debug + run all tests
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure

# Run a single unit or integration test filter
./build/tests/unit_tests.exe --gtest_filter=SegmentTableTest.*
./build/tests/integration_tests.exe --gtest_filter=SegmentedIntegrationTest.*

# Configure & build Release
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-release

# Benchmarks (Release)
cmake -B build-bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_BENCHMARKS=ON -DBUILD_TESTING=OFF
cmake --build build-bench --target rdm_bench
./build-bench/tests/bench/rdm_bench.exe

# AddressSanitizer (requires LLVM sanitizer runtime DLL in PATH)
$env:PATH = "C:\Program Files\LLVM\lib\clang\23\lib\windows;" + $env:PATH
cmake -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN=ON
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure

# UndefinedBehaviorSanitizer & libFuzzer targets
cmake -B build-ubsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DENABLE_UBSAN=ON
cmake --build build-ubsan
ctest --test-dir build-ubsan --output-on-failure

cmake -B build-fuzz -G Ninja -DCMAKE_BUILD_TYPE=Debug -DENABLE_FUZZERS=ON -DBUILD_TESTING=OFF
cmake --build build-fuzz

# Format & static analysis
clang-format -i src/engine/example.cpp
clang-tidy -p build src/engine/example.cpp
```

## Boundaries

### Always

- Enforce `-Wall -Wextra -Wpedantic -Werror` without warning-suppression flags or pragmas.
- Use `Utf8ToWide` and `WideToUtf8` from `src/base/utf.hpp` instead of deprecated `std::filesystem::u8path`.
- Hold zero locks across `DiskWriter::Submit` or `HttpStreamRequest` async callbacks because Windows `FILE_SKIP_COMPLETION_PORT_ON_SUCCESS` runs loopback completions inline.
- Write unit or integration tests first when modifying engine logic, parsers, or persistence.

### Ask First

- Adding or upgrading git submodules in `third_party/`.
- Changing the `RDMC` binary layout in [resume-format.md](docs/resume-format.md) or persisted JSON schemas.

### Never

- Never disable failing tests, relax `.clang-tidy`, or leave `TODO` / `FIXME` placeholders in `src/`.
- Never call recursive read loops (`ReadLoop -> AsyncRead -> ReadLoop`) or hold `std::mutex` across Win32 file/socket/dialog calls.
- Never stage or commit changes without explicit user instruction.

## Code & Architecture Patterns

### Good vs Bad Error & Resource Handling

```cpp
// Good: propagate Result<T> explicitly without exceptions in engine/os code
Result<ResumeState> state = LoadResumeFile(ctl_path);
if (!state) {
    return std::unexpected(state.error());
}

// Bad: swallow errors silently or mix std::filesystem::u8path
auto path = std::filesystem::u8path(utf8_name);
```

### Good vs Bad Synchronous IOCP Reentrancy

```cpp
// Good: release mutex before posting or writing to DiskWriter
std::vector<QueuedWrite> flush;
{
    std::scoped_lock lk(mutex_);
    flush.swap(pending);
}
disk_writer_->Submit(std::move(flush));

// Bad: holding mutex_ while DiskWriter may invoke completion inline on loopback
```

## Verification Protocol

Before reporting completion on any change:

1. `cmake --build build` passes with zero warnings.
2. `ctest --test-dir build --output-on-failure` passes 100%.
3. `cmake --build build-release` builds cleanly.
4. Modified `.cpp` files under `src/` pass `clang-tidy -p build`.

See [docs/architecture.md](docs/architecture.md), [docs/design-language.md](docs/design-language.md), [docs/configuration.md](docs/configuration.md), [docs/cli-reference.md](docs/cli-reference.md), and [docs/resume-format.md](docs/resume-format.md) for subsystem details.
