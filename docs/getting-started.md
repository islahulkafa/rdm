# Get started with Rapid Download Manager

Configure dependencies, build Debug and Release binaries on Windows, and run the automated test suite.
Requires Windows 10/11 (x64), LLVM/Clang 23+ (`clang++.exe`), Visual Studio 2022 C++ STL, Windows SDK 10.0.26100+, CMake 3.25+, Ninja, and Python 3.10+.

## Clone submodules and bootstrap Skia

Rapid Download Manager uses Yoga Flexbox, GoogleTest, Google Benchmark, and Skia from `third_party/`, linking against local static `skia.lib` builds under `third_party/skia/out/Debug` and `third_party/skia/out/Release`.

1. Clone the repository with submodules:

```powershell
git clone --recursive https://github.com/islahulkafa/rdm.git
cd rdm
```

2. Sync Skia dependencies and build `skia.lib`:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File ./scripts/bootstrap-skia.ps1
```

> [!NOTE]
> `bootstrap-skia.ps1` only needs to run once after cloning or updating `third_party/skia`. Without `skia.lib`, `rdm_cli.exe`, `rdm_host.exe`, and non-GUI tests can still build, while `rdm.exe` and `UiSelfTest` require Skia (`RDM_HAS_SKIA`).

## Build Debug and run tests

Run CMake from a Visual Studio x64 Developer Command Prompt with `C:\Program Files\LLVM\bin` on `PATH` (or invoke `vcvars64.bat` first).

1. Configure and compile the Debug build:

```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++
cmake --build build
```

2. Run the unit and integration test suites via CTest:

```powershell
ctest --test-dir build --output-on-failure
```

3. Optionally run the offscreen D3D12/Skia GUI selftest directly:

```powershell
./build/src/rdm.exe --selftest
```

## Build Release or Sanitizer variants

1. Configure and compile the optimized Release build:

```powershell
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ -DBUILD_TESTING=OFF
cmake --build build-release
```

2. Optionally enable AddressSanitizer (`ENABLE_ASAN=ON`) or UndefinedBehaviorSanitizer (`ENABLE_UBSAN=ON`) in a separate build directory (with `C:\Program Files\LLVM\lib\clang\23\lib\windows` on `PATH`):

```powershell
cmake -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++ -DENABLE_ASAN=ON
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

```powershell
cmake -B build-ubsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++ -DENABLE_UBSAN=ON
cmake --build build-ubsan
ctest --test-dir build-ubsan --output-on-failure
```

## Run the desktop client, CLI, and browser extension

- Desktop GUI: `./build-release/src/rdm.exe` (add `--portable` to keep state in `./state/` beside the executable)
- CLI: `./build-release/src/rdm_cli.exe get <url>` (see [CLI reference](./cli-reference.md))
- Browser integration: run `./build-release/src/rdm.exe --register-browser` (optionally with `--extension-id <id>`), then load `extension/` as an unpacked extension in Chrome/Edge
